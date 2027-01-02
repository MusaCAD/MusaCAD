// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include "musacad/core/constraints.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <set>

#include "musacad/core/text/parse_double.hpp"
#include "musacad/core/math/math.hpp"

namespace musacad::core {
namespace {

using Kind = ConstraintKind;
using Shape = ConstrainedShape;
using Curve = ConstrainedShape::Curve;

double wrapped(double a) { return std::remainder(a, kTwoPi); }
Vec2 unit(Vec2 d) {
    const double l = length(d);
    return l > 1e-300 ? d / l : Vec2{1.0, 0.0};
}

const Shape* shape_of(const ConstrainedShapes& shapes, const ConstraintRef& r) {
    const auto at = shapes.find(r.object);
    return at == shapes.end() ? nullptr : &at->second;
}
bool there(const ConstrainedShapes& shapes, const ConstraintRef& r) {
    const Shape* s = shape_of(shapes, r);
    return s != nullptr && r.part < (r.point ? s->point_count() : s->curve_count());
}
Vec2 point_at(const ConstrainedShapes& shapes, const ConstraintRef& r) { return shapes.at(r.object).point(r.part); }
Curve curve_at(const ConstrainedShapes& shapes, const ConstraintRef& r) { return shapes.at(r.object).curve(r.part); }

// A size to weigh an angle with, so that every residual is a length.
double span_of(const Curve& c) { return c.round() ? c.r : std::max(distance(c.a, c.b), 1e-9); }


/// How a curve leaves one of its ends, for the Smooth constraint: where, the direction it goes
/// from there, and its curvature along that direction (+ turning left, - right).
struct End {
    Vec2 at{};
    Vec2 dir{};
    double curvature = 0.0;
    double span = 1.0; ///< a length of the object, to weigh the angle and the curvature with
    bool ok = false;
};

End spline_end(const Shape& s, bool last) {
    End e;
    const std::size_t n = s.v.size() / 2;
    const int p = s.degree;
    if (n < 2 || p < 1 || s.knots.size() != n + static_cast<std::size_t>(p) + 1) {
        return e;
    }
    std::vector<Vec2> P(n);
    for (std::size_t i = 0; i < n; ++i) {
        P[i] = {s.v[2 * i], s.v[2 * i + 1]};
        e.span += i > 0 ? distance(P[i], P[i - 1]) : 0.0;
    }
    std::vector<double> U = s.knots;
    if (last) {
        std::reverse(P.begin(), P.end());
        const double sum = U.front() + U.back();
        std::reverse(U.begin(), U.end());
        for (double& u : U) {
            u = sum - u;
        }
    }
    const auto up = static_cast<std::size_t>(p);
    const double d1 = U[up + 1] - U[1];
    if (!(d1 > 0.0)) {
        return e;
    }
    const Vec2 c1 = (P[1] - P[0]) * (static_cast<double>(p) / d1);
    Vec2 c2{};
    if (p >= 2 && n >= 3 && up + 2 < U.size()) {
        const double d2 = U[up + 2] - U[2];
        const double d3 = U[up + 1] - U[2];
        if (d2 > 0.0 && d3 > 0.0) {
            c2 = ((P[2] - P[1]) * (1.0 / d2) - (P[1] - P[0]) * (1.0 / d1)) * (static_cast<double>(p * (p - 1)) / d3);
        }
    }
    const double speed = length(c1);
    if (!(speed > 1e-12 * e.span)) {
        return e;
    }
    e.at = P[0];
    e.dir = c1 / speed;
    e.curvature = cross(c1, c2) / (speed * speed * speed);
    e.ok = true;
    return e;
}

/// The end `part` of a shape, or not ok when that is not an end a curve leaves from.
End end_of(const Shape& s, std::size_t part) {
    End e;
    const auto round = [&](Vec2 centre, double r, Vec2 p, double side) {
        e.at = p;
        const Vec2 radial = unit(p - centre);
        e.dir = Vec2{-radial.y, radial.x} * side;
        e.curvature = side / std::max(r, 1e-12);
        e.span = r;
        e.ok = true;
    };
    const auto straight = [&](Vec2 from, Vec2 to) {
        e.at = from;
        e.dir = unit(to - from);
        e.span = std::max(distance(from, to), 1e-9);
        e.ok = true;
    };
    switch (s.kind) {
    case Shape::Kind::Line:
        if (part < 2) {
            straight(s.point(part), s.point(1 - part));
        }
        break;
    case Shape::Kind::Arc:
        if (part < 2) {
            round({s.v[0], s.v[1]}, s.v[2], s.point(part), part == 0 ? 1.0 : -1.0);
        }
        break;
    case Shape::Kind::Polyline: {
        const std::size_t n = s.v.size() / 2;
        if (s.closed || n < 2 || (part != 0 && part != n - 1)) {
            break;
        }
        const std::size_t seg = part == 0 ? 0 : n - 2;
        const Curve k = s.curve(seg);
        if (!k.round()) {
            straight(s.point(part), s.point(part == 0 ? 1 : n - 2));
        } else {
            const double bulge = seg < s.bulges.size() ? s.bulges[seg] : 0.0;
            round(k.a, k.r, s.point(part), (bulge > 0.0 ? 1.0 : -1.0) * (part == 0 ? 1.0 : -1.0));
        }
        break;
    }
    case Shape::Kind::Spline:
        if (part < 2) {
            e = spline_end(s, part == 1);
        }
        break;
    default:
        break;
    }
    return e;
}

/// The residuals of `c`: lengths that are 0 when it holds. `sized` has the shapes an angle or a
/// curvature is turned into a length with. The solver gives the shapes it started from: measured
/// on the moving ones, a curve could make the joint "smooth" by shrinking to nothing.
void residuals(const Constraint& c, const ConstrainedShapes& shapes, const ConstrainedShapes& sized, std::vector<double>& out) {
    const auto P = [&](std::size_t i) { return point_at(shapes, c.refs[i]); };
    const auto C = [&](std::size_t i) { return curve_at(shapes, c.refs[i]); };
    switch (c.kind) {
    case Kind::Coincident: {
        const Vec2 d = P(1) - P(0);
        out.insert(out.end(), {d.x, d.y});
        return;
    }
    case Kind::PointOnCurve: {
        const Curve k = C(1);
        out.push_back(k.round() ? distance(P(0), k.a) - k.r : cross(P(0) - k.a, unit(k.b - k.a)));
        return;
    }
    case Kind::Collinear: {
        const Curve a = C(0);
        const Curve b = C(1);
        const Vec2 u = unit(a.b - a.a);
        out.insert(out.end(), {cross(b.a - a.a, u), cross(b.b - a.a, u)});
        return;
    }
    case Kind::Concentric: {
        const Vec2 d = C(1).a - C(0).a;
        out.insert(out.end(), {d.x, d.y});
        return;
    }
    case Kind::Fix:
        if (c.refs[0].point && c.fixed.size() == 2) {
            const Vec2 p = P(0);
            out.insert(out.end(), {p.x - c.fixed[0], p.y - c.fixed[1]});
        }
        return; // a whole object is not among the unknowns
    case Kind::Parallel:
    case Kind::Perpendicular: {
        const Curve a = C(0);
        const Curve b = C(1);
        const Vec2 u = unit(a.b - a.a);
        const Vec2 w = unit(b.b - b.a);
        const double size = std::min(span_of(a), span_of(b));
        out.push_back((c.kind == Kind::Parallel ? cross(u, w) : dot(u, w)) * size);
        return;
    }
    case Kind::Horizontal:
    case Kind::Vertical: {
        Vec2 a;
        Vec2 b;
        if (c.refs[0].point) {
            a = P(0);
            b = P(1);
        } else {
            const Curve k = C(0);
            a = k.a;
            b = k.b;
        }
        out.push_back(c.kind == Kind::Horizontal ? b.y - a.y : b.x - a.x);
        return;
    }
    case Kind::Tangent: {
        Curve a = C(0);
        Curve b = C(1);
        if (!a.round()) {
            std::swap(a, b);
        }
        if (b.round()) {
            const double d = distance(a.a, b.a);
            out.push_back((c.mode & 1u) != 0 ? d - std::abs(a.r - b.r) : d - (a.r + b.r));
        } else {
            const double side = (c.mode & 1u) != 0 ? -1.0 : 1.0;
            out.push_back(side * cross(a.a - b.a, unit(b.b - b.a)) - a.r);
        }
        return;
    }
    case Kind::Smooth: {
        // Joined, leaving in opposite directions, and bending the same way across the joint
        // (seen from the joint, one turns left where the other turns right).
        const End a = end_of(shapes.at(c.refs[0].object), c.refs[0].part);
        const End b = end_of(shapes.at(c.refs[1].object), c.refs[1].part);
        const double size = std::min(end_of(sized.at(c.refs[0].object), c.refs[0].part).span,
                                     end_of(sized.at(c.refs[1].object), c.refs[1].part).span);
        const Vec2 d = b.at - a.at;
        out.insert(out.end(), {d.x, d.y});
        out.push_back(std::atan2(cross(a.dir, b.dir), -dot(a.dir, b.dir)) * size);
        out.push_back((a.curvature + b.curvature) * size * size);
        return;
    }
    case Kind::Symmetric: {
        const Curve axis = C(2);
        const Vec2 u = unit(axis.b - axis.a);
        const auto pair = [&](Vec2 p, Vec2 q) {
            out.insert(out.end(), {cross((p + q) * 0.5 - axis.a, u), dot(q - p, u)});
        };
        if (c.refs[0].point) {
            pair(P(0), P(1));
            return;
        }
        const Curve a = C(0);
        const Curve b = C(1);
        if (a.round()) {
            pair(a.a, b.a);
            out.push_back(b.r - a.r);
        } else if ((c.mode & 1u) != 0) {
            pair(a.a, b.b);
            pair(a.b, b.a);
        } else {
            pair(a.a, b.a);
            pair(a.b, b.b);
        }
        return;
    }
    case Kind::Equal: {
        const Curve a = C(0);
        const Curve b = C(1);
        out.push_back(a.round() ? b.r - a.r : distance(b.a, b.b) - distance(a.a, a.b));
        return;
    }
    case Kind::Distance:
        out.push_back(distance(P(0), P(1)) - c.value);
        return;
    case Kind::DistanceX:
    case Kind::DistanceY: {
        const Vec2 d = P(1) - P(0);
        const double along = c.kind == Kind::DistanceX ? d.x : d.y;
        out.push_back(((c.mode & 1u) != 0 ? -along : along) - c.value);
        return;
    }
    case Kind::Radius:
        out.push_back(C(0).r - c.value);
        return;
    case Kind::Diameter:
        out.push_back(2.0 * C(0).r - c.value);
        return;
    case Kind::Angle: {
        const Curve a = C(0);
        const Curve b = C(1);
        const Vec2 u = a.b - a.a;
        const Vec2 w = b.b - b.a;
        const double turn = std::atan2(cross(u, w), dot(u, w));
        const double want = ((c.mode & 1u) != 0 ? -1.0 : 1.0) * to_radians(c.value) + ((c.mode & 2u) != 0 ? kPi : 0.0);
        out.push_back(wrapped(turn - want) * std::min(span_of(a), span_of(b)));
        return;
    }
    }
}

bool all_there(const Constraint& c, const ConstrainedShapes& shapes) {
    return !c.refs.empty() && std::all_of(c.refs.begin(), c.refs.end(), [&](const ConstraintRef& r) { return there(shapes, r); });
}

// The numbers of a shape a reference to it is about.
std::vector<std::size_t> numbers_of(const Shape& s, const ConstraintRef& r) {
    if (s.kind == Shape::Kind::Polyline) {
        const std::size_t n = s.v.size() / 2;
        const std::size_t i = r.part;
        const std::size_t j = (i + 1) % std::max<std::size_t>(n, 1);
        return r.point ? std::vector<std::size_t>{2 * i, 2 * i + 1} : std::vector<std::size_t>{2 * i, 2 * i + 1, 2 * j, 2 * j + 1};
    }
    if (s.kind == Shape::Kind::Spline && r.point && r.part < 2) {
        const std::size_t last = s.v.size() - 2;
        return r.part == 0 ? std::vector<std::size_t>{0, 1} : std::vector<std::size_t>{last, last + 1};
    }
    if (s.kind == Shape::Kind::Line && r.point && r.part < 2) {
        const std::size_t i = 2 * static_cast<std::size_t>(r.part);
        return {i, i + 1};
    }
    if (r.point && (s.kind == Shape::Kind::Circle || (s.kind == Shape::Kind::Arc && r.part == 2))) {
        return {0, 1};
    }
    std::vector<std::size_t> all(s.v.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i] = i;
    }
    return all;
}

/// A symmetric positive system by Cholesky; false when it is not one.
bool solve_system(std::vector<double>& a, std::vector<double>& b, std::size_t n) {
    for (std::size_t j = 0; j < n; ++j) {
        double d = a[j * n + j];
        for (std::size_t k = 0; k < j; ++k) {
            d -= a[j * n + k] * a[j * n + k];
        }
        if (!(d > 0.0) || !std::isfinite(d)) {
            return false;
        }
        d = std::sqrt(d);
        a[j * n + j] = d;
        for (std::size_t i = j + 1; i < n; ++i) {
            double s = a[i * n + j];
            for (std::size_t k = 0; k < j; ++k) {
                s -= a[i * n + k] * a[j * n + k];
            }
            a[i * n + j] = s / d;
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < i; ++k) {
            b[i] -= a[i * n + k] * b[k];
        }
        b[i] /= a[i * n + i];
    }
    for (std::size_t i = n; i-- > 0;) {
        for (std::size_t k = i + 1; k < n; ++k) {
            b[i] -= a[k * n + i] * b[k];
        }
        b[i] /= a[i * n + i];
    }
    return true;
}

struct Unknown {
    double* at = nullptr;
    double weight = 1.0; ///< how readily it moves; an angle's is over its radius squared
    double step = 1e-6;
};

} // namespace

