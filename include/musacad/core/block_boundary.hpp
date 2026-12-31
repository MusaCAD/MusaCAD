// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "musacad/core/entity_handle.hpp"
#include "musacad/core/hatch.hpp"
#include "musacad/core/math/mat3.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/math/vec2.hpp"

namespace musacad::core {

class GeometryStore;
struct InsertData;

/// What HATCH and BOUNDARY see of a block reference: the edges of its objects (nested
/// references included), the outline of each closed shape they make, and the box of each text.
struct BlockShape {
    std::vector<hatch::Segment> edges;
    std::vector<std::vector<Vec2>> outlines; ///< one for each separate closed shape of `edges`
    std::vector<std::vector<Vec2>> boxes;    ///< a text or attribute value, four corners
    Vec2 lo{};
    Vec2 hi{};
    [[nodiscard]] bool empty() const noexcept { return edges.empty() && boxes.empty(); }
};

/// A reference's shape and where it is: `shape` is in the block's own frame (base point at
/// the origin) and `to_world` takes it to the drawing, or it is the reference's own already
/// in the drawing (a clipped one, or one with attribute values of its own) and `to_world` is
/// the identity.
struct PlacedBlockShape {
    std::shared_ptr<const BlockShape> shape;
    Mat3 to_world = Mat3::identity();
    Vec2 lo{}; ///< the box round it, in the drawing
    Vec2 hi{};
    [[nodiscard]] Vec2 world(Vec2 p) const { return to_world.transform_point(p); }
};

/// The shapes of block definitions, kept so that a drawing with thousands of references to
/// a few blocks works each block out once. It follows the block table and the layers' states.
class BlockBoundaryCache {
public:
    /// Where reference `in` puts its block's boundary shape; empty when it has none (a
    /// block with nothing to bound, a missing definition). Arcs and circles are cut into chords
    /// at most `tess_tolerance` from the curve (finer for a block drawn larger).
    [[nodiscard]] PlacedBlockShape place(const GeometryStore& store, const InsertData& in,
                                         double tess_tolerance = kDefaultTessTolerance);

private:
    std::shared_ptr<const BlockShape> shared(const GeometryStore& store, std::uint16_t block, int detail, double tess_tolerance);
    double tolerance_ = 0.0; ///< the chord tolerance the entries below were cut with
    const void* table_ = nullptr; ///< what the entries below were made from
    std::size_t blocks_ = 0;
    std::uint64_t serial_ = 0;
    std::uint64_t layers_ = 0;
    std::map<std::uint32_t, std::shared_ptr<const BlockShape>> shapes_;
};

} // namespace musacad::core
