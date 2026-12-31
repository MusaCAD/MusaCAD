// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/hatch.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

namespace musacad::core::hatch {

namespace {

constexpr double kTwoPi = 6.283185307179586;

// Signed polygon area (CCW positive). Used to pick the smallest enclosing loop.
double signed_area(const std::vector<Vec2>& poly) {
    double a = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 p = poly[i];
        const Vec2 q = poly[(i + 1) % n];
        a += p.x * q.y - q.x * p.y;
    }
    return 0.5 * a;
}

// A planar graph of boundary segments: nodes (snapped endpoints) + undirected edges.
struct Graph {
    std::vector<Vec2> pos;
    std::vector<std::vector<std::size_t>> adj; // neighbour node ids per node
};

Graph build_graph(const std::vector<Segment>& segs, double tol) {
    Graph g;
    const double inv = 1.0 / (tol > 0.0 ? tol : 1e-9);
    std::map<std::pair<std::int64_t, std::int64_t>, std::size_t> nodes;
    const auto node = [&](Vec2 p) -> std::size_t {
        const std::pair<std::int64_t, std::int64_t> key{
            static_cast<std::int64_t>(std::llround(p.x * inv)),
            static_cast<std::int64_t>(std::llround(p.y * inv))};
        auto it = nodes.find(key);
        if (it != nodes.end()) {
            return it->second;
        }
        const std::size_t id = g.pos.size();
        nodes.emplace(key, id);
        g.pos.push_back(p);
        g.adj.emplace_back();
        return id;
    };
    const auto connect = [&](std::size_t u, std::size_t v) {
        if (u == v) {
            return;
        }
        if (std::find(g.adj[u].begin(), g.adj[u].end(), v) == g.adj[u].end()) {
            g.adj[u].push_back(v);
        }
        if (std::find(g.adj[v].begin(), g.adj[v].end(), u) == g.adj[v].end()) {
            g.adj[v].push_back(u);
        }
    };
    for (const Segment& s : segs) {
        connect(node(s.a), node(s.b));
    }
    return g;
}

// Walk a face boundary from the directed edge (from -> to). At each node, take the next edge
// turning as far clockwise (sign +1) or counter-clockwise (sign -1) as possible from the
// reverse-incoming direction. Returns the loop polygon, or empty on a dead end / no closure.
std::vector<Vec2> walk_face(const Graph& g, std::size_t start_from, std::size_t start_to,
                            double sign) {
    std::vector<Vec2> loop;
    std::size_t from = start_from;
    std::size_t to = start_to;
    const std::size_t cap = g.pos.size() * 4 + 16;
    loop.push_back(g.pos[to]);
    for (std::size_t step = 0; step < cap; ++step) {
        const Vec2 pt = g.pos[to];
        const double rev = std::atan2(g.pos[from].y - pt.y, g.pos[from].x - pt.x);
        std::size_t best = 0;
        bool have = false;
        double best_key = 1e300;
        for (const std::size_t w : g.adj[to]) {
            if (w == from && g.adj[to].size() > 1) {
                continue; // don't immediately backtrack unless it's a dead end
            }
            const double ang = std::atan2(g.pos[w].y - pt.y, g.pos[w].x - pt.x);
            double d = sign * (rev - ang);
            while (d <= 1e-9) {
                d += kTwoPi;
            }
            while (d > kTwoPi) {
                d -= kTwoPi;
            }
            if (d < best_key) {
                best_key = d;
                best = w;
                have = true;
            }
        }
        if (!have) {
            return {}; // dead end -> open boundary
        }
        from = to;
        to = best;
        if (from == start_from && to == start_to) {
            return loop; // returned to the starting directed edge -> closed
        }
        loop.push_back(g.pos[to]);
    }
    return {}; // failed to close within the step cap
}

// Parametric intersection of two segments' infinite lines. Sets t (along a->b) and u
// (along c->d); returns false when the lines are parallel/collinear.
bool intersect_params(Vec2 a, Vec2 b, Vec2 c, Vec2 d, double& t, double& u) {
    const Vec2 r{b.x - a.x, b.y - a.y};
    const Vec2 s{d.x - c.x, d.y - c.y};
    const double denom = r.x * s.y - r.y * s.x;
    if (std::abs(denom) < 1e-12) {
        return false;
    }
    const Vec2 ac{c.x - a.x, c.y - a.y};
    t = (ac.x * s.y - ac.y * s.x) / denom;
    u = (ac.x * r.y - ac.y * r.x) / denom;
    return true;
}

// Parameter of point p projected onto the line a->b; returns true only when p actually
// lies on that line within `tol` (used to split collinear overlaps at shared endpoints).
bool project_param(Vec2 a, Vec2 b, Vec2 p, double tol, double& t) {
    const Vec2 r{b.x - a.x, b.y - a.y};
    const double l2 = r.x * r.x + r.y * r.y;
    if (l2 < 1e-18) {
        return false;
    }
    t = ((p.x - a.x) * r.x + (p.y - a.y) * r.y) / l2;
    const Vec2 proj{a.x + r.x * t, a.y + r.y * t};
    return std::hypot(p.x - proj.x, p.y - proj.y) <= tol;
}

// Split every segment at all points where another segment crosses it or touches its
// interior (a T-junction). Without this, a partitioning chord whose endpoints land in the
// middle of an enclosing edge stays a DANGLING edge -- its endpoints are degree-1 nodes
// not wired into that edge -- so walk_face() can only trace the whole enclosing loop and a
// pick in one partition fills the entire region. Splitting turns the input into a true
// planar arrangement: every crossing becomes a shared node, so the smaller sub-region is
// traceable. A grid of cells finds the segments that are near each other, so the work grows
// with the segments and the places they meet, not with the square of their count.
std::vector<Segment> split_at_intersections(const std::vector<Segment>& segs, double tol) {
    const std::size_t n = segs.size();
    std::vector<std::vector<double>> cut(n); // split parameters per segment (0 and 1 seeded)
    std::vector<double> len(n);
    for (std::size_t i = 0; i < n; ++i) {
        cut[i].push_back(0.0);
        cut[i].push_back(1.0);
        len[i] = std::hypot(segs[i].b.x - segs[i].a.x, segs[i].b.y - segs[i].a.y);
    }
    // Two segments can only cut each other when their boxes, grown by the slack, overlap; a
    // grid of cells finds those pairs, so a dense boundary costs about what it holds.
    const double reach = 2.0 * tol;
    std::vector<double> lox(n);
    std::vector<double> loy(n);
    std::vector<double> hix(n);
    std::vector<double> hiy(n);
    // Cells in levels: a segment is put in the level whose cells are at least as large as it,
    // so it is in at most four cells there, however much the sizes of the segments differ.
    constexpr int kLevels = 64;
    const double base = 8.0 * reach;
    const auto cell_of = [](double v, double cell) {
        return static_cast<std::int64_t>(std::floor(std::clamp(v / cell, -1e15, 1e15)));
    };
    const auto key_of = [](std::int64_t cx, std::int64_t cy) {
        return static_cast<std::uint64_t>(cx) * 0x9E3779B97F4A7C15ull ^ (static_cast<std::uint64_t>(cy) * 0xC2B2AE3D27D4EB4Full);
    };
    std::vector<int> level(n, -1);
    std::vector<std::unordered_map<std::uint64_t, std::vector<std::uint32_t>>> cells(kLevels);
    std::vector<bool> used_level(kLevels, false);
    for (std::size_t i = 0; i < n; ++i) {
        lox[i] = std::min(segs[i].a.x, segs[i].b.x) - reach;
        loy[i] = std::min(segs[i].a.y, segs[i].b.y) - reach;
        hix[i] = std::max(segs[i].a.x, segs[i].b.x) + reach;
        hiy[i] = std::max(segs[i].a.y, segs[i].b.y) + reach;
        if (len[i] < tol) {
            continue;
        }
        const double size = std::max(hix[i] - lox[i], hiy[i] - loy[i]);
        const int lv = size <= base ? 0 : std::min(kLevels - 1, static_cast<int>(std::ceil(std::log2(size / base))));
        level[i] = lv;
        used_level[static_cast<std::size_t>(lv)] = true;
        const double cell = std::ldexp(base, lv);
        for (std::int64_t cx = cell_of(lox[i], cell); cx <= cell_of(hix[i], cell); ++cx) {
            for (std::int64_t cy = cell_of(loy[i], cell); cy <= cell_of(hiy[i], cell); ++cy) {
                cells[static_cast<std::size_t>(lv)][key_of(cx, cy)].push_back(static_cast<std::uint32_t>(i));
            }
        }
    }
    const auto pair = [&](std::size_t i, std::size_t j) {
        // Boxes apart: nothing to cut.
        if (hix[i] < lox[j] || hix[j] < lox[i] || hiy[i] < loy[j] || hiy[j] < loy[i]) {
            return;
        }
        double t = 0.0;
        double u = 0.0;
        if (intersect_params(segs[i].a, segs[i].b, segs[j].a, segs[j].b, t, u)) {
            // Admit the crossing / T-junction when it lands on BOTH segments, with a
            // tol-sized slack near the ends so a chord that just touches an edge counts.
            const double pi = tol / len[i];
            const double pj = tol / len[j];
            if (t > -pi && t < 1.0 + pi && u > -pj && u < 1.0 + pj) {
                cut[i].push_back(std::clamp(t, 0.0, 1.0));
                cut[j].push_back(std::clamp(u, 0.0, 1.0));
            }
        } else {
            // Parallel: split collinear overlaps at each other's interior endpoints.
            if (project_param(segs[i].a, segs[i].b, segs[j].a, tol, t) && t > 0.0 && t < 1.0) {
                cut[i].push_back(t);
            }
            if (project_param(segs[i].a, segs[i].b, segs[j].b, tol, t) && t > 0.0 && t < 1.0) {
                cut[i].push_back(t);
            }
            if (project_param(segs[j].a, segs[j].b, segs[i].a, tol, t) && t > 0.0 && t < 1.0) {
                cut[j].push_back(t);
            }
            if (project_param(segs[j].a, segs[j].b, segs[i].b, tol, t) && t > 0.0 && t < 1.0) {
                cut[j].push_back(t);
            }
        }
    };
    std::vector<std::size_t> stamp(n, static_cast<std::size_t>(-1)); // the segment last paired with, to not repeat
    for (std::size_t i = 0; i < n; ++i) {
        if (level[i] < 0) {
            continue;
        }
        // Every pair is met once: from its smaller segment, looking in the cells of the larger
        // one's level (at the same level, from the earlier one).
        for (int lv = level[i]; lv < kLevels; ++lv) {
            if (!used_level[static_cast<std::size_t>(lv)]) {
                continue;
            }
            const double cell = std::ldexp(base, lv);
            for (std::int64_t cx = cell_of(lox[i], cell); cx <= cell_of(hix[i], cell); ++cx) {
                for (std::int64_t cy = cell_of(loy[i], cell); cy <= cell_of(hiy[i], cell); ++cy) {
                    const auto it = cells[static_cast<std::size_t>(lv)].find(key_of(cx, cy));
                    if (it == cells[static_cast<std::size_t>(lv)].end()) {
                        continue;
                    }
                    for (const std::uint32_t j : it->second) {
                        if (j == i || (lv == level[i] && j < i) || stamp[j] == i) {
                            continue;
                        }
                        stamp[j] = i;
                        pair(i, j);
                    }
                }
            }
        }
    }
    std::vector<Segment> out;
    out.reserve(segs.size());
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = segs[i].a;
        const Vec2 b = segs[i].b;
        if (len[i] < tol) {
            out.push_back(segs[i]);
            continue;
        }
        std::sort(cut[i].begin(), cut[i].end());
        std::vector<double> keep; // dedup split points within tol along the segment
        for (const double t : cut[i]) {
            if (keep.empty() || (t - keep.back()) * len[i] > tol) {
                keep.push_back(t);
            }
        }
        if (keep.size() < 2) {
            out.push_back(segs[i]);
            continue;
        }
        for (std::size_t k = 0; k + 1 < keep.size(); ++k) {
            out.push_back({{a.x + (b.x - a.x) * keep[k], a.y + (b.y - a.y) * keep[k]},
                           {a.x + (b.x - a.x) * keep[k + 1], a.y + (b.y - a.y) * keep[k + 1]}});
        }
    }
    return out;
}

} // namespace