const char* constraint_name(ConstraintKind k) noexcept {
    switch (k) {
    case Kind::Coincident:
    case Kind::PointOnCurve:
        return "Coincident";
    case Kind::Collinear:
        return "Collinear";
    case Kind::Concentric:
        return "Concentric";
    case Kind::Fix:
        return "Fix";
    case Kind::Parallel:
        return "Parallel";
    case Kind::Perpendicular:
        return "Perpendicular";
    case Kind::Horizontal:
        return "Horizontal";
    case Kind::Vertical:
        return "Vertical";
    case Kind::Tangent:
        return "Tangent";
    case Kind::Symmetric:
        return "Symmetric";
    case Kind::Smooth:
        return "Smooth";
    case Kind::Equal:
        return "Equal";
    case Kind::Distance:
        return "Aligned";
    case Kind::DistanceX:
        return "Horizontal distance";
    case Kind::DistanceY:
        return "Vertical distance";
    case Kind::Radius:
        return "Radius";
    case Kind::Diameter:
        return "Diameter";
    case Kind::Angle:
        return "Angular";
    }
    return "";
}

std::size_t ConstrainedShape::point_count() const noexcept {
    switch (kind) {
    case Kind::Line:
    case Kind::Arc:
        return 3;
    case Kind::Circle:
    case Kind::Place:
        return 1;
    case Kind::Polyline:
        return v.size() / 2;
    case Kind::Spline:
        return 2;
    }
    return 0;
}

