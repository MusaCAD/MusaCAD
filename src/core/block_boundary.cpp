// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/block_boundary.hpp"

#include <algorithm>
#include <cmath>

#include "musacad/core/block_resolve.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/insert_clip.hpp"
#include "musacad/core/math/math.hpp"

namespace musacad::core {

namespace {

/// Outlines work in a square of the edges; a block with more has none (they are made once,
/// but the work grows with the square of the count).
constexpr std::size_t kMaxEdgesForOutlines = 3000;

std::uint64_t layer_states(const GeometryStore& store) {
    constexpr std::uint64_t kPrime = 1099511628211u;
    std::uint64_t h = std::uint64_t{1469598103934665603u} ^ static_cast<std::uint64_t>(store.attdisp());
    for (const Layer& l : store.layers()) {
        h = (h ^ static_cast<std::uint64_t>((l.on ? 1u : 0u) | (l.frozen ? 2u : 0u))) * kPrime;
    }
    return h;
}

/// The shape of what a resolve gave.
std::shared_ptr<BlockShape> shape_of(std::vector<InsertSeg>& segs, std::vector<PlacedText>& texts) {
    auto shape = std::make_shared<BlockShape>();
    shape->edges.reserve(segs.size());
    for (const InsertSeg& s : segs) {
        if (distance(s.a, s.b) > 1e-12) {
            shape->edges.push_back({s.a, s.b});
        }
    }
    for (const PlacedText& t : texts) {
        if (length(t.along) > 1e-12 && length(t.up) > 1e-12) {
            shape->boxes.push_back({t.origin, t.origin + t.along, t.origin + t.along + t.up, t.origin + t.up});
        }
    }
    if (shape->edges.size() <= kMaxEdgesForOutlines) {
        shape->outlines = hatch::outlines(shape->edges, 1e-6);
    }
    constexpr double kBig = 1e300;
    Vec2 lo{kBig, kBig};
    Vec2 hi{-kBig, -kBig};
    const auto grow = [&](Vec2 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    };
    for (const hatch::Segment& s : shape->edges) {
        grow(s.a);
        grow(s.b);
    }
    for (const std::vector<Vec2>& b : shape->boxes) {
        for (const Vec2& p : b) {
            grow(p);
        }
    }
    shape->lo = lo;
    shape->hi = hi;
    return shape;
}

PlacedBlockShape with_box(std::shared_ptr<const BlockShape> shape, const Mat3& m) {
    PlacedBlockShape out;
    if (shape == nullptr || shape->empty()) {
        return out;
    }
    constexpr double kBig = 1e300;
    Vec2 lo{kBig, kBig};
    Vec2 hi{-kBig, -kBig};
    for (const Vec2 c : {Vec2{shape->lo.x, shape->lo.y}, Vec2{shape->hi.x, shape->lo.y}, Vec2{shape->hi.x, shape->hi.y},
                         Vec2{shape->lo.x, shape->hi.y}}) {
        const Vec2 w = m.transform_point(c);
        lo = {std::min(lo.x, w.x), std::min(lo.y, w.y)};
        hi = {std::max(hi.x, w.x), std::max(hi.y, w.y)};
    }
    out.shape = std::move(shape);
    out.to_world = m;
    out.lo = lo;
    out.hi = hi;
    return out;
}

} // namespace

std::shared_ptr<const BlockShape> BlockBoundaryCache::shared(const GeometryStore& store, std::uint16_t block, int detail,
                                                                double tess_tolerance) {
    const std::uint32_t key = (static_cast<std::uint32_t>(block) << 8) | static_cast<std::uint32_t>(detail);
    if (const auto it = shapes_.find(key); it != shapes_.end()) {
        return it->second;
    }
    std::vector<InsertSeg> segs;
    std::vector<PlacedText> texts;
    resolve_block_boundary(store, block, tess_tolerance / static_cast<double>(1u << detail), segs, texts);
    std::shared_ptr<const BlockShape> shape = shape_of(segs, texts);
    shapes_.emplace(key, shape);
    return shape;
}

PlacedBlockShape BlockBoundaryCache::place(const GeometryStore& store, const InsertData& in, double tess_tolerance) {
    // Out of date when the block table or a layer's state is not as it was.
    const void* table = store.blocks().data();
    const std::uint64_t layers = layer_states(store);
    if (table != table_ || store.block_count() != blocks_ || store.blocks_serial() != serial_ || layers != layers_ || tess_tolerance != tolerance_) {
        tolerance_ = tess_tolerance;
        shapes_.clear();
        table_ = table;
        blocks_ = store.block_count();
        serial_ = store.blocks_serial();
        layers_ = layers;
    }
    const Layer* layer = store.layer(in.props.layer);
    if (store.block(in.block) == nullptr || (layer != nullptr && (!layer->on || layer->frozen)) || in.props.hidden()) {
        return {};
    }
    const std::shared_ptr<const InsertClip> clip = store.clip_of(in);
    const bool clipped = clip != nullptr && clip->on && clip->boundary.size() >= 3;
    const double scale = std::max(std::abs(in.scale_x), std::abs(in.scale_y));
    // Curves are cut finer for a block that is drawn larger.
    const int detail = std::clamp(static_cast<int>(std::ceil(std::log2(std::max(scale, 1.0)))), 0, 20);
    if (clipped || in.attr_len != 0) {
        // What a clip cuts, and an attribute's own value, belong to this reference.
        std::vector<InsertSeg> segs;
        std::vector<PlacedText> texts;
        resolve_insert_boundary(store, in, tess_tolerance / static_cast<double>(1u << detail), segs, texts);
        std::shared_ptr<const BlockShape> own = shape_of(segs, texts);
        return with_box(std::move(own), Mat3::identity());
    }
    return with_box(shared(store, in.block, detail, tess_tolerance), clip::placement(in.pos, in.scale_x, in.scale_y, in.rotation, {0.0, 0.0}));
}

} // namespace musacad::core
