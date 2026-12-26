// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/region.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>

#include "musacad/core/math/math.hpp"
#include "musacad/core/path_edit.hpp"

namespace musacad::core::region {

namespace {

/// One line or arc, from `a` to `b`.
struct Edge {
    Vec2 a{};
    Vec2 b{};
    double bulge = 0.0;
};

struct Circle {
    Vec2 center{};
    double radius = 0.0;
};

/// Too flat to be told from a line.
bool straight(const Edge& e) { return std::abs(e.bulge) < 1e-9; }

double turn_of(const Edge& e) { return 4.0 * std::atan(e.bulge); }

Circle circle_of(const Edge& e) {
    // The centre is off the chord's middle, to its left, by (1 - b^2) / 4b chords.
    const Vec2 chord = e.b - e.a;
    const double k = (1.0 - e.bulge * e.bulge) / (4.0 * e.bulge);
    const Vec2 center = (e.a + e.b) * 0.5 + Vec2{-chord.y, chord.x} * k;
    return {center, length(chord) * (1.0 + e.bulge * e.bulge) / (4.0 * std::abs(e.bulge))};
}

/// Where along the edge `p` (on its line or circle) is: 0 at `a`, 1 at `b`.
double parameter(const Edge& e, Vec2 p) {
    if (straight(e)) {
        const Vec2 d = e.b - e.a;
        const double size = dot(d, d);
        return size > 0.0 ? dot(p - e.a, d) / size : 0.0;
    }
    const Circle c = circle_of(e);
    const double turn = turn_of(e);
    const Vec2 from = e.a - c.center;
    const Vec2 to = p - c.center;
    double angle = std::atan2(cross(from, to), dot(from, to)); // -pi to pi
    if (turn > 0.0) {
        angle += angle < 0.0 ? kTwoPi : 0.0;
    } else {
        angle -= angle > 0.0 ? kTwoPi : 0.0;
    }
    const double t = angle / turn;
    // Just before the start comes out as nearly a full turn past it.
    const double before = t - kTwoPi / std::abs(turn);
    return std::abs(before) < std::abs(t - 1.0) && t > 1.0 ? before : t;
}

Vec2 point_at(const Edge& e, double t) {
    if (straight(e)) {
        return e.a + (e.b - e.a) * t;
    }
    const Circle c = circle_of(e);
    const double angle = turn_of(e) * t;
    const Vec2 r = e.a - c.center;
    const double cs = std::cos(angle);
    const double sn = std::sin(angle);
    return c.center + Vec2{r.x * cs - r.y * sn, r.x * sn + r.y * cs};
}

/// The direction the edge leaves `a` in, or with `at_end`, arrives at `b` in.
Vec2 direction(const Edge& e, bool at_end) {
    const Vec2 chord = e.b - e.a;
    const double half = 2.0 * std::atan(e.bulge) * (at_end ? 1.0 : -1.0);
    const double cs = std::cos(half);
    const double sn = std::sin(half);
    const double size = length(chord);
    return size > 0.0 ? Vec2{(chord.x * cs - chord.y * sn) / size, (chord.x * sn + chord.y * cs) / size} : Vec2{1.0, 0.0};
}

std::vector<Edge> edges_of(const Loops& loops) {
    std::vector<Edge> out;
    for (const Loop& l : loops) {
        for (std::size_t i = 0; i < l.points.size(); ++i) {
            const Edge e{l.points[i], l.points[(i + 1) % l.points.size()], i < l.bulges.size() ? l.bulges[i] : 0.0};
            if (distance(e.a, e.b) > 0.0) {
                out.push_back(e);
            }
        }
    }
    return out;
}

/// How far apart two points can be and be one: a part in a thousand million of the size.
double tolerance_of(const std::vector<Edge>& edges) {
    Vec2 lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    Vec2 hi{std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest()};
    for (const Edge& e : edges) {
        lo = {std::min({lo.x, e.a.x, e.b.x}), std::min({lo.y, e.a.y, e.b.y})};
        hi = {std::max({hi.x, e.a.x, e.b.x}), std::max({hi.y, e.a.y, e.b.y})};
    }
    if (edges.empty()) {
        return 1e-9;
    }
    const double reach = std::max({std::abs(lo.x), std::abs(lo.y), std::abs(hi.x), std::abs(hi.y)});
    return std::max(distance(lo, hi) * 1e-9, reach * 1e-13);
}

struct Box {
    Vec2 lo{};
    Vec2 hi{};
};
Box box_of(const Edge& e, double grow) {
    Box b{{std::min(e.a.x, e.b.x), std::min(e.a.y, e.b.y)}, {std::max(e.a.x, e.b.x), std::max(e.a.y, e.b.y)}};
    if (!straight(e)) {
        const Circle c = circle_of(e);
        for (const Vec2 way : {Vec2{1, 0}, Vec2{0, 1}, Vec2{-1, 0}, Vec2{0, -1}}) {
            const Vec2 p = c.center + way * c.radius;
            const double t = parameter(e, p);
            if (t >= 0.0 && t <= 1.0) {
                b.lo = {std::min(b.lo.x, p.x), std::min(b.lo.y, p.y)};
                b.hi = {std::max(b.hi.x, p.x), std::max(b.hi.y, p.y)};
            }
        }
    }
    return {b.lo - Vec2{grow, grow}, b.hi + Vec2{grow, grow}};
}

/// Points the two edges' lines or circles share. None when they are the same line or circle:
/// the ends of each that are on the other are what divides them then.
std::vector<Vec2> crossings(const Edge& p, const Edge& q, double tol) {
    std::vector<Vec2> out;
    if (straight(p) && straight(q)) {
        const Vec2 d = p.b - p.a;
        const Vec2 e = q.b - q.a;
        const double den = cross(d, e);
        if (std::abs(den) > 1e-12 * length(d) * length(e)) {
            out.push_back(p.a + d * (cross(q.a - p.a, e) / den));
        }
        return out;
    }
    if (straight(p) != straight(q)) {
        const Edge& line = straight(p) ? p : q;
        const Circle c = circle_of(straight(p) ? q : p);
        const Vec2 d = normalized(line.b - line.a);
        const Vec2 foot = line.a + d * dot(c.center - line.a, d);
        const double off = distance(foot, c.center);
        if (off > c.radius + tol) {
            return out;
        }
        const double half = std::sqrt(std::max(0.0, c.radius * c.radius - off * off));
        out.push_back(foot - d * half);
        out.push_back(foot + d * half);
        return out;
    }
    const Circle a = circle_of(p);
    const Circle b = circle_of(q);
    const Vec2 d = b.center - a.center;
    const double apart = length(d);
    if (apart <= tol || apart > a.radius + b.radius + tol || apart < std::abs(a.radius - b.radius) - tol) {
        return out;
    }
    const double along = (apart * apart + a.radius * a.radius - b.radius * b.radius) / (2.0 * apart);
    const double half = std::sqrt(std::max(0.0, a.radius * a.radius - along * along));
    const Vec2 u = d * (1.0 / apart);
    out.push_back(a.center + u * along + Vec2{-u.y, u.x} * half);
    out.push_back(a.center + u * along - Vec2{-u.y, u.x} * half);
    return out;
}

double off_edge(const Edge& e, Vec2 p) {
    if (straight(e)) {
        return std::abs(cross(normalized(e.b - e.a), p - e.a));
    }
    const Circle c = circle_of(e);
    return std::abs(distance(p, c.center) - c.radius);
}

/// Points nearer than `tol` to each other are the same point, by its number.
class Points {
public:
    explicit Points(double tol) : tol_(tol), cell_(tol * 8.0) {}
    std::size_t number(Vec2 p) {
        const auto x = static_cast<std::int64_t>(std::floor(p.x / cell_));
        const auto y = static_cast<std::int64_t>(std::floor(p.y / cell_));
        for (std::int64_t i = x - 1; i <= x + 1; ++i) {
            for (std::int64_t k = y - 1; k <= y + 1; ++k) {
                const auto it = cells_.find({i, k});
                if (it == cells_.end()) {
                    continue;
                }
                for (const std::size_t n : it->second) {
                    if (distance(points_[n], p) <= tol_) {
                        return n;
                    }
                }
            }
        }
        cells_[{x, y}].push_back(points_.size());
        points_.push_back(p);
        return points_.size() - 1;
    }
    [[nodiscard]] Vec2 operator[](std::size_t n) const { return points_[n]; }

private:
    double tol_;
    double cell_;
    std::vector<Vec2> points_;
    std::map<std::pair<std::int64_t, std::int64_t>, std::vector<std::size_t>> cells_;
};

/// Winding of one loop round `p`, which is not on it.
double winding(const Loop& l, Vec2 p) {
    double sum = 0.0;
    for (std::size_t i = 0; i < l.points.size(); ++i) {
        const Edge e{l.points[i], l.points[(i + 1) % l.points.size()], i < l.bulges.size() ? l.bulges[i] : 0.0};
        if (distance(e.a, e.b) <= 0.0) {
            continue;
        }
        const Vec2 u = e.a - p;
        const Vec2 v = e.b - p;
        const double side = cross(u, v); // positive: `p` is to the left of the chord
        if (!straight(e) && side == 0.0 && dot(u, v) < 0.0) {
            sum += e.bulge > 0.0 ? kPi : -kPi; // on the chord: half round, the arc's way
            continue;
        }
        sum += std::atan2(side, dot(u, v));
        if (!straight(e)) {
            // Between the chord and the arc, the arc goes round the other way.
            const Circle c = circle_of(e);
            if (distance(p, c.center) < c.radius && (e.bulge > 0.0 ? side < 0.0 : side > 0.0)) {
                sum += e.bulge > 0.0 ? kTwoPi : -kTwoPi;
            }
        }
    }
    return sum / kTwoPi;
}

/// A piece of the result's boundary, the area on its left, between two numbered points.
struct Piece {
    std::size_t from = 0;
    std::size_t to = 0;
    double bulge = 0.0;
    bool used = false;
};

/// Takes out the points where a line only goes on, or an arc of the same circle.
Loop tidied(Loop l, double tol) {
    std::size_t i = 0;
    std::size_t still = 0;
    while (l.points.size() > 2 && still < l.points.size()) {
        const std::size_t n = l.points.size();
        i %= n;
        const std::size_t before = (i + n - 1) % n;
        const std::size_t after = (i + 1) % n;
        const Edge in{l.points[before], l.points[i], l.bulges[before]};
        const Edge out{l.points[i], l.points[after], l.bulges[i]};
        std::optional<double> one;
        if (straight(in) && straight(out)) {
            const Edge whole{in.a, out.b, 0.0};
            if (distance(in.a, out.b) > tol && off_edge(whole, in.b) <= tol && dot(in.b - in.a, out.b - out.a) > 0.0) {
                one = 0.0;
            }
        } else if (!straight(in) && !straight(out) && (in.bulge > 0.0) == (out.bulge > 0.0)) {
            const Circle a = circle_of(in);
            const Circle b = circle_of(out);
            const double turn = turn_of(in) + turn_of(out);
            if (distance(a.center, b.center) <= tol * 4.0 && std::abs(a.radius - b.radius) <= tol * 4.0 &&
                std::abs(turn) <= kPi * 1.0001) {
                one = std::tan(turn / 4.0);
            }
        }
        if (one) {
            l.bulges[before] = *one;
            l.points.erase(l.points.begin() + static_cast<std::ptrdiff_t>(i));
            l.bulges.erase(l.bulges.begin() + static_cast<std::ptrdiff_t>(i));
            still = 0;
            i = before > i ? before - 1 : before;
            continue;
        }
        ++i;
        ++still;
    }
    return l;
}

} // namespace

bool contains(const Loops& loops, Vec2 p) {
    int round = 0;
    for (const Loop& l : loops) {
        round += static_cast<int>(std::lround(std::abs(winding(l, p)))) % 2;
    }
    return round % 2 == 1;
}

double area(const Loop& l) {
    double sum = 0.0;
    for (std::size_t i = 0; i < l.points.size(); ++i) {
        const Vec2 a = l.points[i] - l.points[0];
        const Vec2 b = l.points[(i + 1) % l.points.size()] - l.points[0];
        sum += cross(a, b) * 0.5;
        const Edge e{a, b, i < l.bulges.size() ? l.bulges[i] : 0.0};
        if (!straight(e) && distance(a, b) > 0.0) {
            const double r = circle_of(e).radius;
            const double turn = turn_of(e);
            sum += r * r * (turn - std::sin(turn)) * 0.5;
        }
    }
    return sum;
}

double area(const Loops& loops) {
    double sum = 0.0;
    for (std::size_t i = 0; i < loops.size(); ++i) {
        int round = 0;
        for (std::size_t k = 0; k < loops.size(); ++k) {
            if (k != i && !loops[i].points.empty()) {
                // The middle of a side: a corner can be on the other loop.
                const Edge e{loops[i].points[0], loops[i].points[1 % loops[i].points.size()],
                             loops[i].bulges.empty() ? 0.0 : loops[i].bulges[0]};
                round += static_cast<int>(std::lround(std::abs(winding(loops[k], point_at(e, 0.5)))));
            }
        }
        sum += round % 2 == 0 ? std::abs(area(loops[i])) : -std::abs(area(loops[i]));
    }
    return sum;
}

double perimeter(const Loops& loops) {
    double sum = 0.0;
    for (const Edge& e : edges_of(loops)) {
        sum += straight(e) ? distance(e.a, e.b) : circle_of(e).radius * std::abs(turn_of(e));
    }
    return sum;
}

bool crosses_itself(const Loop& loop) {
    const std::vector<Edge> edges = edges_of({loop});
    const double tol = tolerance_of(edges);
    std::vector<Box> boxes;
    for (const Edge& e : edges) {
        boxes.push_back(box_of(e, tol));
    }
    for (std::size_t i = 0; i < edges.size(); ++i) {
        for (std::size_t k = i + 1; k < edges.size(); ++k) {
            const Box& a = boxes[i];
            const Box& b = boxes[k];
            if (a.lo.x > b.hi.x || b.lo.x > a.hi.x || a.lo.y > b.hi.y || b.lo.y > a.hi.y) {
                continue;
            }
            const auto shared = [&](Vec2 p) {
                return (k == i + 1 && distance(p, edges[i].b) <= tol * 4.0) ||
                       (i == 0 && k + 1 == edges.size() && distance(p, edges[0].a) <= tol * 4.0);
            };
            std::vector<Vec2> meet = crossings(edges[i], edges[k], tol);
            for (const Vec2 p : {edges[k].a, edges[k].b}) {
                if (off_edge(edges[i], p) <= tol) {
                    meet.push_back(p);
                }
            }
            for (const Vec2 p : {edges[i].a, edges[i].b}) {
                if (off_edge(edges[k], p) <= tol) {
                    meet.push_back(p);
                }
            }
            for (const Vec2 p : meet) {
                const double s = parameter(edges[i], p);
                const double t = parameter(edges[k], p);
                if (s >= -1e-9 && s <= 1.0 + 1e-9 && t >= -1e-9 && t <= 1.0 + 1e-9 && !shared(p)) {
                    return true;
                }
            }
        }
    }
    return false;
}

Loops combine(const Loops& a, const Loops& b, Operation operation) {
    std::vector<Edge> edges = edges_of(a);
    const std::size_t first = edges.size();
    for (const Edge& e : edges_of(b)) {
        edges.push_back(e);
    }
    const double tol = tolerance_of(edges);
    std::vector<Box> boxes;
    for (const Edge& e : edges) {
        boxes.push_back(box_of(e, tol));
    }
    // Every edge of one cut where it meets the other.
    std::vector<std::vector<double>> cuts(edges.size());
    const auto cut = [&](std::size_t i, Vec2 p) {
        const double t = parameter(edges[i], p);
        if (t > 0.0 && t < 1.0 && distance(p, edges[i].a) > tol && distance(p, edges[i].b) > tol) {
            cuts[i].push_back(t);
        }
    };
    const auto on = [&](std::size_t i, Vec2 p) {
        const double slack = tol / std::max(distance(edges[i].a, edges[i].b), tol);
        const double t = parameter(edges[i], p);
        return t >= -slack && t <= 1.0 + slack;
    };
    for (std::size_t i = 0; i < first; ++i) {
        for (std::size_t k = first; k < edges.size(); ++k) {
            const Box& p = boxes[i];
            const Box& q = boxes[k];
            if (p.lo.x > q.hi.x || q.lo.x > p.hi.x || p.lo.y > q.hi.y || q.lo.y > p.hi.y) {
                continue;
            }
            for (const Vec2 c : crossings(edges[i], edges[k], tol)) {
                if (on(i, c) && on(k, c)) {
                    cut(i, c);
                    cut(k, c);
                }
            }
            for (const Vec2 c : {edges[k].a, edges[k].b}) {
                if (off_edge(edges[i], c) <= tol) {
                    cut(i, c);
                }
            }
            for (const Vec2 c : {edges[i].a, edges[i].b}) {
                if (off_edge(edges[k], c) <= tol) {
                    cut(k, c);
                }
            }
        }
    }
    Points points(tol * 4.0);
    std::vector<Piece> pieces;
    const auto both = [&](Vec2 p) {
        const bool in_a = contains(a, p);
        const bool in_b = contains(b, p);
        switch (operation) {
        case Operation::Union:
            return in_a || in_b;
        case Operation::Subtract:
            return in_a && !in_b;
        case Operation::Intersect:
            break;
        }
        return in_a && in_b;
    };
    std::map<std::pair<std::size_t, std::size_t>, std::vector<Vec2>> known; // an edge both have is one
    for (std::size_t i = 0; i < edges.size(); ++i) {
        std::vector<double>& at = cuts[i];
        at.push_back(0.0);
        at.push_back(1.0);
        std::sort(at.begin(), at.end());
        std::size_t from = points.number(edges[i].a);
        double t0 = 0.0;
        for (std::size_t n = 1; n < at.size(); ++n) {
            const Vec2 end = at[n] >= 1.0 ? edges[i].b : point_at(edges[i], at[n]);
            const std::size_t to = points.number(end);
            const double part = at[n] - t0;
            if (to == from) {
                continue; // nothing between
            }
            const double bulge = straight(edges[i]) ? 0.0 : std::tan(std::atan(edges[i].bulge) * part);
            const Vec2 middle = point_at(edges[i], t0 + part * 0.5);
            std::vector<Vec2>& same = known[std::minmax(from, to)];
            const bool again = std::any_of(same.begin(), same.end(),
                                           [&](Vec2 m) { return distance(m, middle) <= tol * 64.0; });
            if (!again) {
                same.push_back(middle);
                const Edge piece{points[from], points[to], bulge};
                // Square to the piece at its middle: along the chord, for an arc as for a line.
                const Vec2 chord = normalized(piece.b - piece.a);
                const double step = std::max(tol * 8.0, std::min(distance(piece.a, piece.b) * 1e-4, tol * 1e4));
                const Vec2 left = Vec2{-chord.y, chord.x} * step;
                const bool in_left = both(middle + left);
                const bool in_right = both(middle - left);
                if (in_left != in_right) {
                    pieces.push_back(in_left ? Piece{from, to, bulge} : Piece{to, from, -bulge});
                }
            }
            from = to;
            t0 = at[n];
        }
    }
    // Follow the boundary, the area on the left. Where several pieces leave a point the one
    // that turns left most is this loop's, so loops that only touch stay apart.
    std::map<std::size_t, std::vector<std::size_t>> leaving;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        leaving[pieces[i].from].push_back(i);
    }
    const auto edge = [&](const Piece& p) { return Edge{points[p.from], points[p.to], p.bulge}; };
    Loops out;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        if (pieces[i].used) {
            continue;
        }
        Loop loop;
        std::size_t at = i;
        bool closed = false;
        while (!pieces[at].used) {
            pieces[at].used = true;
            loop.points.push_back(points[pieces[at].from]);
            loop.bulges.push_back(pieces[at].bulge);
            if (pieces[at].to == pieces[i].from) {
                closed = true;
                break;
            }
            const Vec2 arriving = direction(edge(pieces[at]), true);
            std::size_t next = pieces.size();
            double most = -10.0;
            for (const std::size_t k : leaving[pieces[at].to]) {
                if (pieces[k].used) {
                    continue;
                }
                const Vec2 going = direction(edge(pieces[k]), false);
                double turn = std::atan2(cross(arriving, going), dot(arriving, going));
                turn = turn > kPi - 1e-6 ? -turn : turn; // straight back: another loop that touches
                if (turn > most) {
                    most = turn;
                    next = k;
                }
            }
            if (next == pieces.size()) {
                break;
            }
            at = next;
        }
        if (!closed) {
            continue;
        }
        loop = tidied(std::move(loop), tol * 4.0);
        if (loop.points.size() >= 2 && std::abs(area(loop)) > tol * tol) {
            out.push_back(std::move(loop));
        }
    }
    return out;
}