std::size_t ConstrainedShape::curve_count() const noexcept {
    switch (kind) {
    case Kind::Line:
    case Kind::Circle:
    case Kind::Arc:
        return 1;
    case Kind::Place:
    case Kind::Spline:
        return 0;
    case Kind::Polyline: {
        const std::size_t n = v.size() / 2;
        return n < 2 ? 0 : closed ? n : n - 1;
    }
    }
    return 0;
}

Vec2 ConstrainedShape::point(std::size_t i) const {
    switch (kind) {
    case Kind::Line:
        return i == 0 ? Vec2{v[0], v[1]} : i == 1 ? Vec2{v[2], v[3]} : Vec2{(v[0] + v[2]) * 0.5, (v[1] + v[3]) * 0.5};
    case Kind::Arc:
        if (i < 2) {
            const double a = v[3 + i];
            return {v[0] + v[2] * std::cos(a), v[1] + v[2] * std::sin(a)};
        }
        return {v[0], v[1]};
    case Kind::Circle:
    case Kind::Place:
        return {v[0], v[1]};
    case Kind::Polyline:
        return {v[2 * i], v[2 * i + 1]};
    case Kind::Spline:
        return i == 0 ? Vec2{v[0], v[1]} : Vec2{v[v.size() - 2], v[v.size() - 1]};
    }
    return {};
}

ConstrainedShape::Curve ConstrainedShape::curve(std::size_t i) const {
    if (kind == Kind::Circle || kind == Kind::Arc) {
        return {{v[0], v[1]}, {}, std::max(v[2], 1e-12)};
    }
    if (kind == Kind::Line) {
        return {{v[0], v[1]}, {v[2], v[3]}, 0.0};
    }
    const std::size_t n = v.size() / 2;
    const Vec2 a = point(i);
    const Vec2 b = point((i + 1) % n);
    const double bulge = i < bulges.size() ? bulges[i] : 0.0;
    if (bulge == 0.0) {
        return {a, b, 0.0};
    }
    // tan(a quarter of its angle): the centre is on the chord's normal through its middle.
    const Vec2 d = b - a;
    const double off = (1.0 - bulge * bulge) / (4.0 * bulge);
    const Vec2 centre = (a + b) * 0.5 + Vec2{-d.y, d.x} * off;
    return {centre, {}, std::max(distance(centre, a), 1e-12)};
}