void triangulate_filled(const std::vector<std::vector<Vec2>>& loops, std::vector<Vec2>& out) {
    // Distinct vertex y-values define horizontal slabs. Within a slab (between consecutive
    // distinct y's) no edge has an interior vertex, so every crossing edge spans the whole
    // slab and the cross-section is a set of trapezoids -- exact, no stepping.
    std::vector<double> ys;
    for (const std::vector<Vec2>& loop : loops) {
        for (const Vec2& p : loop) {
            ys.push_back(p.y);
        }
    }
    if (ys.size() < 3) {
        return;
    }
    // A loop that crosses itself (a SOLID's bow tie) has edges that cross inside a slab, so the
    // height of each crossing is a slab edge too. Only small shapes are checked: the check is
    // every edge against every other.
    if (ys.size() <= 256) {
        std::vector<std::pair<Vec2, Vec2>> edges;
        for (const std::vector<Vec2>& loop : loops) {
            for (std::size_t k = 0; k < loop.size(); ++k) {
                edges.emplace_back(loop[k], loop[(k + 1) % loop.size()]);
            }
        }
        for (std::size_t i = 0; i < edges.size(); ++i) {
            for (std::size_t j = i + 1; j < edges.size(); ++j) {
                const Vec2 d1 = edges[i].second - edges[i].first;
                const Vec2 d2 = edges[j].second - edges[j].first;
                const double den = d1.x * d2.y - d1.y * d2.x;
                if (std::abs(den) < 1e-12) {
                    continue;
                }
                const Vec2 w = edges[j].first - edges[i].first;
                const double t = (w.x * d2.y - w.y * d2.x) / den;
                const double u = (w.x * d1.y - w.y * d1.x) / den;
                if (t > 1e-9 && t < 1.0 - 1e-9 && u > 1e-9 && u < 1.0 - 1e-9) {
                    ys.push_back(edges[i].first.y + t * d1.y);
                }
            }
        }
    }
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end(),
                         [](double a, double b) { return std::abs(a - b) < 1e-9; }),
             ys.end());

    struct Cross {
        double xb; // x where the edge meets the slab bottom
        double xt; // x where the edge meets the slab top
        double xm; // x at the slab mid-y (for left-to-right ordering / parity)
    };
    std::vector<Cross> cs;
    for (std::size_t s = 0; s + 1 < ys.size(); ++s) {
        const double yb = ys[s];
        const double yt = ys[s + 1];
        if (yt - yb < 1e-12) {
            continue;
        }
        const double ym = 0.5 * (yb + yt);
        cs.clear();
        for (const std::vector<Vec2>& loop : loops) {
            const std::size_t m = loop.size();
            for (std::size_t k = 0; k < m; ++k) {
                const Vec2 a = loop[k];
                const Vec2 b = loop[(k + 1) % m];
                // Half-open: counts an edge once even when it shares a vertex y.
                if ((a.y <= ym) != (b.y <= ym)) {
                    const double inv = 1.0 / (b.y - a.y);
                    cs.push_back({a.x + (yb - a.y) * inv * (b.x - a.x),
                                  a.x + (yt - a.y) * inv * (b.x - a.x),
                                  a.x + (ym - a.y) * inv * (b.x - a.x)});
                }
            }
        }
        std::sort(cs.begin(), cs.end(), [](const Cross& l, const Cross& r) { return l.xm < r.xm; });
        for (std::size_t k = 0; k + 1 < cs.size(); k += 2) {
            const Cross& l = cs[k];
            const Cross& r = cs[k + 1];
            if (r.xm - l.xm < 1e-12) {
                continue;
            }
            // Trapezoid (l.xb,yb)-(r.xb,yb)-(r.xt,yt)-(l.xt,yt) as two triangles.
            out.push_back({l.xb, yb});
            out.push_back({r.xb, yb});
            out.push_back({r.xt, yt});
            out.push_back({l.xb, yb});
            out.push_back({r.xt, yt});
            out.push_back({l.xt, yt});
        }
    }
}

