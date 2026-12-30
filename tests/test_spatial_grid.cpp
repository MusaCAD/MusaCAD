#include <algorithm>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/spatial_grid.hpp"

using namespace musacad::core;

namespace {
bool contains(const std::vector<EntityHandle>& v, EntityHandle h) {
    return std::find(v.begin(), v.end(), h) != v.end();
}
} // namespace

TEST_CASE("SpatialGrid: query returns overlapping entities only") {
    SpatialGrid grid(10.0);
    const EntityHandle a{0, 1, EntityKind::Line};
    const EntityHandle b{1, 1, EntityKind::Line};
    grid.insert(a, {0, 0}, {5, 5});
    grid.insert(b, {100, 100}, {105, 105});
    REQUIRE(grid.entity_count() == 2);

    std::vector<EntityHandle> out;
    grid.query({-1, -1}, {6, 6}, out);
    REQUIRE(contains(out, a));
    REQUIRE_FALSE(contains(out, b));

    out.clear();
    grid.query({99, 99}, {106, 106}, out);
    REQUIRE(contains(out, b));
    REQUIRE_FALSE(contains(out, a));
}

TEST_CASE("SpatialGrid: handles spanning many cells are deduplicated") {
    SpatialGrid grid(1.0);
    const EntityHandle big{7, 3, EntityKind::Polyline};
    grid.insert(big, {0, 0}, {10, 10}); // covers ~121 cells
    std::vector<EntityHandle> out;
    grid.query({0, 0}, {10, 10}, out);
    REQUIRE(std::count(out.begin(), out.end(), big) == 1);
}

TEST_CASE("SpatialGrid: remove takes the entity out of all its cells") {
    SpatialGrid grid(4.0);
    const EntityHandle a{2, 5, EntityKind::Circle};
    grid.insert(a, {0, 0}, {12, 12});
    grid.remove(a);
    REQUIRE(grid.entity_count() == 0);
    std::vector<EntityHandle> out;
    grid.query({0, 0}, {12, 12}, out);
    REQUIRE(out.empty());
}

TEST_CASE("SpatialGrid: reinsert after remove works (reused handle slot)") {
    SpatialGrid grid(10.0);
    const EntityHandle a{0, 1, EntityKind::Line};
    grid.insert(a, {0, 0}, {1, 1});
    grid.remove(a);
    const EntityHandle a2{0, 3, EntityKind::Line}; // same index, new generation
    grid.insert(a2, {0, 0}, {1, 1});
    std::vector<EntityHandle> out;
    grid.query({0, 0}, {1, 1}, out);
    REQUIRE(contains(out, a2));
    REQUIRE_FALSE(contains(out, a));
}

TEST_CASE("SpatialGrid: objects of different kinds in the same slot stay apart") {
    // Every kind has its own slots, so a circle and a block reference often share an index.
    SpatialGrid grid(10.0);
    std::vector<EntityHandle> all;
    for (std::uint32_t generation = 0; generation < 8; ++generation) {
        for (int kind = 0; kind <= static_cast<int>(EntityKind::MLine); ++kind) {
            all.push_back({0, generation, static_cast<EntityKind>(kind)});
        }
    }
    const auto low = [](std::size_t i) { return Vec2{static_cast<double>(i) * 100.0, 0.0}; };
    for (std::size_t i = 0; i < all.size(); ++i) {
        grid.insert(all[i], low(i), low(i) + Vec2{5, 5});
    }
    CHECK(grid.entity_count() == all.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        grid.remove(all[i]);
        std::vector<EntityHandle> out;
        grid.query(low(i), low(i) + Vec2{5, 5}, out);
        CHECK(out.empty());
    }
    CHECK(grid.entity_count() == 0);
}

TEST_CASE("SpatialGrid: a very large entity is kept by its box, found anywhere in it and removed") {
    // A circle of radius 20000 would cover millions of 16-unit cells.
    SpatialGrid grid(16.0);
    const EntityHandle big{0, 1, EntityKind::Circle};
    const EntityHandle small{1, 1, EntityKind::Line};
    grid.insert(big, {-20000, -20000}, {20000, 20000});
    grid.insert(small, {5, 5}, {6, 6});
    REQUIRE(grid.entity_count() == 2);

    std::vector<EntityHandle> out;
    grid.query({19990, -3}, {19995, 3}, out); // near its edge
    REQUIRE(contains(out, big));
    REQUIRE_FALSE(contains(out, small));
    out.clear();
    grid.query({4, 4}, {7, 7}, out); // inside it, beside a small one
    REQUIRE(contains(out, big));
    REQUIRE(contains(out, small));
    out.clear();
    grid.query({30000, 30000}, {30010, 30010}, out); // outside its box
    REQUIRE(out.empty());
    out.clear();
    grid.query({-1e7, -1e7}, {1e7, 1e7}, out); // a box far larger than the drawing
    REQUIRE(out.size() == 2);

    grid.remove(big);
    REQUIRE(grid.entity_count() == 1);
    out.clear();
    grid.query({4, 4}, {7, 7}, out);
    REQUIRE(out.size() == 1);
    REQUIRE(contains(out, small));
}

TEST_CASE("SpatialGrid: a query over a huge box finds what is in the grid") {
    SpatialGrid grid(1.0);
    for (std::uint32_t i = 0; i < 100; ++i) {
        const double x = static_cast<double>(i) * 1000.0;
        grid.insert(EntityHandle{i, 1, EntityKind::Line}, {x, 0}, {x + 1, 1});
    }
    std::vector<EntityHandle> out;
    grid.query({-1e9, -1e9}, {1e9, 1e9}, out);
    REQUIRE(out.size() == 100);
    out.clear();
    grid.query({-1, -1}, {50000.5, 2}, out);
    REQUIRE(out.size() == 51);
}