bool constraint_fits(const Constraint& c, const ConstrainedShapes& shapes) {
    if (!all_there(c, shapes)) {
        return false;
    }
    const std::size_t n = c.refs.size();
    const auto pt = [&](std::size_t i) { return c.refs[i].point; };
    const auto line = [&](std::size_t i) { return !pt(i) && !curve_at(shapes, c.refs[i]).round(); };
    const auto round = [&](std::size_t i) { return !pt(i) && curve_at(shapes, c.refs[i]).round(); };
    const bool apart = n < 2 || !(c.refs[0] == c.refs[1]);
    switch (c.kind) {
    case Kind::Coincident:
    case Kind::Distance:
    case Kind::DistanceX:
    case Kind::DistanceY:
        return n == 2 && pt(0) && pt(1) && apart;
    case Kind::PointOnCurve:
        return n == 2 && pt(0) && !pt(1) && c.refs[0].object != c.refs[1].object;
    case Kind::Collinear:
    case Kind::Parallel:
    case Kind::Perpendicular:
    case Kind::Angle:
        return n == 2 && line(0) && line(1) && apart;
    case Kind::Concentric:
        return n == 2 && round(0) && round(1) && apart;
    case Kind::Fix:
        return n == 1;
    case Kind::Horizontal:
    case Kind::Vertical:
        return (n == 1 && line(0)) || (n == 2 && pt(0) && pt(1) && apart);
    case Kind::Tangent:
        return n == 2 && apart && !pt(0) && !pt(1) && (round(0) || round(1));
    case Kind::Symmetric:
        return n == 3 && line(2) && apart && ((pt(0) && pt(1)) || (line(0) && line(1)) || (round(0) && round(1)));
    case Kind::Equal:
        return n == 2 && apart && ((line(0) && line(1)) || (round(0) && round(1)));
    case Kind::Smooth: {
        // At least one end of a spline; the other, an end of a spline, line, arc or open polyline.
        if (n != 2 || !pt(0) || !pt(1) || c.refs[0].object == c.refs[1].object) {
            return false;
        }
        const Shape& a = shapes.at(c.refs[0].object);
        const Shape& b = shapes.at(c.refs[1].object);
        return (a.kind == Shape::Kind::Spline || b.kind == Shape::Kind::Spline) && end_of(a, c.refs[0].part).ok &&
               end_of(b, c.refs[1].part).ok;
    }
    case Kind::Radius:
    case Kind::Diameter:
        return n == 1 && round(0);
    }
    return false;
}

void begin_constraint(Constraint& c, const ConstrainedShapes& shapes) {
    c.mode = 0;
    if (c.kind == Kind::Fix) {
        if (c.refs[0].point) {
            const Vec2 p = point_at(shapes, c.refs[0]);
            c.fixed = {p.x, p.y};
        } else {
            c.fixed = shapes.at(c.refs[0].object).v;
        }
        return;
    }
    if (c.kind == Kind::Angle) {
        // The smaller angle between the two lines as they are drawn: which of the ways it is
        // measured makes the constraint hold right now.
        c.value = measured(c, shapes);
        std::uint8_t best = 0;
        double least = std::numeric_limits<double>::max();
        for (std::uint8_t m = 0; m < 4; ++m) {
            c.mode = m;
            std::vector<double> r;
            residuals(c, shapes, shapes, r);
            if (std::abs(r[0]) < least - 1e-9) {
                least = std::abs(r[0]);
                best = m;
            }
        }
        c.mode = best;
        return;
    }
    if (c.kind == Kind::Tangent || c.kind == Kind::Symmetric || c.kind == Kind::DistanceX || c.kind == Kind::DistanceY) {
        const auto error = [&] {
            std::vector<double> r;
            residuals(c, shapes, shapes, r);
            double e = 0.0;
            for (const double x : r) {
                e += x * x;
            }
            return e;
        };
        if (c.kind == Kind::DistanceX || c.kind == Kind::DistanceY) {
            const Vec2 d = point_at(shapes, c.refs[1]) - point_at(shapes, c.refs[0]);
            c.mode = (c.kind == Kind::DistanceX ? d.x : d.y) < 0.0 ? 1 : 0;
            return;
        }
        const double as_is = error();
        c.mode = 1;
        if (!(error() < as_is)) {
            c.mode = 0;
        }
    }
}

double measured(const Constraint& c, const ConstrainedShapes& shapes) {
    switch (c.kind) {
    case Kind::Distance:
        return distance(point_at(shapes, c.refs[0]), point_at(shapes, c.refs[1]));
    case Kind::DistanceX:
        return std::abs(point_at(shapes, c.refs[1]).x - point_at(shapes, c.refs[0]).x);
    case Kind::DistanceY:
        return std::abs(point_at(shapes, c.refs[1]).y - point_at(shapes, c.refs[0]).y);
    case Kind::Radius:
        return curve_at(shapes, c.refs[0]).r;
    case Kind::Diameter:
        return 2.0 * curve_at(shapes, c.refs[0]).r;
    case Kind::Angle: {
        // Seen from where the lines meet: each points away from it.
        Curve a = curve_at(shapes, c.refs[0]);
        Curve b = curve_at(shapes, c.refs[1]);
        Vec2 u = a.b - a.a;
        Vec2 w = b.b - b.a;
        if (const double bent = cross(u, w); std::abs(bent) > 1e-12 * length(u) * length(w)) {
            const Vec2 meet = a.a + u * (cross(b.a - a.a, w) / bent);
            u = dot((a.a + a.b) * 0.5 - meet, u) < 0.0 ? u * -1.0 : u;
            w = dot((b.a + b.b) * 0.5 - meet, w) < 0.0 ? w * -1.0 : w;
        }
        return to_degrees(std::abs(std::atan2(cross(u, w), dot(u, w))));
    }
    default:
        return 0.0;
    }
}

double constraint_error(const Constraint& c, const ConstrainedShapes& shapes) {
    if (!all_there(c, shapes)) {
        return std::numeric_limits<double>::infinity();
    }
    std::vector<double> r;
    residuals(c, shapes, shapes, r);
    double e = 0.0;
    for (const double x : r) {
        e = std::max(e, std::abs(x));
    }
    return e;
}

