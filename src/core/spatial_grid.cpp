// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/spatial_grid.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace musacad::core {

SpatialGrid::SpatialGrid(double cell_size) : cell_(cell_size > 0.0 ? cell_size : 16.0) {}

std::int64_t SpatialGrid::cell_index(double v) const noexcept {
    return static_cast<std::int64_t>(std::floor(v / cell_));
}

SpatialGrid::CellRange SpatialGrid::range_of(Vec2 min, Vec2 max) const noexcept {
    if (min.x > max.x) {
        std::swap(min.x, max.x);
    }
    if (min.y > max.y) {
        std::swap(min.y, max.y);
    }
    return {cell_index(min.x), cell_index(min.y), cell_index(max.x), cell_index(max.y)};
}

void SpatialGrid::insert(EntityHandle handle, Vec2 min, Vec2 max) {
    const CellRange r = range_of(min, max);
    // Counted in doubles: a range across the whole number line would overflow.
    const double cells = (static_cast<double>(r.x1) - static_cast<double>(r.x0) + 1.0) *
                         (static_cast<double>(r.y1) - static_cast<double>(r.y0) + 1.0);
    if (cells > static_cast<double>(kMaxCells)) {
        large_[handle] = Box{{std::min(min.x, max.x), std::min(min.y, max.y)},
                             {std::max(min.x, max.x), std::max(min.y, max.y)}};
        return;
    }
    for (std::int64_t cy = r.y0; cy <= r.y1; ++cy) {
        for (std::int64_t cx = r.x0; cx <= r.x1; ++cx) {
            cells_[CellKey{cx, cy}].push_back(handle);
        }
    }
    entity_cells_[handle] = r;
}

void SpatialGrid::remove(EntityHandle handle) {
    if (large_.erase(handle) != 0) {
        return;
    }
    const auto it = entity_cells_.find(handle);
    if (it == entity_cells_.end()) {
        return;
    }
    const CellRange r = it->second;
    for (std::int64_t cy = r.y0; cy <= r.y1; ++cy) {
        for (std::int64_t cx = r.x0; cx <= r.x1; ++cx) {
            const auto cit = cells_.find(CellKey{cx, cy});
            if (cit == cells_.end()) {
                continue;
            }
            auto& bucket = cit->second;
            std::erase(bucket, handle);
            if (bucket.empty()) {
                cells_.erase(cit);
            }
        }
    }
    entity_cells_.erase(it);
}

void SpatialGrid::clear() {
    cells_.clear();
    entity_cells_.clear();
    large_.clear();
}

void SpatialGrid::query(Vec2 min, Vec2 max, std::vector<EntityHandle>& out) const {
    const CellRange r = range_of(min, max);
    const std::size_t start = out.size();
    const double cells = (static_cast<double>(r.x1) - static_cast<double>(r.x0) + 1.0) *
                         (static_cast<double>(r.y1) - static_cast<double>(r.y0) + 1.0);
    if (cells > static_cast<double>(cells_.size())) {
        // A box larger than the drawing's filled cells: walk those cells instead.
        for (const auto& [key, bucket] : cells_) {
            if (key.x >= r.x0 && key.x <= r.x1 && key.y >= r.y0 && key.y <= r.y1) {
                out.insert(out.end(), bucket.begin(), bucket.end());
            }
        }
    } else {
        for (std::int64_t cy = r.y0; cy <= r.y1; ++cy) {
            for (std::int64_t cx = r.x0; cx <= r.x1; ++cx) {
                const auto it = cells_.find(CellKey{cx, cy});
                if (it == cells_.end()) {
                    continue;
                }
                out.insert(out.end(), it->second.begin(), it->second.end());
            }
        }
    }
    const double lo_x = std::min(min.x, max.x);
    const double hi_x = std::max(min.x, max.x);
    const double lo_y = std::min(min.y, max.y);
    const double hi_y = std::max(min.y, max.y);
    for (const auto& [handle, box] : large_) {
        if (box.max.x >= lo_x && box.min.x <= hi_x && box.max.y >= lo_y && box.min.y <= hi_y) {
            out.push_back(handle);
        }
    }
    // Deduplicate handles that spanned multiple queried cells.
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(start), out.end(),
              [](EntityHandle a, EntityHandle b) {
                  return std::tie(a.index, a.generation, a.kind) < std::tie(b.index, b.generation, b.kind);
              });
    out.erase(std::unique(out.begin() + static_cast<std::ptrdiff_t>(start), out.end()), out.end());
}

} // namespace musacad::core
