#include "measurement_path.h"

#include <Precision.hxx>
#include <gp_Vec.hxx>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Stp {
namespace {

bool finitePoint(const gp_Pnt& p) {
    return std::isfinite(p.X()) && std::isfinite(p.Y()) && std::isfinite(p.Z());
}

struct Bend {
    double angle = 0;
    double tangentFactor = 0;
    gp_Vec inwardNormal;
};

class RadiusFormula {
public:
    RadiusFormula(const QString& expression, double diameter) : m_text(expression), m_diameter(diameter) {}

    double evaluate() {
        if (m_text.size() > 1024) throw QStringLiteral("公式过长");
        if ((take('R') || take('r')) && !take('='))
            throw QStringLiteral("公式左侧应写为 R =");
        const double value = sum(0);
        skipSpaces();
        if (m_pos != m_text.size()) throw QStringLiteral("公式第 %1 位有无法识别的内容").arg(m_pos + 1);
        if (value <= 0) throw QStringLiteral("公式计算出的折弯半径必须大于零");
        return value;
    }

private:
    void skipSpaces() {
        while (m_pos < m_text.size() && m_text[m_pos].isSpace()) ++m_pos;
    }
    bool take(char token) {
        skipSpaces();
        if (m_pos == m_text.size() || m_text[m_pos] != QLatin1Char(token)) return false;
        ++m_pos;
        return true;
    }
    bool isDigit() const {
        return m_pos < m_text.size() && m_text[m_pos] >= QLatin1Char('0') && m_text[m_pos] <= QLatin1Char('9');
    }
    static double finite(double value) {
        if (!std::isfinite(value)) throw QStringLiteral("公式计算超出数值范围或运算无定义");
        return value;
    }
    double sum(int depth) {
        double value = product(depth);
        while (true) {
            if (take('+')) value = finite(value + product(depth));
            else if (take('-')) value = finite(value - product(depth));
            else return value;
        }
    }
    double product(int depth) {
        double value = unary(depth);
        while (true) {
            if (take('*')) value = finite(value * unary(depth));
            else if (take('/')) {
                const double divisor = unary(depth);
                if (divisor == 0) throw QStringLiteral("公式中不能除以零");
                value = finite(value / divisor);
            } else return value;
        }
    }
    // Powers bind more tightly than a leading sign and associate from the right.
    double unary(int depth) {
        if (depth > 64) throw QStringLiteral("公式嵌套层数过多");
        if (take('+')) return unary(depth + 1);
        if (take('-')) return -unary(depth + 1);
        const double base = primary(depth);
        return take('^') ? finite(std::pow(base, unary(depth + 1))) : base;
    }
    double primary(int depth) {
        if (take('(')) {
            const double value = sum(depth + 1);
            if (!take(')')) throw QStringLiteral("公式缺少右括号");
            return value;
        }
        if (take('D') || take('d')) return m_diameter;
        const auto start = m_pos;
        while (isDigit()) ++m_pos;
        if (m_pos < m_text.size() && m_text[m_pos] == QLatin1Char('.')) {
            ++m_pos;
            while (isDigit()) ++m_pos;
        }
        if (m_pos == start) throw QStringLiteral("公式第 %1 位需要数字、D 或左括号").arg(m_pos + 1);
        if (m_pos < m_text.size() && m_text[m_pos].toLower() == QLatin1Char('e')) {
            ++m_pos;
            if (m_pos < m_text.size() && (m_text[m_pos] == QLatin1Char('+') || m_text[m_pos] == QLatin1Char('-'))) ++m_pos;
            while (isDigit()) ++m_pos;
        }
        bool ok = false;
        const double value = QStringView(m_text).mid(start, m_pos - start).toDouble(&ok);
        if (!ok) throw QStringLiteral("公式第 %1 位的数字无效").arg(start + 1);
        return finite(value);
    }

    const QString& m_text;
    double m_diameter;
    qsizetype m_pos = 0;
};

} // namespace

std::optional<double> evaluateBendRadius(const QString& formula, double diameter, QString* error) {
    if (error) error->clear();
    try {
        if (!std::isfinite(diameter) || diameter <= 0) throw QStringLiteral("线径必须是大于零的有限数值");
        return RadiusFormula(formula, diameter).evaluate();
    } catch (const QString& message) {
        if (error) *error = message;
        return std::nullopt;
    }
}

bool coincidentPathPoints(const gp_Pnt& a, const gp_Pnt& b) {
    return a.SquareDistance(b) <= Precision::SquareConfusion();
}