namespace {
/// The held parts move `held_weight` as easily as the others; 0: not at all.
bool solve_holding(const std::vector<Constraint>& constraints, ConstrainedShapes& shapes,
                   const std::vector<ConstraintRef>& held, double held_weight) {
    const ConstrainedShapes before = shapes;
    std::set<std::uint16_t> still;
    for (const Constraint& c : constraints) {
        if (!all_there(c, shapes)) {
            return false;
        }
        if (c.kind == Kind::Fix && !c.refs[0].point) {
            Shape& s = shapes.at(c.refs[0].object);
            if (s.v.size() == c.fixed.size()) {
                s.v = c.fixed;
            }
            still.insert(c.refs[0].object);
        }
    }
    // The unknowns: the numbers of every shape that is not fixed.
    double size = 1e-6;
    for (const auto& [id, s] : shapes) {
        for (std::size_t i = 0; i < s.point_count(); ++i) {
            size = std::max(size, distance(s.point(i), shapes.begin()->second.point(0)));
        }
        if (s.kind == Shape::Kind::Circle || s.kind == Shape::Kind::Arc) {
            size = std::max(size, s.v[2]);
        }
    }
    std::vector<Unknown> x;
    std::map<std::uint16_t, std::size_t> first; // a shape's first unknown
    for (auto& [id, s] : shapes) {
        if (still.contains(id)) {
            continue;
        }
        first[id] = x.size();
        for (std::size_t i = 0; i < s.v.size(); ++i) {
            const bool angle = s.kind == Shape::Kind::Arc && i >= 3;
            const double r = angle ? std::max(s.v[2], 1e-9) : 1.0;
            x.push_back({&s.v[i], 1.0 / (r * r), angle ? 1e-7 : 1e-7 * size});
        }
    }
    for (const ConstraintRef& h : held) {
        const auto at = first.find(h.object);
        if (at == first.end() || !(there(shapes, h) || (!h.point && shapes.at(h.object).kind == Shape::Kind::Spline && h.part == 0))) {
            continue;
        }
        for (const std::size_t i : numbers_of(shapes.at(h.object), h)) {
            Unknown& u = x[at->second + i];
            u.weight = u.weight * held_weight;
        }
    }
    const auto all = [&](std::vector<double>& out) {
        out.clear();
        for (const Constraint& c : constraints) {
            residuals(c, shapes, before, out);
        }
    };
    const auto norm = [](const std::vector<double>& r) {
        double s = 0.0;
        for (const double e : r) {
            s += e * e;
        }
        return std::sqrt(s);
    };
    const double good = 1e-10 * size;
    std::vector<double> r;
    all(r);
    const std::size_t m = r.size();
    const std::size_t n = x.size();
    double error = norm(r);
    double damping = 1e-12;
    std::vector<double> jacobian;
    std::vector<double> plus;
    std::vector<double> minus;
    bool polished = error <= good; // once good enough, one step more takes the last digits
    for (int round = 0; round < 80 && (error > good || !polished) && m > 0 && n > 0 && m <= 2000; ++round) {
        const bool last = error <= good;
        polished = polished || last;
        // Each constraint's rows depend on its own shapes' numbers only.
        jacobian.assign(m * n, 0.0);
        std::size_t row = 0;
        for (const Constraint& c : constraints) {
            plus.clear();
            residuals(c, shapes, before, plus);
            const std::size_t rows = plus.size();
            std::set<std::uint16_t> seen;
            for (const ConstraintRef& ref : c.refs) {
                const auto at = first.find(ref.object);
                if (at == first.end() || !seen.insert(ref.object).second) {
                    continue;
                }
                for (std::size_t k = 0; k < shapes.at(ref.object).v.size(); ++k) {
                    Unknown& u = x[at->second + k];
                    const double was = *u.at;
                    plus.clear();
                    minus.clear();
                    *u.at = was + u.step;
                    residuals(c, shapes, before, plus);
                    *u.at = was - u.step;
                    residuals(c, shapes, before, minus);
                    *u.at = was;
                    for (std::size_t i = 0; i < rows; ++i) {
                        jacobian[(row + i) * n + at->second + k] = (plus[i] - minus[i]) / (2.0 * u.step);
                    }
                }
            }
            row += rows;
        }
        // The least weighted move that takes the residuals to 0: W Jt (J W Jt + damping)^-1 r.
        std::vector<double> square(m * m, 0.0);
        double largest = 1e-300;
        for (std::size_t i = 0; i < m; ++i) {
            for (std::size_t j = 0; j <= i; ++j) {
                double s = 0.0;
                for (std::size_t k = 0; k < n; ++k) {
                    s += jacobian[i * n + k] * x[k].weight * jacobian[j * n + k];
                }
                square[i * m + j] = square[j * m + i] = s;
            }
            largest = std::max(largest, square[i * m + i]);
        }
        std::vector<double> kept(n);
        for (std::size_t k = 0; k < n; ++k) {
            kept[k] = *x[k].at;
        }
        bool better = false;
        for (int tries = 0; tries < (last ? 1 : 16) && !better; ++tries) {
            std::vector<double> a = square;
            std::vector<double> y = r;
            for (std::size_t i = 0; i < m; ++i) {
                a[i * m + i] += damping * largest;
            }
            if (solve_system(a, y, m)) {
                for (std::size_t k = 0; k < n; ++k) {
                    double s = 0.0;
                    for (std::size_t i = 0; i < m; ++i) {
                        s += jacobian[i * n + k] * y[i];
                    }
                    *x[k].at = kept[k] - s * x[k].weight;
                }
                bool sound = true;
                for (const auto& [id, s] : shapes) {
                    const bool rounded = s.kind == Shape::Kind::Circle || s.kind == Shape::Kind::Arc;
                    sound = sound && (!rounded || s.v[2] > 1e-9 * size);
                }
                std::vector<double> next;
                all(next);
                const double e = norm(next);
                if (sound && std::isfinite(e) && e < error) {
                    r = std::move(next);
                    error = e;
                    better = true;
                    damping = std::max(damping * 0.1, 1e-14);
                    continue;
                }
                for (std::size_t k = 0; k < n; ++k) {
                    *x[k].at = kept[k];
                }
            }
            damping = std::min(damping * 10.0, 1e6);
        }
        if (!better) {
            break;
        }
    }
    if (error > 1e-7 * size) {
        shapes = before;
        return false;
    }
    // Nothing drawn shrinks to a point to satisfy it.
    for (const auto& [id, s] : shapes) {
        for (std::size_t i = 0; i < s.curve_count(); ++i) {
            const Curve k = s.curve(i);
            const Curve was = before.at(id).curve(i);
            if (!k.round() && distance(k.a, k.b) < 1e-7 * size && distance(was.a, was.b) > 1e-6 * size) {
                shapes = before;
                return false;
            }
        }
    }
    return true;
}
} // namespace

