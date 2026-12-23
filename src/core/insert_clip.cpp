// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/insert_clip.hpp"

#include "musacad/core/hatch.hpp"

#include <algorithm>
#include <array>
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

void clip_segments(const std::vector<Vec2>& boundary, std::vector<InsertSeg>& segs, std::size_t first) {
    if (first >= segs.size()) {
        return;
    }
    const std::vector<std::vector<Vec2>> loops{boundary};
    const Box box = box_of(boundary);
    const double tol = tolerance_of(box);
    const std::size_t n = boundary.size();
    const auto inside = [&](Vec2 p) {
        if (hatch::point_in_loops(loops, p)) {
            return true;
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (to_edge(p, boundary[i], boundary[(i + 1) % n]) <= tol) {
                return true;
            }
        }
        return false;
    };
    std::vector<InsertSeg> kept;
    std::vector<double> cuts;
    for (std::size_t k = first; k < segs.size(); ++k) {
        const InsertSeg& s = segs[k];
        Box own;
        own.add(s.a);
        own.add(s.b);
        if (!box.meets(own, tol)) {
            continue;
        }
        const Vec2 d = s.b - s.a;
        const double len = length(d);
        if (len <= tol) { // a dot
            if (inside(s.a)) {
                kept.push_back(s);
            }
            continue;
        }
        cuts.assign({0.0, 1.0});
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 p = boundary[i];
            const Vec2 e = boundary[(i + 1) % n] - p;
            const double el = length(e);
            const double den = cross_of(d, e);
            if (el <= 0.0 || std::abs(den) <= 1e-12 * len * el) {
                continue; // parallel: the edges next to this one cut it
            }
            const double t = cross_of(p - s.a, e) / den;
            const double u = cross_of(p - s.a, d) / den;
            if (t > 0.0 && t < 1.0 && u >= -tol / el && u <= 1.0 + tol / el) {
                cuts.push_back(t);
            }
        }
        std::sort(cuts.begin(), cuts.end());
        // Pieces next to each other are kept as one.
        double from = -1.0;
        const auto flush = [&](double to) {
            if (from >= 0.0) {
                InsertSeg piece = s;
                piece.a = from <= 0.0 ? s.a : s.a + d * from;
                piece.b = to >= 1.0 ? s.b : s.a + d * to;
                kept.push_back(piece);
                from = -1.0;
            }
        };
        for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
            if ((cuts[i + 1] - cuts[i]) * len <= tol) {
                continue; // nothing between two cuts at one place
            }
            if (!inside(s.a + d * (0.5 * (cuts[i] + cuts[i + 1])))) {
                flush(cuts[i]);
            } else if (from < 0.0) {
                from = cuts[i];
            }
        }
        flush(1.0);
    }
    segs.resize(first);
    segs.insert(segs.end(), kept.begin(), kept.end());
}

void clip_fills(const std::vector<Vec2>& boundary, std::vector<InsertFill>& fills, std::size_t first) {
    if (first >= fills.size()) {
        return;
    }
    std::vector<Vec2> tris;
    hatch::triangulate_filled({boundary}, tris);
    const Box box = box_of(boundary);
    std::vector<InsertFill> kept;
    std::vector<Vec2> poly;
    std::vector<Vec2> next;
    for (std::size_t k = first; k < fills.size(); ++k) {
        const InsertFill& f = fills[k];
        Box own;
        own.add(f.a);
        own.add(f.b);
        own.add(f.c);
        if (!box.meets(own, 0.0)) {
            continue;
        }
        for (std::size_t i = 0; i + 2 < tris.size(); i += 3) {
            std::array<Vec2, 3> t{tris[i], tris[i + 1], tris[i + 2]};
            const double turn = cross_of(t[1] - t[0], t[2] - t[0]);
            if (turn == 0.0) {
                continue;
            }
            if (turn < 0.0) {
                std::swap(t[1], t[2]);
            }
            Box part;
            for (const Vec2& p : t) {
                part.add(p);
            }
            if (!part.meets(own, 0.0)) {
                continue;
            }
            poly.assign({f.a, f.b, f.c});
            for (std::size_t e = 0; e < 3 && poly.size() >= 3; ++e) { // Sutherland-Hodgman
                const Vec2 a = t[e];
                const Vec2 dir = t[(e + 1) % 3] - a;
                next.clear();
                for (std::size_t v = 0; v < poly.size(); ++v) {
                    const Vec2 p = poly[v];
                    const Vec2 q = poly[(v + 1) % poly.size()];
                    const double sp = cross_of(dir, p - a);
                    const double sq = cross_of(dir, q - a);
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
                    kept.push_back(InsertFill{poly[0], poly[v - 1], poly[v], f.color});
                }
            }
        }
    }
    fills.resize(first);
    fills.insert(fills.end(), kept.begin(), kept.end());
}

} // namespace musacad::core::clip