PathResult calculateMeasurementPath(const std::vector<gp_Pnt>& points, std::optional<double> radius) {
    PathResult result;
    result.points = points;
    if (points.size() < 2) {
        result.error = QStringLiteral("请至少选择两个路径点");
        return result;
    }
    if (!std::all_of(points.begin(), points.end(), finitePoint)) {
        result.error = QStringLiteral("路径点坐标无效");
        return result;
    }

    std::vector<gp_Vec> directions;
    for (size_t i = 1; i < points.size(); ++i) {
        const gp_Vec segment(points[i - 1], points[i]);
        const double length = segment.Magnitude();
        if (coincidentPathPoints(points[i - 1], points[i])) {
            result.error = QStringLiteral("路径点 P%1 与 P%2 重合").arg(i).arg(i + 1);
            return result;
        }
        result.polylineLength += length;
        if (!std::isfinite(result.polylineLength)) {
            result.error = QStringLiteral("路径长度超出数值范围");
            return result;
        }
        result.segmentLengths.push_back(length);
        result.pieces.push_back({points[i - 1], points[i], {}});
        directions.push_back(segment / length);
    }
    if (!radius) return result;
    if (!std::isfinite(*radius) || *radius <= 0) {
        result.error = QStringLiteral("折弯半径必须是大于零的有限数值");
        return result;
    }

    std::vector<Bend> bends(points.size());
    const double pi = std::acos(-1.);
    for (size_t i = 1; i + 1 < points.size(); ++i) {
        const gp_Vec& incoming = directions[i - 1];
        const gp_Vec& outgoing = directions[i];
        const gp_Vec normal = incoming.Crossed(outgoing);
        const double sinAngle = normal.Magnitude();
        const double cosAngle = std::clamp(incoming.Dot(outgoing), -1., 1.);
        const double angle = std::atan2(sinAngle, cosAngle);
        if (angle <= Precision::Angular()) continue;
        if (pi - angle <= Precision::Angular()) {
            result.error = QStringLiteral("路径点 P%1 发生 180° 折返，请增加过渡点或调整路线").arg(i + 1);
            return result;
        }
        // Equivalent half-angle identities avoid loss of precision near a reversal.
        const double tangentFactor = cosAngle >= 0 ? sinAngle / (1. + cosAngle) : (1. - cosAngle) / sinAngle;
        bends[i] = {angle, tangentFactor, (normal / sinAngle).Crossed(incoming)};
    }

    // A segment can be consumed by both adjoining bends, including non-coplanar ones.
    size_t limitingSegment = 0;
    for (size_t i = 0; i < result.segmentLengths.size(); ++i) {
        const double occupiedFactor = bends[i].tangentFactor + bends[i + 1].tangentFactor;
        if (occupiedFactor == 0) continue;
        const double limit = result.segmentLengths[i] / occupiedFactor;
        if (std::isfinite(limit) && (!result.maxRadius || limit < *result.maxRadius)) {
            result.maxRadius = limit;
            limitingSegment = i;
        }
    }
    constexpr double rounding = 16 * std::numeric_limits<double>::epsilon();
    if (result.maxRadius && *radius - *result.maxRadius > rounding * *result.maxRadius) {
        result.error = QStringLiteral("线段 P%1–P%2 长度不足，当前路径最大折弯半径为 %3 mm")
            .arg(limitingSegment + 1).arg(limitingSegment + 2).arg(*result.maxRadius, 0, 'g', 12);
        return result;
    }

    result.pieces.clear();
    double total = 0;
    gp_Pnt previous = points.front();
    for (size_t i = 1; i < points.size(); ++i) {
        const gp_Vec& incoming = directions[i - 1];
        const Bend& bend = bends[i];
        const double trim = *radius * bend.tangentFactor;
        const gp_Pnt entry = points[i].Translated(-incoming * trim);
        const double straight = result.segmentLengths[i - 1] - trim - *radius * bends[i - 1].tangentFactor;
        total += std::max(0., straight);
        if (!coincidentPathPoints(previous, entry)) result.pieces.push_back({previous, entry, {}});
        previous = entry;
        if (bend.angle == 0) continue;

        const gp_Pnt exit = points[i].Translated(directions[i] * trim);
        // Halfway around the arc, expressed from the entry tangent for small-angle accuracy.
        const double half = bend.angle * .5;
        const double quarterSine = std::sin(half * .5);
        const gp_Pnt mid = entry.Translated(incoming * (*radius * std::sin(half))
            + bend.inwardNormal * (*radius * (2. * quarterSine * quarterSine)));
        result.pieces.push_back({entry, exit, mid});
        total += *radius * bend.angle;
        previous = exit;
    }
    result.harnessLength = total;
    return result;
}

} // namespace Stp
