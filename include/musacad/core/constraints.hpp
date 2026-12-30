// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/core/math/vec2.hpp"

// Parametric constraints: relations between objects that an edit keeps (parallel, tangent,
// coincident ...) and dimensions that drive the objects they measure, with names and
// expressions. The constraints name their objects by EntityProps::field_id, which stays with
// an object through edits. Solving works on the numbers of the shapes alone (ConstrainedShape),
// so it knows nothing of the store.

namespace musacad::core {

enum class ConstraintKind : std::uint8_t {
    Coincident,    ///< two points
    PointOnCurve,  ///< a point and a line, circle or arc
    Collinear,
    Concentric,
    Fix,           ///< a point where it was, or a whole object as it was
    Parallel,
    Perpendicular,
    Horizontal,    ///< a line, or two points
    Vertical,
    Tangent,
    Symmetric,     ///< two points, circles or lines about a line
    Equal,         ///< two lines' lengths or two circles' radii
    // Dimensional ones: they have a name and a value.
    Distance,      ///< between two points
    DistanceX,     ///< horizontally
    DistanceY,     ///< vertically
    Radius,
    Diameter,
    Angle,         ///< between two lines, in degrees
    // Last, so that the numbers of the kinds above stay as saved drawings have them.
    Smooth,        ///< the ends of a spline and another spline, line, arc or polyline: curvature continuous
};
[[nodiscard]] constexpr bool is_dimensional(ConstraintKind k) noexcept {
    return k >= ConstraintKind::Distance && k <= ConstraintKind::Angle;
}
[[nodiscard]] const char* constraint_name(ConstraintKind k) noexcept;

/// A point of an object, or one of its curves.
struct ConstraintRef {
    std::uint16_t object = 0; ///< EntityProps::field_id
    /// A point: a line's 0 start, 1 end, 2 middle; a circle's 0 centre; an arc's 0 start,
    /// 1 end, 2 centre; a polyline's vertex; a spline's 0 start, 1 end; a text's or block's 0,
    /// where it is placed.
    /// A curve: a polyline's segment, else 0.
    std::uint16_t part = 0;
    bool point = false;
    friend bool operator==(const ConstraintRef&, const ConstraintRef&) = default;
};

struct Constraint {
    ConstraintKind kind = ConstraintKind::Coincident;
    std::vector<ConstraintRef> refs{};
    std::vector<double> fixed{}; ///< Fix: the point, or the object's numbers
    /// Which of the ways to satisfy it was meant when it was made: an angle's side, a tangent
    /// circle inside or outside, the order of a symmetric line's ends.
    std::uint8_t mode = 0;
    std::string name{};       ///< a dimensional one's: d1, rad1, ang1
    std::string expression{}; ///< its value as it was given
    double value = 0.0;       ///< and worked out
    std::uint16_t dimension = 0; ///< the dimension object that shows it
    friend bool operator==(const Constraint&, const Constraint&) = default;
};

/// A user parameter (PARAMETERS).
struct Parameter {
    std::string name;
    std::string expression;
    double value = 0.0;
    friend bool operator==(const Parameter&, const Parameter&) = default;
};

struct ConstraintSet {
    std::vector<Constraint> constraints{};
    std::vector<Parameter> parameters{};
    bool bars = true; ///< CONSTRAINTBAR: the marks are shown
    [[nodiscard]] bool empty() const noexcept { return constraints.empty() && parameters.empty(); }
    friend bool operator==(const ConstraintSet&, const ConstraintSet&) = default;
};

/// An object as the numbers the constraints work on.
struct ConstrainedShape {
    enum class Kind : std::uint8_t { Line, Circle, Arc, Polyline, Place, Spline } kind = Kind::Line;
    /// Line: x y x y. Circle: x y r. Arc: x y r start end (radians). Polyline: its vertices.
    /// Place: x y. Spline: its control points, x y each.
    std::vector<double> v{};
    std::vector<double> bulges{}; ///< Polyline: one per vertex, or none
    bool closed = false;
    /// Spline: its degree and knots. It starts at its first control point and ends at its last
    /// (a clamped one), and has no curves that other constraints could use, only these two points.
    int degree = 3;
    std::vector<double> knots{};

    [[nodiscard]] std::size_t point_count() const noexcept;
    [[nodiscard]] std::size_t curve_count() const noexcept;
    [[nodiscard]] Vec2 point(std::size_t i) const;
    /// Curve `i` as a line (a, b), or with `r` > 0 a circle about a.
    struct Curve {
        Vec2 a{};
        Vec2 b{};
        double r = 0.0;
        [[nodiscard]] bool round() const noexcept { return r > 0.0; }
    };
    [[nodiscard]] Curve curve(std::size_t i) const;
};
using ConstrainedShapes = std::map<std::uint16_t, ConstrainedShape>;

/// Can the constraint be between these parts, as the shapes are?
[[nodiscard]] bool constraint_fits(const Constraint& c, const ConstrainedShapes& shapes);
/// Fills in what depends on the shapes as they are: `mode`, and a Fix's numbers.
void begin_constraint(Constraint& c, const ConstrainedShapes& shapes);
/// What a dimensional constraint measures now (degrees for an angle).
[[nodiscard]] double measured(const Constraint& c, const ConstrainedShapes& shapes);
/// How far the shapes are from what the constraint asks, in drawing units.
[[nodiscard]] double constraint_error(const Constraint& c, const ConstrainedShapes& shapes);

/// Moves the shapes the least way that satisfies `constraints`. The parts in `held` are kept
/// where they are as far as that can be. False, and the shapes as they were, when there is
/// no solution near.
[[nodiscard]] bool solve_constraints(const std::vector<Constraint>& constraints, ConstrainedShapes& shapes,
                                     const std::vector<ConstraintRef>& held);

/// The constraints that hold already between the shapes, in AutoCAD's order of preference and
/// without those the others imply (AUTOCONSTRAIN).
[[nodiscard]] std::vector<Constraint> infer_constraints(const ConstrainedShapes& shapes, double tolerance);

/// A letter or _ and then letters, digits and _, and not a function's name.
[[nodiscard]] bool parameter_name_ok(std::string_view name);
/// Works out every parameter and every dimensional constraint's value. An error message, or ""
/// (unknown names, circles of names, results that are not numbers or not positive lengths).
[[nodiscard]] std::string evaluate_parameters(ConstraintSet& set);
/// `name` replaced by `with` in an expression, where it stands as a name of its own.
[[nodiscard]] std::string rename_in_expression(std::string_view expression, std::string_view name, std::string_view with);
/// The first free name of a kind: d1, d2 ... rad1, dia1, ang1, user1.
[[nodiscard]] std::string free_parameter_name(const ConstraintSet& set, std::string_view stem);
[[nodiscard]] bool same_parameter_name(std::string_view a, std::string_view b) noexcept;

/// A parameter as the drawing window sees it: a user's, or a dimensional constraint's.
struct ParameterInfo {
    std::string name;
    std::string expression;
    double value = 0.0;
    bool dimensional = false;
    friend bool operator==(const ParameterInfo&, const ParameterInfo&) = default;
};

/// A mark near an object for each of its constraints (constraint bars).
struct ConstraintMark {
    Vec2 at{};
    ConstraintKind kind = ConstraintKind::Coincident;
    std::uint8_t slot = 0; ///< the marks at one place stand in a row
    friend bool operator==(const ConstraintMark&, const ConstraintMark&) = default;
};
[[nodiscard]] std::vector<ConstraintMark> constraint_marks(const ConstraintSet& set, const ConstrainedShapes& shapes);

} // namespace musacad::core