namespace {
/// Lines that must stay parallel or square to a line that is held (one just turned, say) start
/// by turning about their middles, the shorter way, to the direction that asks for. They keep
/// their length, and the solver is not left to find a direction from where a quarter turn makes
/// the first step meaningless. What the solver then finishes is the rest of the constraints.
void turn_followers(const std::vector<Constraint>& constraints, ConstrainedShapes& shapes,
                    const std::vector<ConstraintRef>& held) {
    std::set<std::uint16_t> driven;
    for (const ConstraintRef& h : held) {
        driven.insert(h.object);
    }
    std::set<std::uint16_t> fixed;
    for (const Constraint& c : constraints) {
        if (c.kind == Kind::Fix && !c.refs.empty() && !c.refs[0].point) {
            fixed.insert(c.refs[0].object);
        }
    }
    const auto plain_line = [&](const ConstraintRef& r) {
        const auto at = shapes.find(r.object);
        return !r.point && at != shapes.end() && at->second.kind == Shape::Kind::Line && at->second.v.size() == 4;
    };
    for (bool more = true; more;) {
        more = false;
        for (const Constraint& c : constraints) {
            if ((c.kind != Kind::Parallel && c.kind != Kind::Perpendicular) || c.refs.size() != 2 ||
                !plain_line(c.refs[0]) || !plain_line(c.refs[1])) {
                continue;
            }
            for (std::size_t k = 0; k < 2; ++k) {
                const std::uint16_t from = c.refs[k].object;
                const std::uint16_t to = c.refs[1 - k].object;
                if (!driven.contains(from) || driven.contains(to) || fixed.contains(to)) {
                    continue;
                }
                driven.insert(to);
                more = true;
                const Shape& src = shapes.at(from);
                Shape& line = shapes.at(to);
                const Vec2 d = Vec2{src.v[2], src.v[3]} - Vec2{src.v[0], src.v[1]};
                const Vec2 a{line.v[0], line.v[1]};
                const Vec2 b{line.v[2], line.v[3]};
                if (distance(d, Vec2{}) < 1e-12 || distance(a, b) < 1e-12) {
                    continue;
                }
                Vec2 want = unit(d);
                if (c.kind == Kind::Perpendicular) {
                    want = Vec2{-want.y, want.x};
                }
                if (dot(want, b - a) < 0.0) {
                    want = want * -1.0;
                }
                const Vec2 middle = (a + b) * 0.5;
                const Vec2 half = want * (distance(a, b) * 0.5);
                line.v = {middle.x - half.x, middle.y - half.y, middle.x + half.x, middle.y + half.y};
            }
        }
    }
}

/// What to hold when a held spline has to join smoothly to a line, an arc or a polyline that
/// cannot bend as its end does: the other curve, and the spline bends instead.
std::vector<ConstraintRef> splines_give_way(const std::vector<Constraint>& constraints, const ConstrainedShapes& shapes,
                                            std::vector<ConstraintRef> held) {
    const auto holds = [&](std::uint16_t id) {
        return std::any_of(held.begin(), held.end(), [&](const ConstraintRef& h) { return h.object == id; });
    };
    for (const Constraint& c : constraints) {
        if (c.kind != Kind::Smooth || !all_there(c, shapes)) {
            continue;
        }
        for (std::size_t k = 0; k < 2; ++k) {
            const ConstraintRef& spline = c.refs[k];
            const ConstraintRef& other = c.refs[1 - k];
            const Shape::Kind kind = shapes.at(other.object).kind;
            if (shapes.at(spline.object).kind != Shape::Kind::Spline || kind == Shape::Kind::Spline ||
                !holds(spline.object) || holds(other.object)) {
                continue;
            }
            std::erase_if(held, [&](const ConstraintRef& h) { return h.object == spline.object; });
            const bool last = kind == Shape::Kind::Polyline && other.part > 0;
            held.push_back({other.object, static_cast<std::uint16_t>(last ? other.part - 1 : 0), false});
        }
    }
    return held;
}
} // namespace

bool solve_constraints(const std::vector<Constraint>& constraints, ConstrainedShapes& shapes,
                       const std::vector<ConstraintRef>& held) {
    if (!held.empty()) {
        ConstrainedShapes turned = shapes;
        turn_followers(constraints, turned, held);
        const bool changed = std::any_of(turned.begin(), turned.end(), [&](const auto& s) { return s.second.v != shapes.at(s.first).v; });
        if (changed && (solve_holding(constraints, turned, held, 0.0) || solve_holding(constraints, turned, held, 1e-5))) {
            shapes = std::move(turned);
            return true;
        }
    }
    if (!held.empty() && solve_holding(constraints, shapes, held, 0.0)) {
        return true;
    }
    const std::vector<ConstraintRef> bent = splines_give_way(constraints, shapes, held);
    return (bent != held && solve_holding(constraints, shapes, bent, 0.0)) || solve_holding(constraints, shapes, held, 1e-5);
}