bool point_in_loops(const std::vector<std::vector<Vec2>>& loops, Vec2 p) {
    bool inside = false;
    for (const std::vector<Vec2>& loop : loops) {
        const std::size_t m = loop.size();
        for (std::size_t k = 0; k < m; ++k) {
            const Vec2 a = loop[k];
            const Vec2 b = loop[(k + 1) % m];
            if ((a.y <= p.y) != (b.y <= p.y)) {
                const double x = a.x + (p.y - a.y) / (b.y - a.y) * (b.x - a.x);
                if (x > p.x) {
                    inside = !inside;
                }
            }
        }
    }
    return inside;
}

namespace {

/// Which connected piece of the arrangement each node is in.
std::vector<std::size_t> pieces_of(const Graph& g, std::size_t& count) {
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::vector<std::size_t> piece(g.pos.size(), kNone);
    count = 0;
    std::vector<std::size_t> stack;
    for (std::size_t s = 0; s < g.pos.size(); ++s) {
        if (piece[s] != kNone) {
            continue;
        }
        piece[s] = count;
        stack.push_back(s);
        while (!stack.empty()) {
            const std::size_t u = stack.back();
            stack.pop_back();
            for (const std::size_t v : g.adj[u]) {
                if (piece[v] == kNone) {
                    piece[v] = count;
                    stack.push_back(v);
                }
            }
        }
        ++count;
    }
    return piece;
}

/// The smallest loop round `p`, and the piece it is of. Ray-cast +X from p: the nearest edge
/// to the right is on the boundary of the enclosing face -- unless it is an island's, or an
/// open piece's, which are walked past (that piece cannot enclose p) and the cast goes on.
std::optional<std::vector<Vec2>> face_round(const Graph& g, const std::vector<std::size_t>& piece,
                                            std::size_t piece_count, Vec2 p, std::size_t& outer_piece) {
    std::vector<bool> passed(piece_count, false);
    for (std::size_t round = 0; round < piece_count; ++round) {
        std::size_t hit_u = 0;
        std::size_t hit_v = 0;
        bool hit = false;
        double best_x = 1e300;
        for (std::size_t u = 0; u < g.pos.size(); ++u) {
            if (passed[piece[u]]) {
                continue;
            }
            for (const std::size_t v : g.adj[u]) {
                if (v <= u) {
                    continue; // each undirected edge once
                }
                const Vec2 a = g.pos[u];
                const Vec2 b = g.pos[v];
                if ((a.y <= p.y) != (b.y <= p.y)) {
                    const double x = a.x + (p.y - a.y) / (b.y - a.y) * (b.x - a.x);
                    if (x > p.x && x < best_x) {
                        best_x = x;
                        hit_u = u;
                        hit_v = v;
                        hit = true;
                    }
                }
            }
        }
        if (!hit) {
            return std::nullopt; // p is not enclosed by any edge to its right
        }
        // Trace from both orientations of the hit edge and both turn senses; keep the smallest
        // closed loop that actually contains p (robust against handedness).
        std::optional<std::vector<Vec2>> best;
        double best_area = 1e300;
        const std::size_t starts[2][2] = {{hit_u, hit_v}, {hit_v, hit_u}};
        for (const auto& st : starts) {
            for (const double sign : {1.0, -1.0}) {
                std::vector<Vec2> loop = walk_face(g, st[0], st[1], sign);
                if (loop.size() < 3 || !point_in_loops({loop}, p)) {
                    continue;
                }
                const double area = std::abs(signed_area(loop));
                if (area > 1e-9 && area < best_area) {
                    best_area = area;
                    best = std::move(loop);
                }
            }
        }
        if (best) {
            outer_piece = piece[hit_u];
            return best;
        }
        passed[piece[hit_u]] = true;
    }
    return std::nullopt;
}

/// The outline of one piece of the arrangement as seen from outside: walked from its
/// leftmost node, starting towards the west, so it is the face the piece does not enclose.
/// Empty when the piece has no area (a line, a tree of lines).
std::vector<Vec2> outline_of(const Graph& g, const std::vector<std::size_t>& piece, std::size_t which) {
    std::size_t u = g.pos.size();
    for (std::size_t i = 0; i < g.pos.size(); ++i) {
        if (piece[i] == which && !g.adj[i].empty() &&
            (u == g.pos.size() || g.pos[i].x < g.pos[u].x ||
             (g.pos[i].x == g.pos[u].x && g.pos[i].y < g.pos[u].y))) {
            u = i;
        }
    }
    if (u == g.pos.size()) {
        return {};
    }
    std::size_t first = g.pos.size();
    double best_key = 1e300;
    for (const std::size_t w : g.adj[u]) {
        const double ang = std::atan2(g.pos[w].y - g.pos[u].y, g.pos[w].x - g.pos[u].x);
        double d = kPi - ang;
        while (d <= 1e-9) {
            d += kTwoPi;
        }
        if (d < best_key) {
            best_key = d;
            first = w;
        }
    }
    if (first == g.pos.size()) {
        return {};
    }
    std::vector<Vec2> loop = walk_face(g, u, first, 1.0);
    if (loop.size() < 3 || std::abs(signed_area(loop)) <= 1e-9) {
        return {};
    }
    return loop;
}

} // namespace

