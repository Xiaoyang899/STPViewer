#pragma once
#include "color_edits.h"
#include <QVector>

namespace Stp {
enum class ExportScope { Whole, Visible, Selected };

struct ExportBomRow {
    QString number, name, material;
    int quantity = 0;
};

struct ExportScene {
    std::shared_ptr<const CadDocument> document;
    std::vector<int> leaves, roots;
    std::map<int,TopoDS_Shape> drawingShapes; // Only definitions modified for drawing projection.
    std::map<int, gp_Trsf> world;
    ColorEdits colors;
    QVector<ExportBomRow> bom;
    bool assembly = false;
};

// Regenerate the drawing BOM after changing the included leaves or roots.
void rebuildExportBom(ExportScene& scene);

// Indices always refer to occurrences in the original document. For Visible
// they are displayed leaves; for Selected they may include assembly nodes.
ExportScene makeExportScene(std::shared_ptr<const CadDocument> document, ExportScope scope,
                            const std::vector<int>& indices, const PlacementEdits& placements,
                            const ColorEdits& colors);
}