std::vector<Constraint> infer_constraints(const ConstrainedShapes& shapes, double tolerance) {
    std::vector<Constraint> out;
    const double slack = std::sin(to_radians(1.0)); // a degree
    const auto add = [&](Kind kind, std::vector<ConstraintRef> refs) {
        Constraint c;
        c.kind = kind;
        c.refs = std::move(refs);
        if (constraint_fits(c, shapes)) {
            begin_constraint(c, shapes);
            out.push_back(std::move(c));
        }
    };
    // Points at one place: each to the first of them.
    std::vector<std::pair<Vec2, ConstraintRef>> places;
    std::vector<ConstraintRef> lines;
    std::vector<ConstraintRef> rounds;
    std::set<std::pair<std::uint16_t, std::uint16_t>> joined;
    for (const auto& [id, s] : shapes) {
        for (std::uint16_t i = 0; i < s.point_count(); ++i) {
            if (s.kind == Shape::Kind::Circle || (s.kind != Shape::Kind::Polyline && i == 2)) {
                continue; // middles and centres are not ends
            }
            const Vec2 p = s.point(i);
            const ConstraintRef ref{id, i, true};
            const auto at = std::find_if(places.begin(), places.end(), [&](const auto& q) {
                return q.second.object != id && distance(q.first, p) <= tolerance;
            });
            if (at != places.end()) {
                add(Kind::Coincident, {at->second, ref});
                joined.insert(std::minmax(at->second.object, id));
            } else {
                places.emplace_back(p, ref);
            }
        }
        for (std::uint16_t i = 0; i < s.curve_count(); ++i) {
            (s.curve(i).round() ? rounds : lines).push_back({id, i, false});
        }
    }
    // Rounds that share a centre; what touches at a shared end smoothly.
    for (std::size_t i = 0; i < rounds.size(); ++i) {
        const Curve a = curve_at(shapes, rounds[i]);
        for (std::size_t j = 0; j < i; ++j) {
            if (distance(a.a, curve_at(shapes, rounds[j]).a) <= tolerance) {
                add(Kind::Concentric, {rounds[j], rounds[i]});
                break;
            }
        }
        const auto touch = [&](const ConstraintRef& other) {
            if (other.object == rounds[i].object ? true : !joined.contains(std::minmax(other.object, rounds[i].object))) {
                return;
            }
            Constraint c;
            c.kind = Kind::Tangent;
            c.refs = {other, rounds[i]};
            if (!constraint_fits(c, shapes)) {
                return;
            }
            begin_constraint(c, shapes);
            if (constraint_error(c, shapes) <= std::max(tolerance, 1e-3 * a.r)) {
                out.push_back(std::move(c));
            }
        };
        for (const ConstraintRef& l : lines) {
            touch(l);
        }
        for (std::size_t j = 0; j < i; ++j) {
            touch(rounds[j]);
        }
    }
    // Lines: level or upright, else parallel or square to one before.
    std::vector<ConstraintRef> slanted;
    for (const ConstraintRef& l : lines) {
        const Curve k = curve_at(shapes, l);
        if (distance(k.a, k.b) <= tolerance) {
            continue;
        }
        const Vec2 u = unit(k.b - k.a);
        if (std::abs(u.y) < slack) {
            add(Kind::Horizontal, {l});
            continue;
        }
        if (std::abs(u.x) < slack) {
            add(Kind::Vertical, {l});
            continue;
        }
        bool related = false;
        for (const ConstraintRef& o : slanted) {
            const Curve q = curve_at(shapes, o);
            const Vec2 w = unit(q.b - q.a);
            if (std::abs(cross(u, w)) < slack) {
                add(Kind::Parallel, {o, l});
                related = true;
            } else if (std::abs(dot(u, w)) < slack) {
                add(Kind::Perpendicular, {o, l});
                related = true;
            }
            if (related) {
                break;
            }
        }
        if (!related) {
            slanted.push_back(l);
        }
    }
    return out;
}

// --- names and expressions ----------------------------------------------------------------

namespace {
bool name_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; }
std::string lowered(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}
constexpr const char* kFunctions[] = {"sin", "cos", "tan", "asin", "acos", "atan", "sqrt", "abs", "round", "trunc",
                                      "floor", "ceil", "ln", "log", "exp", "max", "min", "pi", "e"};

/// Numbers, names, + - * / ^ and brackets, and functions of angles in degrees.
class Expression {
public:
    using Lookup = std::function<std::optional<double>(const std::string&)>;
    Expression(std::string_view s, Lookup lookup) : s_(s), lookup_(std::move(lookup)) {}
    std::optional<double> value(std::string& error) {
        const double v = sum();
        skip();
        if (error_.empty() && at_ != s_.size()) {
            error_ = "\"" + std::string(s_) + "\" is not an expression.";
        }
        if (error_.empty() && !std::isfinite(v)) {
            error_ = "\"" + std::string(s_) + "\" has no value.";
        }
        error = error_;
        return error_.empty() ? std::optional(v) : std::nullopt;
    }

private:
    void bad() {
        if (error_.empty()) {
            error_ = "\"" + std::string(s_) + "\" is not an expression.";
        }
        at_ = s_.size();
    }
    void skip() {
        while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\t')) {
            ++at_;
        }
    }
    bool take(char c) {
        skip();
        if (at_ < s_.size() && s_[at_] == c) {
            ++at_;
            return true;
        }
        return false;
    }
    double sum() {
        double v = product();
        for (;;) {
            if (take('+')) {
                v += product();
            } else if (take('-')) {
                v -= product();
            } else {
                return v;
            }
        }
    }
    double product() {
        double v = power();
        for (;;) {
            if (take('*')) {
                v *= power();
            } else if (take('/')) {
                v /= power();
            } else {
                return v;
            }
        }
    }
    double power() {
        if (++depth_ > 200) {
            bad();
            return 0.0;
        }
        double v = 0.0;
        if (take('-')) {
            v = -power();
        } else {
            v = single();
            if (take('^')) {
                v = std::pow(v, power());
            }
        }
        --depth_;
        return v;
    }
    double single() {
        if (take('(')) {
            const double v = sum();
            if (!take(')')) {
                bad();
            }
            return v;
        }
        skip();
        if (at_ < s_.size() && (std::isalpha(static_cast<unsigned char>(s_[at_])) != 0 || s_[at_] == '_')) {
            const std::size_t from = at_;
            while (at_ < s_.size() && name_char(s_[at_])) {
                ++at_;
            }
            return named(lowered(s_.substr(from, at_ - from)));
        }
        double v = 0.0;
        const char* first = s_.data() + at_;
        const auto [end, number] = parse_double(first, s_.data() + s_.size(), v);
        if (!number || end == first) {
            bad();
            return 0.0;
        }
        at_ += static_cast<std::size_t>(end - first);
        return v;
    }
    double named(const std::string& name) {
        if (name == "pi") {
            return kPi;
        }
        if (name == "e") {
            return std::exp(1.0);
        }
        if (std::find(std::begin(kFunctions), std::end(kFunctions), name) == std::end(kFunctions)) {
            const std::optional<double> v = lookup_(name);
            if (!v && error_.empty()) {
                error_ = "There is no parameter named \"" + name + "\".";
            }
            return v.value_or(0.0);
        }
        if (!take('(')) {
            bad();
            return 0.0;
        }
        double v = sum();
        if (name == "max" || name == "min") {
            while (take(',')) {
                const double w = sum();
                v = name == "max" ? std::max(v, w) : std::min(v, w);
            }
        }
        if (!take(')')) {
            bad();
        }
        return name == "sin"     ? std::sin(to_radians(v))
               : name == "cos"   ? std::cos(to_radians(v))
               : name == "tan"   ? std::tan(to_radians(v))
               : name == "asin"  ? to_degrees(std::asin(v))
               : name == "acos"  ? to_degrees(std::acos(v))
               : name == "atan"  ? to_degrees(std::atan(v))
               : name == "sqrt"  ? std::sqrt(v)
               : name == "abs"   ? std::abs(v)
               : name == "round" ? std::round(v)
               : name == "trunc" ? std::trunc(v)
               : name == "floor" ? std::floor(v)
               : name == "ceil"  ? std::ceil(v)
               : name == "ln"    ? std::log(v)
               : name == "log"   ? std::log10(v)
               : name == "exp"   ? std::exp(v)
                                 : v;
    }

    std::string_view s_;
    Lookup lookup_;
    std::string error_;
    std::size_t at_ = 0;
    int depth_ = 0;
};
} // namespace