std::optional<std::vector<Vec2>> trace_boundary(const std::vector<Segment>& segs, Vec2 p,
                                                double tol) {
    // Build a planar arrangement first: split every segment at crossings/T-junctions so a
    // partitioning chord wires into the edges it touches (else it dangles and the whole
    // enclosing loop is traced -- the "fills the total polyline" bug).
    const std::vector<Segment> refined = split_at_intersections(segs, tol);
    const Graph g = build_graph(refined, tol);
    if (g.pos.size() < 3) {
        return std::nullopt;
    }
    std::size_t count = 0;
    const std::vector<std::size_t> piece = pieces_of(g, count);
    std::size_t outer_piece = 0;
    return face_round(g, piece, count, p, outer_piece);
}

std::optional<Area> trace_area(const std::vector<Segment>& segs, Vec2 p, double tol) {
    const std::vector<Segment> refined = split_at_intersections(segs, tol);
    const Graph g = build_graph(refined, tol);
    if (g.pos.size() < 3) {
        return std::nullopt;
    }
    std::size_t count = 0;
    const std::vector<std::size_t> piece = pieces_of(g, count);
    std::size_t outer_piece = 0;
    std::optional<std::vector<Vec2>> outer = face_round(g, piece, count, p, outer_piece);
    if (!outer) {
        return std::nullopt;
    }
    Area area;
    // The other pieces that close a shape inside the outline are islands.
    for (std::size_t which = 0; which < count; ++which) {
        if (which == outer_piece) {
            continue;
        }
        std::vector<Vec2> loop = outline_of(g, piece, which);
        if (loop.empty() || point_in_loops({loop}, p) || !point_in_loops({*outer}, loop.front())) {
            continue;
        }
        area.islands.push_back(std::move(loop));
    }
    area.outer = std::move(*outer);
    return area;
}

