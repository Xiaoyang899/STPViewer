#pragma once

#include "cad_document.h"
#include <QPolygonF>
#include <QVector>
#include <array>
#include <functional>

class QWidget;

namespace Stp {
struct ExportScene;
struct DrawingView {
    QVector<QPolygonF> visible, hidden;
};
using DrawingViews = std::array<DrawingView, 4>; // Top, isometric, front, right. Millimetres, y down.
struct DrawingOptions {
    int paper = 3; // -1 selects automatically; 0 through 3 lock a landscape sheet.
    bool hiddenLines = false;
    QString title, author, date, number, revision;
    double scale = 0.; // Paper mm per model mm, zero selects the largest fitting standard ratio.
};
DrawingViews makeFastDrawingViews(const ExportScene&, std::atomic_bool& cancel, const ProgressCallback& progress);
// Set bit 0..3 for top, isometric, front, right. Unrequested entries stay empty.
DrawingViews makeDrawingViewSubset(const ExportScene&, std::atomic_bool& cancel, const ProgressCallback& progress,unsigned mask);
DrawingViews makeDrawingViews(const ExportScene&, std::atomic_bool& cancel, const ProgressCallback& progress);
DrawingOptions defaultDrawingOptions(const ExportScene&);
int drawingPageCount(const ExportScene&);
bool writeDrawingPdf(const QString& path, const ExportScene&, const DrawingViews&, const DrawingOptions&,
                     QString* error = nullptr, std::atomic_bool* cancel = nullptr, const ProgressCallback& progress = {});
bool writeDrawingDxf(const QString& path, const ExportScene&, const DrawingViews&, const DrawingOptions&,
                     QString* error = nullptr, std::atomic_bool* cancel = nullptr, const ProgressCallback& progress = {});
// A completion callback marks the initial views as a mesh preview. Exports
// wait for the same exact geometry subsequently displayed by the dialog.
void showDrawingDialog(QWidget*, const ExportScene&, const DrawingViews&,
                       std::function<void(const DrawingViews&)> rememberExact = {},
                       const std::function<void(const DrawingViews&, const DrawingOptions&)>& attach = {});
} // namespace Stp
