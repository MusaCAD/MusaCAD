// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/core/math/math.hpp"

namespace musacad::core {

struct BlockDef;

/// A dynamic block's visibility state: its name and the objects it hides, by their
/// EntityProps::field_id in the definition.
struct BlockVisibilityState {
    std::string name;
    std::vector<std::uint32_t> hidden;
    friend bool operator==(const BlockVisibilityState&, const BlockVisibilityState&) = default;
};

/// A dynamic block's parameter: what a reference can set for itself. Its points are in the
/// definition's coordinates.
struct BlockParameter {
    enum class Kind : std::uint8_t {
        Point,      ///< a point to drag; the value is how far it was moved
        Linear,     ///< a distance from `a` towards `b`
        Rotation,   ///< an angle about `a`; `b` is where its grip is
        Flip,       ///< mirrored about the line `a`-`b`, or not
        Visibility, ///< one of `states`; `a` is where its grip is
        // An array's (BlockArray): not for the Block Editor to give.
        Count,   ///< how many: a whole number from 1
        Spacing, ///< a distance either way, from one to the next
        Sweep,   ///< the angle a polar array fills: up to a full turn either way
        Switch,  ///< 1 yes, 0 no
    };
    Kind kind = Kind::Linear;
    std::string name; ///< what Properties calls it; no two of a block's are the same
    Vec2 a{};
    Vec2 b{};
    double step = 0.0; ///< the value set of a distance or an angle: an increment...
    double min = 0.0;  ///< ...a smallest and a largest value (0: none)...
    double max = 0.0;
    std::vector<double> list; ///< ...or the only values it takes
    std::vector<BlockVisibilityState> states;
    friend bool operator==(const BlockParameter&, const BlockParameter&) = default;
};

/// What happens to some of the block's objects when a parameter's value changes.
struct BlockAction {
    enum class Kind : std::uint8_t { Move, Stretch, Scale, Array, Rotate, Flip };
    Kind kind = Kind::Move;
    std::uint32_t parameter = 0;        ///< index into DynamicBlock::parameters
    std::vector<std::uint32_t> members; ///< the objects, by EntityProps::field_id
    bool whole = false;                 ///< every object of the block: the other parameters go along
    Vec2 lo{};                          ///< Stretch: the frame
    Vec2 hi{};
    double spacing = 0.0;    ///< Array: from one column to the next
    double multiplier = 1.0; ///< Move and Stretch: how much of the change they follow...
    double offset = 0.0;     ///< ...and at what angle from it (radians)
    friend bool operator==(const BlockAction&, const BlockAction&) = default;
};

/// An associative array (ARRAYRECT, ARRAYPOLAR, ARRAYPATH): the block holds the objects of one
/// item, and the array's numbers are its parameters, so a reference has its own, in this order:
///   Rectangular  Columns, Column spacing, Rows, Row spacing
///   Polar        Items, Fill angle, Rows, Row spacing, Rotate items
///   Path         Items, Item spacing (0: spread over the whole path), Rows, Row spacing, Align items
struct BlockArray {
    enum class Kind : std::uint8_t { None, Rectangular, Polar, Path };
    Kind kind = Kind::None;
    Vec2 base{};        ///< the first item's base point
    Vec2 center{};      ///< Polar
    double angle = 0.0; ///< Rectangular: the rows' direction
    std::vector<Vec2> path; ///< Path: the curve, as points; the first item is at its start
    friend bool operator==(const BlockArray&, const BlockArray&) = default;
};

/// The most objects in one array.
inline constexpr std::size_t kArrayItemLimit = 100000;

struct DynamicBlock {
    std::vector<BlockParameter> parameters;
    std::vector<BlockAction> actions;
    BlockArray array{};
    [[nodiscard]] bool empty() const noexcept { return parameters.empty(); }
    friend bool operator==(const DynamicBlock&, const DynamicBlock&) = default;
};

/// A parameter's value: `x` the distance, the angle turned (radians), 1 for flipped, or the
/// visibility state's index; a Point's movement in both.
using ParameterValues = std::vector<Vec2>;

/// The values the definition is drawn with.
[[nodiscard]] ParameterValues default_values(const DynamicBlock& d);

/// `value` held to the parameter's value set (and to what the parameter can be).
[[nodiscard]] Vec2 allowed_value(const BlockParameter& p, Vec2 value);

/// `values` under the parameters of `from`, for the parameters of `to`: they follow their names.
[[nodiscard]] ParameterValues values_by_name(const DynamicBlock& from, const ParameterValues& values,
                                             const DynamicBlock& to);

/// The block as a reference with these values shows it: its content only (no parameters).
[[nodiscard]] BlockDef evaluate_dynamic(const BlockDef& def, const ParameterValues& values);

/// The parameters of an array of this kind, in their order.
[[nodiscard]] std::vector<BlockParameter> array_parameters(BlockArray::Kind kind);

/// Where the items are: each turned by `turn` about the array's base point, then moved. The
/// first is the item itself. At most `most` of them.
struct ArrayPlace {
    Vec2 move{};
    double turn = 0.0;
};
[[nodiscard]] std::vector<ArrayPlace> array_places(const BlockArray& array, const ParameterValues& values,
                                                   std::size_t most);
/// Whether an array with these values has no more than kArrayItemLimit objects.
[[nodiscard]] bool array_items_fit(const BlockDef& def, const ParameterValues& values);
/// "Array (Rectangular)", as AutoCAD's Properties and LIST name it.
[[nodiscard]] std::string_view array_kind_name(BlockArray::Kind kind);

/// Turns a block's objects about `about`, then moves them.
void move_block_content(BlockDef& def, Vec2 about, double turn, Vec2 move);

/// The parameters where a reference with these values has them, for their grips.
struct PlacedParameter {
    Vec2 a{};
    Vec2 b{};              ///< as the parameter's, now
    Vec2 grip{};           ///< the parameter's grip
    bool no_grip = false;  ///< it has none: Properties sets it
    bool mirrored = false; ///< an odd number of flips took it along: its angle runs the other way
};
[[nodiscard]] std::vector<PlacedParameter> placed_parameters(const DynamicBlock& d, const ParameterValues& values);

/// The value a parameter takes when its grip is dragged to `p` (in the block's coordinates).
[[nodiscard]] Vec2 value_at(const BlockParameter& param, const PlacedParameter& placed, Vec2 value, Vec2 p);

[[nodiscard]] std::string_view parameter_kind_name(BlockParameter::Kind k);
[[nodiscard]] std::string_view action_kind_name(BlockAction::Kind k);
/// Whether an action of this kind can follow a parameter of that kind.
[[nodiscard]] bool action_fits(BlockAction::Kind a, BlockParameter::Kind p);

} // namespace musacad::core
