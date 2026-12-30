#include <array>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/scene_snapshot.hpp"

using namespace musacad::core;

// Constraint A (core level): the snapshot reflects only LIVE geometry. The
// polyline/spline vertex pools are append-only, so this proves that deleting
// entities returns the snapshot's primitive count to baseline rather than the
// high-water mark -- no dead-pool residue is ever uploaded.
TEST_CASE("Snapshot reflects only live geometry; deletions return to baseline") {
    GeometryStore store;
    NativeKernel2D kernel;
    RenderSnapshot snap;

    build_render_snapshot(store, kernel, snap);
    REQUIRE(snap.points.empty());
    REQUIRE(snap.line_vertices.empty());

    // One persistent line as the baseline.
    store.add_line({0.0, 0.0}, {1.0, 0.0});
    build_render_snapshot(store, kernel, snap);
    const std::size_t baseline_verts = snap.line_vertices.size();
    REQUIRE(baseline_verts == 2);

    // Add many open polylines (each pushes vertices into the append-only pool).
    const std::array<Vec2, 5> verts{{{0, 0}, {1, 1}, {2, 0}, {3, 1}, {4, 0}}};
    std::vector<EntityHandle> handles;
    for (int i = 0; i < 1000; ++i) {
        handles.push_back(store.add_polyline(verts, false));
    }
    build_render_snapshot(store, kernel, snap);
    const std::size_t loaded_verts = snap.line_vertices.size();
    // 5 vertices -> 4 segments -> 8 line endpoints per polyline.
    REQUIRE(loaded_verts == baseline_verts + 1000 * 8);

    // Delete every polyline. The pool keeps their vertices, but the snapshot
    // must not.
    for (const EntityHandle h : handles) {
        REQUIRE(store.remove(h));
    }
    build_render_snapshot(store, kernel, snap);
    REQUIRE(snap.line_vertices.size() == baseline_verts); // back to baseline, not high-water
}

TEST_CASE("Snapshot points track live point entities") {
    GeometryStore store;
    NativeKernel2D kernel;
    RenderSnapshot snap;

    const EntityHandle a = store.add_point({1.0, 2.0});
    store.add_point({3.0, 4.0});
    build_render_snapshot(store, kernel, snap);
    REQUIRE(snap.points.size() == 2);

    REQUIRE(store.remove(a));
    build_render_snapshot(store, kernel, snap);
    REQUIRE(snap.points.size() == 1);
    REQUIRE(snap.points[0] == Vec2{3.0, 4.0});
}

TEST_CASE("A text mask counts in the extents (#263)") {
    GeometryStore store;
    NativeKernel2D kernel;
    RenderSnapshot snap;
    store.add_line({0, 0}, {10, 0});
    store.add_hatch({{{-5, -5}, {20, -5}, {20, 5}, {-5, 5}}}, "WIPEOUT", 1.0, 0.0, {});
    store.set_wipeout_frames(false);
    build_render_snapshot(store, kernel, snap);
    REQUIRE(snap.has_bounds);
    CHECK(snap.bounds_min.x == -5.0);
    CHECK(snap.bounds_max.x == 20.0);
    CHECK(snap.bounds_max.y == 5.0);
}

TEST_CASE("A plot of the extents leaves room for the line on the edge (#263)") {
    Vec2 lo{0, 0};
    Vec2 hi{100, 50};
    add_extents_room(lo, hi);
    CHECK(lo.x < 0.0);
    CHECK(lo.y < 0.0);
    CHECK(hi.x > 100.0);
    CHECK(hi.y > 50.0);
}

TEST_CASE("A construction line is cut at the box, a ray only from its base (#221)") {
    Vec2 a;
    Vec2 b;
    ConstructionLineView x;
    x.base = {5, 5};
    x.dir = {1, 0};
    REQUIRE(clip_construction_line(x, {0, 0}, {10, 10}, a, b));
    CHECK(a.x == 0.0);
    CHECK(b.x == 10.0);
    CHECK(a.y == 5.0);
    x.ray = true;
    REQUIRE(clip_construction_line(x, {0, 0}, {10, 10}, a, b));
    CHECK(a.x == 5.0);
    CHECK(b.x == 10.0);
    x.dir = {-1, 0}; // a ray that points away from the box edge it started beside
    x.base = {12, 5};
    CHECK_FALSE(clip_construction_line(x, {20, 0}, {30, 10}, a, b));
    x.ray = false;
    x.base = {5, 50}; // a line that misses the box altogether
    CHECK_FALSE(clip_construction_line(x, {0, 0}, {10, 10}, a, b));
}

TEST_CASE("FILLMODE 0 shows a SOLID's outline and hides a hatch (#248)") {
    GeometryStore store;
    NativeKernel2D kernel;
    RenderSnapshot snap;
    store.add_hatch({{{0, 0}, {10, 0}, {0, 10}, {10, 10}}}, "SOLID", 1.0, 0.0, {});
    store.set_fillmode(false);
    build_render_snapshot(store, kernel, snap);
    CHECK(snap.fill_vertices.empty());
    CHECK(snap.line_vertices.size() == 8); // its four edges

    GeometryStore big;
    big.add_hatch({{{0, 0}, {10, 0}, {10, 10}, {5, 15}, {0, 10}}}, "SOLID", 1.0, 0.0, {});
    big.set_fillmode(false);
    build_render_snapshot(big, kernel, snap);
    CHECK(snap.line_vertices.empty());
}

TEST_CASE("The snapshot's plot leaves out image frames shown on screen only (#249)") {
    GeometryStore store;
    store.set_image_frame(2);
    CHECK(has_unplotted(store));
    hide_unplotted(store);
    CHECK(store.image_frame() == 0);
    GeometryStore plain;
    CHECK_FALSE(has_unplotted(plain));
}