Loops join(const std::vector<Path>& paths, std::vector<int>& loop_of) {
    loop_of.assign(paths.size(), -1);
    std::vector<Edge> all;
    for (const Path& p : paths) {
        for (std::size_t i = 0; i + 1 < p.points.size(); ++i) {
            all.push_back({p.points[i], p.points[i + 1], 0.0});
        }
    }
    Points points(std::max(tolerance_of(all), 1e-9));
    struct Ends {
        std::size_t a;
        std::size_t b;
    };
    std::vector<Ends> ends;
    std::map<std::size_t, std::vector<std::size_t>> at;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].points.size() < 2) {
            ends.push_back({0, 0});
            continue;
        }
        ends.push_back({points.number(paths[i].points.front()), points.number(paths[i].points.back())});
        at[ends[i].a].push_back(i);
        at[ends[i].b].push_back(i);
    }
    Loops out;
    std::vector<bool> tried(paths.size(), false);
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (tried[i] || paths[i].points.size() < 2) {
            continue;
        }
        Loop loop;
        std::vector<std::size_t> taken;
        std::size_t now = i;
        std::size_t from = ends[i].a;
        bool closed = false;
        while (!tried[now]) {
            tried[now] = true;
            taken.push_back(now);
            const Path& p = paths[now];
            const bool forward = ends[now].a == from;
            const std::size_t n = p.points.size();
            for (std::size_t k = 0; k + 1 < n; ++k) {
                loop.points.push_back(forward ? p.points[k] : p.points[n - 1 - k]);
                const std::size_t piece = forward ? k : n - 2 - k;
                const double bulge = piece < p.bulges.size() ? p.bulges[piece] : 0.0;
                loop.bulges.push_back(forward ? bulge : -bulge);
            }
            from = forward ? ends[now].b : ends[now].a;
            const std::vector<std::size_t>& here = at[from];
            if (here.size() != 2) {
                break;
            }
            if (from == ends[i].a) {
                closed = true;
                break;
            }
            now = here[0] == now ? here[1] : here[0];
        }
        if (closed && loop.points.size() >= 2) {
            for (const std::size_t k : taken) {
                loop_of[k] = static_cast<int>(out.size());
            }
            out.push_back(std::move(loop));
        }
    }
    return out;
}

