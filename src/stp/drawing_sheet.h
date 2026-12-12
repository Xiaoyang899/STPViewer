#pragma once
#include "drawing.h"
#include <QPainterPath>
#include <QRectF>
#include <QSizeF>
#include <memory>

class QPainter;
namespace Stp {
// Shared physical page description, in mm from the top left.
enum class DrawingLayer { Frame, Visible, Hidden, Labels };
struct SheetLine {
    QPolygonF points;
    DrawingLayer layer;
    // Include the widest stroke and end caps, including projected single points.
    QRectF inkBounds = points.boundingRect().adjusted(-.18,-.18,.18,.18);
};
struct SheetText { QRectF rect; QString value; double height; };
struct DrawingTemplate {
    QVector<QPolygonF> lines, fills;
    QPainterPath filledLettering;
};
struct DrawingSheet {
    QSizeF size;
    int paper = -1; // Resolved template, including on a continuation page.
    double scale = 0.;
    std::array<QRectF,4> viewAreas; // Paper bounds including the view labels.
    std::shared_ptr<const DrawingTemplate> form;
    QVector<SheetLine> lines;
    QVector<SheetText> texts;
};
QString drawingScaleText(double scale);
QVector<double> drawingScales(int decade);
DrawingSheet composeDrawingSheet(const ExportScene&, const DrawingViews&, const DrawingOptions&, int page,
                                 const std::atomic_bool* cancel = nullptr);
// Both rectangles use painter coordinates. An empty viewport draws the full sheet.
void paintDrawingSheet(QPainter&, const DrawingSheet&, const QRectF& target, const QRectF& viewport = {});

// Count physical vector paths across all sheets, including the DXF model-space copy.
struct DrawingWriteProgress {
    const std::atomic_bool* cancel;
    const ProgressCallback& callback;
    qint64 total = 0;
    qint64 processed = 0;
    int lastPercent = -1;
    void check() const;
    void advance(qint64 paths, const QString& stage);
};
} // namespace Stp
