// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/insert_clip.hpp"

#include "musacad/core/hatch.hpp"

#include <algorithm>
#include <cmath>

namespace musacad::core::clip {

namespace {

double cross_of(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }

struct Box {
    Vec2 lo{1e300, 1e300};
    Vec2 hi{-1e300, -1e300};
    void add(Vec2 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    [[nodiscard]] bool meets(const Box& o, double tol) const {
        return lo.x <= o.hi.x + tol && o.lo.x <= hi.x + tol && lo.y <= o.hi.y + tol && o.lo.y <= hi.y + tol;
    }
};

Box box_of(const std::vector<Vec2>& pts) {
    Box b;
    for (const Vec2& p : pts) {
        b.add(p);
    }
    return b;
}

/// What counts as on the boundary: far below anything drawn, above the rounding of its size
/// and of where it is.
double tolerance_of(const Box& b) {
    const double size = std::max(b.hi.x - b.lo.x, b.hi.y - b.lo.y);
    const double away = std::max({std::abs(b.lo.x), std::abs(b.lo.y), std::abs(b.hi.x), std::abs(b.hi.y)});
    return std::max(size * 1e-9, away * 1e-14);
}

double to_edge(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const double len2 = d.x * d.x + d.y * d.y;
    const double t = len2 > 0.0 ? std::clamp(((p.x - a.x) * d.x + (p.y - a.y) * d.y) / len2, 0.0, 1.0) : 0.0;
    return distance(p, a + d * t);
}

} // namespace

Mat3 placement(Vec2 pos, double scale_x, double scale_y, double rotation, Vec2 base) {
    return Mat3::translation(pos) * Mat3::rotation(rotation) * Mat3::scale({scale_x, scale_y}) *
           Mat3::translation({-base.x, -base.y});
}

std::optional<Mat3> inverse_placement(Vec2 pos, double scale_x, double scale_y, double rotation, Vec2 base) {
    if (!(std::abs(scale_x) > 1e-12) || !(std::abs(scale_y) > 1e-12)) {
        return std::nullopt;
    }
    return Mat3::translation(base) * Mat3::scale({1.0 / scale_x, 1.0 / scale_y}) * Mat3::rotation(-rotation) *
           Mat3::translation({-pos.x, -pos.y});
}

bool valid_boundary(const std::vector<Vec2>& b) {
    const std::size_t n = b.size();
    if (n < 3) {
        return false;
    }
    const Box box = box_of(b);
    const double size = std::max(box.hi.x - box.lo.x, box.hi.y - box.lo.y);
    double area = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(b[i].x) || !std::isfinite(b[i].y)) {
            return false;
        }
        area += cross_of(b[i] - b[0], b[(i + 1) % n] - b[0]);
    }
    if (!(std::abs(area) > size * size * 1e-12)) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 2; j < n; ++j) {
            if (i == 0 && j == n - 1) {
                continue; // neighbours, round the end
            }
            const Vec2 a0 = b[i];
            const Vec2 a1 = b[i + 1];
            const Vec2 c0 = b[j];
            const Vec2 c1 = b[(j + 1) % n];
            const double d0 = cross_of(a1 - a0, c0 - a0);
            const double d1 = cross_of(a1 - a0, c1 - a0);
            const double e0 = cross_of(c1 - c0, a0 - c0);
            const double e1 = cross_of(c1 - c0, a1 - c0);
            if (((d0 > 0.0 && d1 < 0.0) || (d0 < 0.0 && d1 > 0.0)) && ((e0 > 0.0 && e1 < 0.0) || (e0 < 0.0 && e1 > 0.0))) {
                return false;
            }
        }
    }
    return true;
}

Region::Region(std::vector<Vec2> boundary) : loops_{std::move(boundary)} {
    const Box box = box_of(loops_[0]);
    lo_ = box.lo;
    hi_ = box.hi;
    tol_ = tolerance_of(box);
    std::vector<Vec2> tris;
    hatch::triangulate_filled(loops_, tris);
    for (std::size_t i = 0; i + 2 < tris.size(); i += 3) {
        const double turn = cross_of(tris[i + 1] - tris[i], tris[i + 2] - tris[i]);
        if (turn == 0.0) {
            continue;
        }
        tris_.push_back(tris[i]);
        tris_.push_back(turn > 0.0 ? tris[i + 1] : tris[i + 2]);
        tris_.push_back(turn > 0.0 ? tris[i + 2] : tris[i + 1]);
    }
}

bool Region::holds(Vec2 p) const {
    if (hatch::point_in_loops(loops_, p)) {
        return true;
    }
    const std::vector<Vec2>& b = loops_[0];
    for (std::size_t i = 0; i < b.size(); ++i) {
        if (to_edge(p, b[i], b[(i + 1) % b.size()]) <= tol_) {
            return true;
        }
    }
    return false;
}

