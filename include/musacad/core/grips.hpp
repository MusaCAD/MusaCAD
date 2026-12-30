// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <vector>

#include "musacad/core/command.hpp"
#include "musacad/core/entity_handle.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/math/math.hpp"

namespace musacad::core {

/// The role of a grip, mostly informational (display + intent). The concrete edit
/// is driven by (entity kind, grip index) inside edit_for_grip_drag.
enum class GripKind : std::uint8_t {
    Move,     ///< drags the whole entity (line midpoint, circle/arc/text/dim move)
    Endpoint, ///< drags one end of a line/arc
    Radius,   ///< drags a circle/arc radius (quadrant / mid)
    Vertex,   ///< drags one polyline vertex
    DimDef,   ///< drags a dimension definition point (re-measures)
    DimLine,  ///< drags the dimension line offset (value unchanged)
    Segment,  ///< a polyline segment's midpoint: drag moves a straight segment or reshapes an arc
    Parameter,  ///< a dynamic block's parameter: a point, a distance or an angle to drag
    Flip,       ///< a dynamic block's flip: a click turns it over
    Visibility, ///< a dynamic block's visibility: a click lists the states
};

/// Polyline segment grips carry `kSegmentGripBase + segment` as their index, so they
/// never collide with the vertex grips (index = vertex). Segment s runs from vertex s
/// to vertex s + 1 (wrapping on a closed polyline).
inline constexpr std::uint32_t kSegmentGripBase = 0x40000000u;

/// The bulge of the arc from `a` to `b` that passes through `p` (AutoCAD's bulge:
/// tan(included angle / 4), positive when the arc runs counter-clockwise from a to b).
/// A `p` on the chord gives 0 (a straight segment).
[[nodiscard]] double bulge_through(Vec2 a, Vec2 p, Vec2 b);

/// A single grip handle: a world position, its role, and the per-entity index that
/// identifies it to edit_for_grip_drag.
struct Grip {
    Vec2 pos;
    GripKind kind = GripKind::Move;
    std::uint32_t index = 0;
};

/// The entity as an Add* command (parametric; carries its exact props). One home
/// for the capture used by undo, move, and grip editing.
[[nodiscard]] Command capture_entity(const GeometryStore& store, EntityHandle h);

/// The command moved by `d`, as a paste moves what it puts in.
void translate_command(Command& c, Vec2 d);

/// The handle an Add* command carries (0: none, or its properties are not given), and set it;
/// false when the command has nowhere to hold it (its properties are not given: it takes the
/// current ones). capture_entity sets it and add_command_to_store gives it to the new object.
[[nodiscard]] std::uint64_t command_handle(const Command& c);
bool set_command_handle(Command& c, std::uint64_t handle);

/// Applies an Add* command to `store`. Uses the command's props if set, else
/// `fallback` (the current-layer ByLayer props). Shared by the engine's create
/// path and the grip-drag preview (which builds onto a temporary store).
EntityHandle add_command_to_store(GeometryStore& store, const Command& cmd, EntityProps fallback);

/// Appends the grips of entity `h` (display + hit-test). Empty for kinds without
/// grips. Caller gates on selectable()/visibility.
void grips_of(const GeometryStore& store, EntityHandle h, std::vector<Grip>& out);

/// The entity edited by dragging grip `grip_index` to `newpos`, as an Add* command
/// (parametric, props preserved). If the grip isn't editable, returns the entity
/// unchanged (its capture). Never bakes tessellation; dimensions stay def-points.
/// `text_move` (0..2), a dimension's text grip dragged as the grip menu's Move with Dim
/// Line, Move Text Only or Move with Leader: the dimension takes that DIMTMOVE as its own.
/// `variant` 1, the grip menus' Lengthen (a line's or an arc's end moved along it: the line
/// keeps its direction, the arc its centre and radius); 2, Radius (an arc's middle grip:
/// the radius, the centre and the angles kept).
[[nodiscard]] Command edit_for_grip_drag(const GeometryStore& store, EntityHandle h,
                                         std::uint32_t grip_index, Vec2 newpos, int text_move = -1,
                                         int variant = 0);

} // namespace musacad::core