namespace {
std::vector<Edge> edges_of(const Path& p) {
    std::vector<Edge> out;
    for (std::size_t i = 0; i + 1 < p.points.size(); ++i) {
        out.push_back({p.points[i], p.points[i + 1], i < p.bulges.size() ? p.bulges[i] : 0.0});
    }
    return out;
}
} // namespace

std::vector<double> places_met(const Path& path, const Path& edge) {
    const std::vector<Edge> mine = edges_of(path);
    const std::vector<Edge> others = edges_of(edge);
    std::vector<Edge> all = mine;
    all.insert(all.end(), others.begin(), others.end());
    const double tol = tolerance_of(all);
    std::vector<double> out;
    for (std::size_t i = 0; i < mine.size(); ++i) {
        const double slack = tol / std::max(distance(mine[i].a, mine[i].b), tol);
        for (const Edge& o : others) {
            const double other_slack = tol / std::max(distance(o.a, o.b), tol);
            for (const Vec2 p : crossings(mine[i], o, tol)) {
                const double s = parameter(mine[i], p);
                const double t = parameter(o, p);
                if (s >= -slack && s <= 1.0 + slack && t >= -other_slack && t <= 1.0 + other_slack) {
                    out.push_back(static_cast<double>(i) + std::clamp(s, 0.0, 1.0));
                }
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end(), [](double a, double b) { return b - a < 1e-9; }), out.end());
    return out;
}

double nearest_place(const Path& path, Vec2 p) {
    const std::vector<Edge> edges = edges_of(path);
    double best = 0.0;
    double least = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < edges.size(); ++i) {
        for (const double t : {0.0, 1.0, std::clamp(parameter(edges[i], p), 0.0, 1.0)}) {
            const double d = distance(point_at(edges[i], t), p);
            if (d < least) {
                least = d;
                best = static_cast<double>(i) + t;
            }
        }
    }
    return best;
}