void Region::segment(Vec2 a, Vec2 b, std::vector<Vec2>& out) const {
    Box own;
    own.add(a);
    own.add(b);
    if (!Box{lo_, hi_}.meets(own, tol_)) {
        return;
    }
    const Vec2 d = b - a;
    const double len = length(d);
    if (len <= tol_) { // a dot
        if (holds(a)) {
            out.push_back(a);
            out.push_back(b);
        }
        return;
    }
    const std::vector<Vec2>& loop = loops_[0];
    std::vector<double> cuts{0.0, 1.0};
    for (std::size_t i = 0; i < loop.size(); ++i) {
        const Vec2 p = loop[i];
        const Vec2 e = loop[(i + 1) % loop.size()] - p;
        const double el = length(e);
        const double den = cross_of(d, e);
        if (el <= 0.0 || std::abs(den) <= 1e-12 * len * el) {
            continue; // parallel: the edges next to this one cut it
        }
        const double t = cross_of(p - a, e) / den;
        const double u = cross_of(p - a, d) / den;
        if (t > 0.0 && t < 1.0 && u >= -tol_ / el && u <= 1.0 + tol_ / el) {
            cuts.push_back(t);
        }
    }
    std::sort(cuts.begin(), cuts.end());
    // Pieces next to each other are kept as one.
    double from = -1.0;
    const auto flush = [&](double to) {
        if (from >= 0.0) {
            out.push_back(from <= 0.0 ? a : a + d * from);
            out.push_back(to >= 1.0 ? b : a + d * to);
            from = -1.0;
        }
    };
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        if ((cuts[i + 1] - cuts[i]) * len <= tol_) {
            continue; // nothing between two cuts at one place
        }
        if (!holds(a + d * (0.5 * (cuts[i] + cuts[i + 1])))) {
            flush(cuts[i]);
        } else if (from < 0.0) {
            from = cuts[i];
        }
    }
    flush(1.0);
}

void Region::triangle(Vec2 a, Vec2 b, Vec2 c, std::vector<Vec2>& out) const {
    Box own;
    own.add(a);
    own.add(b);
    own.add(c);
    if (!Box{lo_, hi_}.meets(own, 0.0)) {
        return;
    }
    std::vector<Vec2> poly;
    std::vector<Vec2> next;
    for (std::size_t i = 0; i + 2 < tris_.size(); i += 3) {
        Box part;
        for (std::size_t k = 0; k < 3; ++k) {
            part.add(tris_[i + k]);
        }
        if (!part.meets(own, 0.0)) {
            continue;
        }
        poly.assign({a, b, c});
        for (std::size_t e = 0; e < 3 && poly.size() >= 3; ++e) { // Sutherland-Hodgman
            const Vec2 at = tris_[i + e];
            const Vec2 dir = tris_[i + (e + 1) % 3] - at;
            next.clear();
            for (std::size_t v = 0; v < poly.size(); ++v) {
                const Vec2 p = poly[v];
                const Vec2 q = poly[(v + 1) % poly.size()];
                const double sp = cross_of(dir, p - at);
                const double sq = cross_of(dir, q - at);
                if (sp >= 0.0) {
                    next.push_back(p);
                }
                if ((sp > 0.0 && sq < 0.0) || (sp < 0.0 && sq > 0.0)) {
                    next.push_back(p + (q - p) * (sp / (sp - sq)));
                }
            }
            poly.swap(next);
        }
        for (std::size_t v = 2; v < poly.size(); ++v) {
            if (cross_of(poly[v - 1] - poly[0], poly[v] - poly[0]) != 0.0) {
                out.push_back(poly[0]);
                out.push_back(poly[v - 1]);
                out.push_back(poly[v]);
            }
        }
    }
}

void clip_segments(const std::vector<Vec2>& boundary, std::vector<InsertSeg>& segs, std::size_t first) {
    if (first >= segs.size()) {
        return;
    }
    const Region region(boundary);
    std::vector<InsertSeg> kept;
    std::vector<Vec2> pieces;
    for (std::size_t k = first; k < segs.size(); ++k) {
        pieces.clear();
        region.segment(segs[k].a, segs[k].b, pieces);
        for (std::size_t i = 0; i + 1 < pieces.size(); i += 2) {
            InsertSeg piece = segs[k];
            piece.a = pieces[i];
            piece.b = pieces[i + 1];
            kept.push_back(piece);
        }
    }
    segs.resize(first);
    segs.insert(segs.end(), kept.begin(), kept.end());
}

void clip_fills(const std::vector<Vec2>& boundary, std::vector<InsertFill>& fills, std::size_t first) {
    if (first >= fills.size()) {
        return;
    }
    const Region region(boundary);
    std::vector<InsertFill> kept;
    std::vector<Vec2> tris;
    for (std::size_t k = first; k < fills.size(); ++k) {
        tris.clear();
        region.triangle(fills[k].a, fills[k].b, fills[k].c, tris);
        for (std::size_t i = 0; i + 2 < tris.size(); i += 3) {
            kept.push_back(InsertFill{tris[i], tris[i + 1], tris[i + 2], fills[k].color});
        }
    }
    fills.resize(first);
    fills.insert(fills.end(), kept.begin(), kept.end());
}

} // namespace musacad::core::clip
