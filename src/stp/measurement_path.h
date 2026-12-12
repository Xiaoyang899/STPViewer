#pragma once

#include <gp_Pnt.hxx>
#include <QString>
#include <optional>
#include <vector>

namespace Stp {

struct PathPiece {
    gp_Pnt start, end;
    std::optional<gp_Pnt> arcMidpoint;
};

struct PathResult {
    QString error;
    std::vector<gp_Pnt> points;
    std::vector<double> segmentLengths;
    double polylineLength = 0;
    std::optional<double> harnessLength, maxRadius;
    std::vector<PathPiece> pieces;
};

bool coincidentPathPoints(const gp_Pnt& a, const gp_Pnt& b);
// All coordinates and radii are in mm. A bend error leaves the raw path available.
PathResult calculateMeasurementPath(const std::vector<gp_Pnt>& points,
                                   std::optional<double> radius = std::nullopt);
std::optional<double> evaluateBendRadius(const QString& formula, double diameter, QString* error = nullptr);

} // namespace Stp
