// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <vector>

#include "musacad/core/math/vec2.hpp"
#include "musacad/core/placed_text.hpp"
#include "musacad/core/properties.hpp"

namespace musacad::core {

class GeometryStore;
struct InsertData;

/// A resolved world-space segment of a block instance, tagged with its display
/// properties (ByLayer/ByBlock already resolved).
struct InsertSeg {
    Vec2 a;
    Vec2 b;
    Rgb color{255, 255, 255};
    std::uint8_t lineweight = 25;
    Linetype linetype = Linetype::Continuous;
};

/// A resolved world-space filled triangle of a block instance (the band of a wide
/// polyline inside the block).
struct InsertFill {
    Vec2 a;
    Vec2 b;
    Vec2 c;
    Rgb color{255, 255, 255};
};

/// Maximum block-nesting depth resolved (guards cyclic / pathological definitions).
inline constexpr int kMaxBlockDepth = 16;

/// Resolve a model-space INSERT to world-space segments: the block definition's
/// geometry transformed by the insert's (insertion point x scale x rotation), with
/// nested inserts composed (parent x child) and depth-guarded. Each primitive
/// contributes its own connected run -- there are NO phantom connectors between
/// distinct primitives. This is THE single transformed-geometry path: the render
/// snapshot, entity bounds, pick, window/crossing, hover, and snap all go through it,
/// so the displayed, picked, and bounded geometry can never diverge.
///
/// A wide polyline inside the block contributes its centre line and, when `fills` is
/// given and FILLMODE is on, its band as triangles there; otherwise the band's outline
/// joins the segments (so bounds and picking see the width either way). `texts` takes the
/// texts and attribute values it draws, as strings and where they are.
void resolve_insert(const GeometryStore& store, const InsertData& ins, double tolerance,
                    std::vector<InsertSeg>& out, std::vector<InsertFill>* fills = nullptr,
                    std::vector<PlacedText>* texts = nullptr);

/// Block `block`'s own shape at `scale` about its base point: its geometry, its attributes
/// left out (no values, so no text), for measuring what it looks like.
void resolve_block_shape(const GeometryStore& store, std::uint16_t block, double scale, double tolerance,
                         std::vector<InsertSeg>& out);

/// What a hatch boundary takes of a reference: the edges of its lines, arcs, circles and
/// polylines (nested references too, each placed as it is), and the boxes of its texts and
/// attribute values (`texts`). Hatches, multilines and the strokes of letters are not edges.
/// Members on a layer that is off or frozen, or hidden, are left out; so is what the reference's
/// clip cuts away.
void resolve_insert_boundary(const GeometryStore& store, const InsertData& ins, double tolerance,
                             std::vector<InsertSeg>& out, std::vector<PlacedText>& texts);

/// The same for block `block` as defined, with its base point at the origin and attribute
/// defaults: the shape every plain reference of it shares, to be placed with the reference's
/// own matrix.
void resolve_block_boundary(const GeometryStore& store, std::uint16_t block, double tolerance,
                            std::vector<InsertSeg>& out, std::vector<PlacedText>& texts);

} // namespace musacad::core
