#pragma once

#include "export_scene.h"

class STEPCAFControl_Reader;

namespace Stp {
// Capture transferred construction entities while the STEP transfer map is alive.
void collectDrawingReferences(CadDocument&, const STEPCAFControl_Reader&, std::atomic_bool& cancel);
// Prepare a private export snapshot. Desktop display, HTML, and STEP retain source geometry.
void prepareDrawingScene(ExportScene&, std::atomic_bool& cancel);
const TopoDS_Shape& drawingShape(const ExportScene&, int partIndex);
}
