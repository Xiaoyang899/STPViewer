#include "drawing.h"
#include "export_scene.h"
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <QCoreApplication>
#include <QLineF>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* detail)
{
    if (!condition) throw std::runtime_error(detail);
}

void checkScopes()
{
    auto doc = std::make_shared<Stp::CadDocument>();
    doc->parts.resize(2);
    doc->parts[0].name = "pin";
    doc->parts[0].number = "P01";
    doc->parts[0].material = "Cu";
    doc->occurrences.resize(6);
    auto& nodes = doc->occurrences;
    nodes[0].children = {1,2,3};
    nodes[1].parent = nodes[2].parent = nodes[3].parent = 0;
    nodes[1].partIndex = nodes[2].partIndex = 0;
    nodes[3].children = {4,5};
    nodes[4].parent = nodes[5].parent = 3;
    nodes[4].partIndex = 0;
    nodes[5].partIndex = 1;
    Stp::PlacementEdits placements;
    placements[2].SetTranslation(gp_Vec(17,0,0));
    Stp::ColorEdits colors;
    colors[2] = Qt::red;
    colors.faces[{4,1}] = Qt::blue;
    const auto full = Stp::makeExportScene(doc, Stp::ExportScope::Whole, {}, placements, colors);
    require(full.leaves.size() == 4 && full.assembly && full.bom.size() == 2, "whole assembly");
    require(full.bom[0].quantity == 2 && full.bom[0].number == "P01" && full.bom[0].material == "Cu", "first-level BOM");
    require(full.world.at(2).TranslationPart().X() == 17, "committed placement");
    const auto selected = Stp::makeExportScene(doc, Stp::ExportScope::Selected, {4,3,4}, placements, colors);
    require(selected.roots == std::vector<int>{3} && selected.leaves == std::vector<int>({4,5}), "nested selection");
    require(selected.colors.size() == 0 && selected.colors.faces.size() == 1, "scoped colors");
    require(selected.bom.size() == 2 && selected.bom[0].quantity == 1, "subassembly BOM");
    const auto visible = Stp::makeExportScene(doc, Stp::ExportScope::Visible, {4}, {}, {});
    require(!visible.assembly && visible.roots == visible.leaves && visible.leaves.size() == 1, "isolated part");
    const auto sparse = Stp::makeExportScene(doc, Stp::ExportScope::Visible, {1,5}, {}, {});
    require(sparse.assembly && sparse.bom.size() == 2 && sparse.bom[0].quantity == 1, "filtered BOM");
    require(Stp::makeExportScene(doc, Stp::ExportScope::Selected, {}, {}, {}).leaves.empty(), "empty selection");
}

void checkProjection()
{
    auto doc = std::make_shared<Stp::CadDocument>();
    doc->parts.resize(1);
    // The upper boss is offset in both X and Y. A mirrored/rotated projection
    // or a projection using the source placement misses these witness points.
    auto box = BRepPrimAPI_MakeBox(40,20,6).Shape();
    auto boss = BRepPrimAPI_MakeBox(gp_Pnt(29,13,6),7,5,5).Shape();
    // A blind bore opening through the back has a hidden outline distinct
    // from every visible front edge. Rear edges of the box itself coincide
    // with visible edges in this view.
    auto bore = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(10,15,3), gp::DY()), 1.5, 8).Shape();
    doc->parts[0].shape = BRepAlgoAPI_Cut(BRepAlgoAPI_Fuse(box, boss).Shape(), bore).Shape();
    doc->occurrences.resize(1);
    doc->occurrences[0].partIndex = 0;
    Stp::PlacementEdits edits;
    edits[0].SetTranslation(gp_Vec(3,4,2));
    const auto scene = Stp::makeExportScene(doc, Stp::ExportScope::Whole, {}, edits, {});
    std::atomic_bool cancel{false};
    const auto views = Stp::makeDrawingViews(scene, cancel, {});
    const auto has = [&](int index, QPointF expected) {
        for (const auto& poly : views[index].visible)
            for (const auto& point : poly)
                if (QLineF(point, expected).length() < 1.e-6) return true;
        return false;
    };
    require(has(0, {32,-17}) && has(0, {39,-22}), "top orientation and placement");
    require(has(2, {32,-13}) && has(2, {39,-13}), "front orientation and placement");
    require(has(3, {17,-13}) && has(3, {22,-13}), "right orientation and placement");
    require(!views[1].visible.empty() && views[1].hidden.empty(), "isometric projection");
    auto boreOutline = [](const QPolygonF& path) {
        auto bounds = path.boundingRect();
        return QLineF(bounds.center(), QPointF(13,-5)).length() < 0.1
            && std::abs(bounds.width()-3) < 0.1 && std::abs(bounds.height()-3) < 0.1;
    };
    require(std::any_of(views[2].hidden.cbegin(),views[2].hidden.cend(),boreOutline),
            "rear blind bore missing from hidden front lines");
    require(std::none_of(views[2].visible.cbegin(),views[2].visible.cend(),boreOutline),
            "rear blind bore visible through solid front face");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        checkScopes();
        checkProjection();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
