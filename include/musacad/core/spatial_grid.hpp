// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "musacad/core/entity_handle.hpp"
#include "musacad/core/math/math.hpp"

namespace musacad::core {

/// Uniform-grid spatial index over entity AABBs. Geometry-side, single source of
/// proximity truth: it serves BOTH the OSNAP engine and ERASE cursor-pick.
/// Entities are bucketed into the cells their AABB overlaps; a query returns the
/// (deduplicated) handles whose buckets overlap the query AABB. The caller then
/// does exact geometric tests on the small candidate set.
///
/// Maintenance is O(cells covered) per insert/remove and is driven by the
/// GeometryEngine alongside the store/undo lifecycle. An entity that would cover more than
/// kMaxCells cells (a 40 m circle covers millions of 16-unit cells) is kept in a short list
/// of large entities instead, which every query checks by its box; and a query box with more
/// cells than the grid holds walks the cells that hold something instead of the box.
class SpatialGrid {
public:
    explicit SpatialGrid(double cell_size = 16.0);

    void insert(EntityHandle handle, Vec2 min, Vec2 max);
    void remove(EntityHandle handle);
    void clear();

    /// Appends candidate handles overlapping [min,max] to `out` (deduplicated).
    void query(Vec2 min, Vec2 max, std::vector<EntityHandle>& out) const;

    [[nodiscard]] std::size_t entity_count() const noexcept { return entity_cells_.size() + large_.size(); }
    /// The most cells one entity is filed under; a larger one goes on the list of large ones.
    static constexpr std::int64_t kMaxCells = 4096;
    [[nodiscard]] double cell_size() const noexcept { return cell_; }

private:
    struct CellKey {
        std::int64_t x;
        std::int64_t y;
        bool operator==(const CellKey&) const noexcept = default;
    };
    struct CellHash {
        std::size_t operator()(const CellKey& k) const noexcept {
            return std::hash<std::int64_t>{}(k.x) * 1099511628211ull ^
                   std::hash<std::int64_t>{}(k.y);
        }
    };
    struct HandleHash {
        std::size_t operator()(const EntityHandle& h) const noexcept {
            const std::uint64_t slot = (static_cast<std::uint64_t>(h.index) << 32) | h.generation;
            return std::hash<std::uint64_t>{}(slot) * 1099511628211ull ^ static_cast<std::size_t>(h.kind);
        }
    };
    struct CellRange {
        std::int64_t x0, y0, x1, y1;
    };

    [[nodiscard]] std::int64_t cell_index(double v) const noexcept;
    [[nodiscard]] CellRange range_of(Vec2 min, Vec2 max) const noexcept;

    double cell_;
    std::unordered_map<CellKey, std::vector<EntityHandle>, CellHash> cells_;
    std::unordered_map<EntityHandle, CellRange, HandleHash> entity_cells_;
    struct Box {
        Vec2 min;
        Vec2 max;
    };
    std::unordered_map<EntityHandle, Box, HandleHash> large_;
};

} // namespace musacad::core
