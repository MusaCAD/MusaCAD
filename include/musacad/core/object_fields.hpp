// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/core/entity_handle.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/units.hpp"

namespace musacad::core {
class GeometryStore;
class IGeometryKernel;
} // namespace musacad::core

namespace musacad::core::text {

/// A property of an object that a field shows (`%<\AcObjProp Object(%<\_ObjId 7>%).Area>%`).
struct ObjectProperty {
    enum class Kind : std::uint8_t { Length, Area, Angle, Number, Point, Text };
    std::string name; ///< AutoCAD's: "Area", "Center", "StartPoint"
    Kind kind = Kind::Text;
    double number = 0.0; ///< an angle in radians
    Vec2 point{};
    std::string text{};
    friend bool operator==(const ObjectProperty&, const ObjectProperty&) = default;
};

/// What a field can show of the object at `h`: the kind, the layer and the geometry.
[[nodiscard]] std::vector<ObjectProperty> object_properties(const GeometryStore& store, const IGeometryKernel& kernel,
                                                            EntityHandle h);

/// The objects fields refer to, by EntityProps::field_id.
using ObjectProperties = std::map<std::uint32_t, std::vector<ObjectProperty>>;

/// A number for an object that has none, which nothing in the drawing (`objects`: all of its
/// objects, and the blocks) uses and `given` does not
/// have; it is added to `given`. Any free one, not the next: a field may still name an object
/// erased long ago. 0 when all 65535 are used.
[[nodiscard]] std::uint16_t free_object_number(const GeometryStore& store,
                                               std::span<const EntityHandle> objects,
                                               std::set<std::uint16_t>& given);

struct FieldContext;
/// make_field_context for a drawing at hand: with its properties, dates and units, and the
/// objects its fields refer to.
[[nodiscard]] FieldContext field_context_of(const GeometryStore& store, const IGeometryKernel& kernel,
                                            std::string_view document_path);

/// `p` in the drawing's units, or as AutoCAD's format code says: %lu1..6 and %au0..4 (the
/// unit format), %pr0..8 (precision), %ct8[f] (multiplied by f), %ps[before,after],
/// %pt1/2/3 (only X, Y, both), %tc1..4 (a text's case) and %th44 (thousands with a comma).
[[nodiscard]] std::string format_property(const ObjectProperty& p, std::string_view format, const DrawingUnits& units);

/// The value of a formula (`\AcExpr (3.5*2)`): numbers, + - * / ^ and brackets.
[[nodiscard]] std::optional<double> formula_value(std::string_view expression);

} // namespace musacad::core::text