std::vector<std::vector<Vec2>> outlines(const std::vector<Segment>& segs, double tol) {
    const std::vector<Segment> refined = split_at_intersections(segs, tol);
    const Graph g = build_graph(refined, tol);
    std::size_t count = 0;
    const std::vector<std::size_t> piece = pieces_of(g, count);
    std::vector<std::vector<Vec2>> out;
    for (std::size_t which = 0; which < count; ++which) {
        std::vector<Vec2> loop = outline_of(g, piece, which);
        if (!loop.empty()) {
            out.push_back(std::move(loop));
        }
    }
    return out;
}

namespace {
struct GradientName {
    GradientShape shape;
    std::string_view pattern;
    std::string_view dxf;
};
constexpr GradientName kGradientNames[] = {
    {GradientShape::Linear, "GR_LINEAR", "LINEAR"},
    {GradientShape::Cylinder, "GR_CYLIN", "CYLINDER"},
    {GradientShape::InvCylinder, "GR_INVCYL", "INVCYLINDER"},
    {GradientShape::Spherical, "GR_SPHER", "SPHERICAL"},
    {GradientShape::InvSpherical, "GR_INVSPH", "INVSPHERICAL"},
    {GradientShape::Hemispherical, "GR_HEMISP", "HEMISPHERICAL"},
    {GradientShape::InvHemispherical, "GR_INVHEM", "INVHEMISPHERICAL"},
    {GradientShape::Curved, "GR_CURVED", "CURVED"},
    {GradientShape::InvCurved, "GR_INVCUR", "INVCURVED"},
};
bool same_upper(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}
} // namespace