Vec2 point_on(const Path& path, double place) {
    const std::vector<Edge> edges = edges_of(path);
    if (edges.empty()) {
        return path.points.empty() ? Vec2{} : path.points.front();
    }
    const auto i = static_cast<std::size_t>(std::clamp(std::floor(place), 0.0, static_cast<double>(edges.size() - 1)));
    return point_at(edges[i], place - static_cast<double>(i));
}

Path part_of(const Path& path, double from, double to) {
    const std::vector<Edge> edges = edges_of(path);
    Path out;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const double s = std::max(from - static_cast<double>(i), 0.0);
        const double e = std::min(to - static_cast<double>(i), 1.0);
        if (e - s <= 1e-12) {
            continue;
        }
        if (out.points.empty()) {
            out.points.push_back(s <= 0.0 ? edges[i].a : point_at(edges[i], s));
        }
        out.points.push_back(e >= 1.0 ? edges[i].b : point_at(edges[i], e));
        out.bulges.push_back(straight(edges[i]) ? 0.0 : std::tan(std::atan(edges[i].bulge) * (e - s)));
    }
    return out;
}

Path reversed(const Path& path) {
    Path out{{path.points.rbegin(), path.points.rend()}, {path.bulges.rbegin(), path.bulges.rend()}};
    for (double& b : out.bulges) {
        b = -b;
    }
    return out;
}