bool same_parameter_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

bool parameter_name_ok(std::string_view name) {
    if (name.empty() || name.size() > 60 || std::isdigit(static_cast<unsigned char>(name.front())) != 0) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), name_char) &&
           std::none_of(std::begin(kFunctions), std::end(kFunctions), [&](const char* f) { return same_parameter_name(f, name); });
}

std::string evaluate_parameters(ConstraintSet& set) {
    struct Item {
        const std::string* expression = nullptr;
        double* value = nullptr;
        ConstraintKind kind = ConstraintKind::Fix; ///< Fix: a user parameter
        int state = 0;                             ///< 1 being worked out, 2 done
    };
    std::map<std::string, Item> items;
    for (Parameter& p : set.parameters) {
        items[lowered(p.name)] = {&p.expression, &p.value, ConstraintKind::Fix, 0};
    }
    for (Constraint& c : set.constraints) {
        if (is_dimensional(c.kind)) {
            items[lowered(c.name)] = {&c.expression, &c.value, c.kind, 0};
        }
    }
    std::string error;
    const std::function<std::optional<double>(const std::string&)> work = [&](const std::string& name) -> std::optional<double> {
        const auto at = items.find(name);
        if (at == items.end()) {
            return std::nullopt;
        }
        Item& item = at->second;
        if (item.state == 2) {
            return *item.value;
        }
        if (item.state == 1) {
            error = error.empty() ? "\"" + name + "\" depends on itself." : error;
            return 0.0;
        }
        item.state = 1;
        std::string wrong;
        const std::optional<double> v = Expression(*item.expression, work).value(wrong);
        if (!v) {
            error = error.empty() ? wrong : error;
            return 0.0;
        }
        if (item.kind != ConstraintKind::Fix && !(*v > 0.0) && error.empty()) {
            error = "The value of \"" + name + "\" must be more than 0.";
        }
        if (item.kind == ConstraintKind::Angle && *v >= 180.0 && error.empty()) {
            error = "The angle \"" + name + "\" must be less than 180.";
        }
        *item.value = *v;
        item.state = 2;
        return v;
    };
    for (auto& [name, item] : items) {
        if (error.empty()) {
            (void)work(name);
        }
    }
    return error;
}

std::string rename_in_expression(std::string_view expression, std::string_view name, std::string_view with) {
    std::string out;
    for (std::size_t i = 0; i < expression.size();) {
        if (std::isalpha(static_cast<unsigned char>(expression[i])) != 0 || expression[i] == '_') {
            std::size_t end = i;
            while (end < expression.size() && name_char(expression[end])) {
                ++end;
            }
            const std::string_view word = expression.substr(i, end - i);
            out += same_parameter_name(word, name) ? with : word;
            i = end;
        } else if (std::isdigit(static_cast<unsigned char>(expression[i])) != 0) {
            // 1e5 is a number, whatever is named e5.
            while (i < expression.size() && (name_char(expression[i]) || expression[i] == '.')) {
                out += expression[i++];
            }
        } else {
            out += expression[i++];
        }
    }
    return out;
}

std::string free_parameter_name(const ConstraintSet& set, std::string_view stem) {
    for (int i = 1;; ++i) {
        const std::string name = std::string(stem) + std::to_string(i);
        const bool used =
            std::any_of(set.parameters.begin(), set.parameters.end(), [&](const Parameter& p) { return same_parameter_name(p.name, name); }) ||
            std::any_of(set.constraints.begin(), set.constraints.end(), [&](const Constraint& c) { return same_parameter_name(c.name, name); });
        if (!used) {
            return name;
        }
    }
}

std::vector<ConstraintMark> constraint_marks(const ConstraintSet& set, const ConstrainedShapes& shapes) {
    std::vector<ConstraintMark> out;
    std::map<std::pair<double, double>, std::uint8_t> row;
    const auto put = [&](Vec2 at, ConstraintKind kind) {
        std::uint8_t& slot = row[{at.x, at.y}];
        if (slot < 20) {
            out.push_back({at, kind, slot++});
        }
    };
    for (const Constraint& c : set.constraints) {
        if (is_dimensional(c.kind) || !all_there(c, shapes)) {
            continue; // a dimensional one shows as its dimension
        }
        if (c.kind == Kind::Coincident || c.kind == Kind::Smooth) {
            put(point_at(shapes, c.refs[0]), c.kind);
            continue;
        }
        for (const ConstraintRef& r : c.refs) {
            if (r.point) {
                put(point_at(shapes, r), c.kind);
                continue;
            }
            const Curve k = curve_at(shapes, r);
            const Shape& s = shapes.at(r.object);
            Vec2 at = (k.a + k.b) * 0.5;
            if (s.kind == Shape::Kind::Circle) {
                at = k.a + Vec2{k.r * std::sqrt(0.5), k.r * std::sqrt(0.5)};
            } else if (s.kind == Shape::Kind::Arc) {
                double sweep = std::fmod(s.v[4] - s.v[3], kTwoPi);
                sweep = sweep <= 0.0 ? sweep + kTwoPi : sweep;
                const double a = s.v[3] + sweep * 0.5;
                at = k.a + Vec2{k.r * std::cos(a), k.r * std::sin(a)};
            } else if (k.round()) {
                const std::size_t n = s.v.size() / 2;
                const Vec2 p = s.point(r.part);
                const Vec2 q = s.point((r.part + 1u) % n);
                const double bulge = s.bulges[r.part];
                at = (p + q) * 0.5 + Vec2{(q - p).y, -(q - p).x} * (bulge * 0.5);
            }
            put(at, c.kind);
        }
    }
    return out;
}

} // namespace musacad::core
