#include "export_scene.h"
#include <QHash>

namespace Stp {
ExportScene makeExportScene(std::shared_ptr<const CadDocument> document, ExportScope scope,
                            const std::vector<int>& indices, const PlacementEdits& placements,
                            const ColorEdits& colors)
{
    ExportScene scene;
    scene.document = std::move(document);
    if (!scene.document) return scene;
    const auto& doc = *scene.document;
    const auto& nodes = doc.occurrences;
    std::vector<bool> requested(nodes.size(), false), included(nodes.size(), false);
    for (int id : indices)
        if (id >= 0 && size_t(id) < nodes.size()) requested[id] = true;

    // The import index is in parent-first order. Propagate selections in a
    // single pass so selecting both a parent and child cannot duplicate parts.
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (scope == ExportScope::Selected && node.parent >= 0 && requested[node.parent])
            requested[i] = true;
        if (node.partIndex < 0 || (scope != ExportScope::Whole && !requested[i])) continue;
        included[i] = true;
        scene.leaves.push_back(int(i));
        scene.world.emplace(int(i), placedWorldTransform(doc, placements, int(i)));
    }
    for (size_t i = nodes.size(); i-- > 0;)
        if (included[i] && nodes[i].parent >= 0) included[nodes[i].parent] = true;

    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!included[i]) continue;
        if (scope == ExportScope::Selected) {
            if (requested[i] && (nodes[i].parent < 0 || !requested[nodes[i].parent]))
                scene.roots.push_back(int(i));
        } else if (nodes[i].parent < 0) {
            scene.roots.push_back(int(i));
        }
    }
    if (scope == ExportScope::Visible && scene.leaves.size() == 1)
        scene.roots = scene.leaves;

    for (const auto& [id, color] : colors)
        if (scene.world.count(id)) scene.colors.emplace(id, color);
    for (const auto& [key, color] : colors.faces)
        if (scene.world.count(key.occurrence)) scene.colors.faces.emplace(key, color);

    rebuildExportBom(scene);
    return scene;
}

void rebuildExportBom(ExportScene& scene)
{
    const auto& doc=*scene.document;
    const auto& nodes=doc.occurrences;
    scene.bom.clear();
    scene.assembly = scene.roots.size() > 1
        || (scene.roots.size() == 1 && nodes[scene.roots.front()].partIndex < 0);
    if (!scene.assembly) return;
    std::vector<bool> included(nodes.size());
    for (int id:scene.leaves) included[id]=true;
    for (size_t i=nodes.size(); i-- > 0;)
        if (included[i] && nodes[i].parent>=0) included[nodes[i].parent]=true;

    // A single assembly's immediate children are its BOM. Multiple independent
    // roots are the first level of the exported collection.
    const auto& level = scene.roots.size() == 1 ? nodes[scene.roots.front()].children : scene.roots;
    QHash<QString, int> rowForDefinition;
    for (int id : level) {
        if (!included[id]) continue;
        const auto& node = nodes[id];
        QString key = labelEntry(node.definitionLabel);
        if (key.isEmpty()) key = node.partIndex >= 0 ? QStringLiteral("part-%1").arg(node.partIndex)
                                                     : QStringLiteral("group-%1").arg(id);
        if (rowForDefinition.contains(key)) {
            ++scene.bom[rowForDefinition.value(key)].quantity;
            continue;
        }
        ExportBomRow row;
        row.name = labelName(node.definitionLabel);
        if (row.name.isEmpty()) row.name = node.name;
        if (node.partIndex >= 0) {
            const auto& part = doc.parts.at(node.partIndex);
            row.number = part.number;
            row.name = part.name;
            row.material = effectiveMaterial(part);
        }
        row.quantity = 1;
        rowForDefinition.insert(key, int(scene.bom.size()));
        scene.bom.push_back(row);
    }
}
}