std::optional<GradientShape> gradient_shape(std::string_view pattern) noexcept {
    if (same_upper(pattern, "GRADIENT")) {
        return GradientShape::Linear;
    }
    for (const GradientName& g : kGradientNames) {
        if (same_upper(pattern, g.pattern)) {
            return g.shape;
        }
    }
    return std::nullopt;
}

std::string_view gradient_pattern_name(GradientShape s) noexcept {
    for (const GradientName& g : kGradientNames) {
        if (g.shape == s) {
            return g.pattern;
        }
    }
    return "GR_LINEAR";
}

std::string_view gradient_dxf_name(GradientShape s) noexcept {
    for (const GradientName& g : kGradientNames) {
        if (g.shape == s) {
            return g.dxf;
        }
    }
    return "LINEAR";
}

GradientShape gradient_from_dxf(std::string_view name) noexcept {
    for (const GradientName& g : kGradientNames) {
        if (same_upper(name, g.dxf)) {
            return g.shape;
        }
    }
    return GradientShape::Linear;
}

double gradient_value(GradientShape s, double u, double v) noexcept {
    const double sphere = std::min(1.0, std::hypot(u - 0.5, v - 0.5) / std::sqrt(0.5));
    const double hemisphere = std::min(1.0, std::hypot(u - 0.5, v) / std::sqrt(1.25));
    switch (s) {
    case GradientShape::Linear:
        return u;
    case GradientShape::Cylinder:
        return 1.0 - std::abs(2.0 * u - 1.0);
    case GradientShape::InvCylinder:
        return std::abs(2.0 * u - 1.0);
    case GradientShape::Spherical:
        return 1.0 - sphere;
    case GradientShape::InvSpherical:
        return sphere;
    case GradientShape::Hemispherical:
        return 1.0 - hemisphere;
    case GradientShape::InvHemispherical:
        return hemisphere;
    case GradientShape::Curved:
        return 1.0 - (1.0 - u) * (1.0 - u);
    case GradientShape::InvCurved:
        return (1.0 - u) * (1.0 - u);
    }
    return u;
}

} // namespace musacad::core::hatch