Path chained(std::vector<Path> pieces) {
    if (pieces.empty()) {
        return {};
    }
    std::vector<Edge> all;
    for (const Path& p : pieces) {
        if (p.points.size() < 2) {
            return {};
        }
        const std::vector<Edge> e = edges_of(p);
        all.insert(all.end(), e.begin(), e.end());
    }
    const double tol = std::max(tolerance_of(all), 1e-9);
    Path out = std::move(pieces.front());
    pieces.erase(pieces.begin());
    const auto meet = [&](Vec2 a, Vec2 b) { return distance(a, b) <= tol; };
    while (!pieces.empty()) {
        bool found = false;
        for (std::size_t i = 0; i < pieces.size() && !found; ++i) {
            Path next = pieces[i];
            if (meet(out.points.back(), next.points.front()) || meet(out.points.back(), next.points.back())) {
                next = meet(out.points.back(), next.points.front()) ? next : reversed(next);
                out.points.insert(out.points.end(), next.points.begin() + 1, next.points.end());
                out.bulges.insert(out.bulges.end(), next.bulges.begin(), next.bulges.end());
                found = true;
            } else if (meet(out.points.front(), next.points.back()) || meet(out.points.front(), next.points.front())) {
                next = meet(out.points.front(), next.points.back()) ? next : reversed(next);
                next.points.insert(next.points.end(), out.points.begin() + 1, out.points.end());
                next.bulges.insert(next.bulges.end(), out.bulges.begin(), out.bulges.end());
                out = std::move(next);
                found = true;
            }
            if (found) {
                pieces.erase(pieces.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
        if (!found) {
            return {};
        }
    }
    return out;
}

} // namespace musacad::core::region
