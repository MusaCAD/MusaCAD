// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/object_fields.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <random>

#include "musacad/core/geometry_kernel.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/hatch.hpp"
#include "musacad/core/properties_registry.hpp"
#include "musacad/core/text/text_codes.hpp"

namespace musacad::core::text {

namespace {
double area_of(const std::vector<Vec2>& p) {
    double twice = 0.0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Vec2 a = p[i] - p.front();
        const Vec2 b = p[(i + 1) % p.size()] - p.front();
        twice += a.x * b.y - a.y * b.x;
    }
    return std::abs(twice) * 0.5;
}

double length_of(const std::vector<Vec2>& p, bool closed) {
    double sum = 0.0;
    for (std::size_t i = 1; i < p.size(); ++i) {
        sum += distance(p[i - 1], p[i]);
    }
    return sum + (closed && p.size() > 1 ? distance(p.back(), p.front()) : 0.0);
}

/// The number after `code` in a format ("%pr2"), or -1.
int number_after(std::string_view format, std::string_view code) {
    const std::size_t at = format.find(code);
    if (at == std::string_view::npos) {
        return -1;
    }
    int v = -1;
    const char* first = format.data() + at + code.size();
    (void)std::from_chars(first, format.data() + format.size(), v);
    return v;
}

/// What stands in the brackets after `code` ("%ct8[25.4]").
std::optional<std::string_view> brackets_after(std::string_view format, std::string_view code) {
    const std::size_t at = format.find(code);
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t begin = at + code.size();
    const std::size_t end = format.find(']', begin);
    return end == std::string_view::npos ? std::nullopt : std::optional(format.substr(begin, end - begin));
}

std::string with_thousands(std::string s) {
    std::size_t begin = s.find_first_of("0123456789");
    if (begin == std::string::npos) {
        return s;
    }
    std::size_t end = s.find_first_not_of("0123456789", begin);
    end = end == std::string::npos ? s.size() : end;
    for (std::size_t i = end; i > begin + 3; i -= 3) {
        s.insert(i - 3, ",");
    }
    return s;
}

std::string fixed_mm(int hundredths) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f mm", hundredths / 100.0);
    return buf;
}

class Formula {
public:
    explicit Formula(std::string_view s) : s_(s) {}
    std::optional<double> value() {
        const double v = sum();
        skip();
        return ok_ && at_ == s_.size() && std::isfinite(v) ? std::optional(v) : std::nullopt;
    }

private:
    void skip() {
        while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\t')) {
            ++at_;
        }
    }
    bool take(char c) {
        skip();
        if (at_ < s_.size() && s_[at_] == c) {
            ++at_;
            return true;
        }
        return false;
    }
    double sum() {
        double v = product();
        while (ok_) {
            if (take('+')) {
                v += product();
            } else if (take('-')) {
                v -= product();
            } else {
                break;
            }
        }
        return v;
    }
    double product() {
        double v = power();
        while (ok_) {
            if (take('*')) {
                v *= power();
            } else if (take('/')) {
                v /= power();
            } else {
                break;
            }
        }
        return v;
    }
    double power() {
        const bool minus = take('-');
        double v = single();
        if (ok_ && take('^')) {
            v = std::pow(v, power());
        }
        return minus ? -v : v;
    }
    double single() {
        if (++depth_ > 200) {
            ok_ = false;
            return 0.0;
        }
        double v = 0.0;
        if (take('(')) {
            v = sum();
            ok_ = ok_ && take(')');
        } else {
            skip();
            const char* first = s_.data() + at_;
            const auto [end, err] = std::from_chars(first, s_.data() + s_.size(), v);
            ok_ = ok_ && err == std::errc{};
            at_ += static_cast<std::size_t>(end - first);
        }
        --depth_;
        return v;
    }
    std::string_view s_;
    std::size_t at_ = 0;
    int depth_ = 0;
    bool ok_ = true;
};
} // namespace

std::optional<double> formula_value(std::string_view expression) { return Formula(expression).value(); }

std::vector<ObjectProperty> object_properties(const GeometryStore& store, const IGeometryKernel& kernel,
                                              EntityHandle h) {
    using Kind = ObjectProperty::Kind;
    std::vector<ObjectProperty> out;
    if (!store.is_valid(h)) {
        return out;
    }
    const auto number = [&](const char* name, Kind kind, double v) { out.push_back({name, kind, v, {}, {}}); };
    const auto point = [&](const char* name, Vec2 p) { out.push_back({name, Kind::Point, 0.0, p, {}}); };
    const auto words = [&](const char* name, std::string s) { out.push_back({name, Kind::Text, 0.0, {}, std::move(s)}); };
    // The length and area of anything drawn as one line, measured finely.
    const auto measure = [&](bool closed) {
        std::vector<Vec2> pts;
        kernel.tessellate(store, h, kDefaultTessTolerance * 0.01, pts);
        if (pts.size() < 2) {
            return;
        }
        number("Area", Kind::Area, area_of(pts));
        number("Length", Kind::Length, length_of(pts, closed));
    };
    switch (h.kind) {
    case EntityKind::Line: {
        const LineData* l = store.line(h);
        number("Length", Kind::Length, distance(l->a, l->b));
        number("Angle", Kind::Angle, std::atan2(l->b.y - l->a.y, l->b.x - l->a.x));
        point("StartPoint", l->a);
        point("EndPoint", l->b);
        point("Delta", l->b - l->a);
        break;
    }
    case EntityKind::Circle: {
        const CircleData* c = store.circle(h);
        number("Area", Kind::Area, std::numbers::pi * c->radius * c->radius);
        number("Circumference", Kind::Length, 2.0 * std::numbers::pi * c->radius);
        number("Diameter", Kind::Length, 2.0 * c->radius);
        number("Radius", Kind::Length, c->radius);
        point("Center", c->center);
        break;
    }
    case EntityKind::Arc: {
        const ArcData* a = store.arc(h);
        double total = std::fmod(a->end_angle - a->start_angle, 2.0 * std::numbers::pi);
        total = total <= 0.0 ? total + 2.0 * std::numbers::pi : total;
        const auto at = [&](double t) { return a->center + Vec2{std::cos(t), std::sin(t)} * a->radius; };
        number("ArcLength", Kind::Length, a->radius * total);
        number("Area", Kind::Area, 0.5 * a->radius * a->radius * (total - std::sin(total)));
        number("Radius", Kind::Length, a->radius);
        number("TotalAngle", Kind::Angle, total);
        number("StartAngle", Kind::Angle, a->start_angle);
        number("EndAngle", Kind::Angle, a->end_angle);
        point("Center", a->center);
        point("StartPoint", at(a->start_angle));
        point("EndPoint", at(a->end_angle));
        break;
    }
    case EntityKind::Polyline:
        measure(store.polyline(h)->closed);
        words("Closed", store.polyline(h)->closed ? "Yes" : "No");
        number("Elevation", Kind::Length, store.polyline(h)->elevation);
        break;
    case EntityKind::Spline:
        measure(false);
        break;
    case EntityKind::Ellipse: {
        const EllipseData* e = store.ellipse(h);
        measure(false);
        point("Center", e->center);
        number("MajorRadius", Kind::Length, length(e->major));
        number("MinorRadius", Kind::Length, length(e->major) * e->ratio);
        break;
    }
    case EntityKind::Hatch: {
        const HatchData* d = store.hatch(h);
        // Loops inside an odd number of others are holes.
        std::vector<std::vector<Vec2>> loops = store.hatch_loops(*d);
        double area = 0.0;
        for (std::size_t i = 0; i < loops.size(); ++i) {
            if (loops[i].empty()) {
                continue;
            }
            int inside = 0;
            for (std::size_t k = 0; k < loops.size(); ++k) {
                bool in = false;
                const Vec2 q = loops[i].front();
                for (std::size_t a = 0, b = loops[k].size() - 1; k != i && a < loops[k].size(); b = a++) {
                    const Vec2 p = loops[k][a];
                    const Vec2 r = loops[k][b];
                    in = ((p.y > q.y) != (r.y > q.y) && q.x < (r.x - p.x) * (q.y - p.y) / (r.y - p.y) + p.x) ? !in : in;
                }
                inside += in ? 1 : 0;
            }
            area += inside % 2 == 0 ? area_of(loops[i]) : -area_of(loops[i]);
        }
        number("Area", Kind::Area, area);
        words("PatternName", std::string(store.string_of(*d)));
        number("PatternAngle", Kind::Angle, d->pattern_angle);
        number("PatternScale", Kind::Number, d->pattern_scale);
        break;
    }
    case EntityKind::Point:
        point("Coordinates", store.point(h)->p);
        break;
    case EntityKind::Text: {
        const TextData* t = store.text(h);
        words("TextString", std::string(store.string_of(*t)));
        number("Height", Kind::Length, t->height);
        number("Rotation", Kind::Angle, t->rotation);
        point("InsertionPoint", t->pos);
        words("StyleName", store.text_style_of(*t).name);
        break;
    }
    case EntityKind::MText: {
        const MTextData* m = store.mtext(h);
        words("TextString", std::string(store.string_of(m->text)));
        number("Height", Kind::Length, m->text.height);
        number("Rotation", Kind::Angle, m->text.rotation);
        point("InsertionPoint", m->text.pos);
        break;
    }
    case EntityKind::Insert: {
        const InsertData* i = store.insert(h);
        const BlockDef* b = store.block(i->block);
        words("Name", b != nullptr ? b->name : std::string());
        point("InsertionPoint", i->pos);
        number("Rotation", Kind::Angle, i->rotation);
        number("XScaleFactor", Kind::Number, i->scale_x);
        number("YScaleFactor", Kind::Number, i->scale_y);
        break;
    }
    default:
        break;
    }
    if (const EntityProps* p = store.props(h)) {
        words("Layer", p->layer < store.layers().size() ? store.layers()[p->layer].name : std::string("0"));
        words("Linetype", p->linetype_by_layer() ? std::string("ByLayer") : std::string(store.linetype_name(p->linetype)));
        words("Lineweight", p->lineweight_by_layer() ? std::string("ByLayer")
                                                     : fixed_mm(p->lineweight));
    }
    words("ObjectName", kind_name(h.kind));
    return out;
}

std::uint16_t free_object_number(const GeometryStore& store, std::span<const EntityHandle> objects,
                                 std::set<std::uint16_t>& given) {
    constexpr std::size_t kNumbers = 0x10000;
    std::vector<bool> used(kNumbers, false);
    used[0] = true; // no number
    for (const std::uint16_t id : given) {
        used[id] = true;
    }
    const auto mark = [&](const auto& list) {
        for (const auto& item : list) {
            if constexpr (requires { item.props; }) {
                used[item.props.field_id] = true;
            } else {
                used[item.text.props.field_id] = true;
            }
        }
    };
    // The objects, and the numbers the fields of texts name.
    const auto named_in = [&](std::string_view s) {
        constexpr std::string_view kName = "\\_ObjId";
        for (std::size_t at = s.find(kName); at != std::string_view::npos; at = s.find(kName, at)) {
            at += kName.size();
            const std::size_t digit = std::min(s.find_first_not_of(' ', at), s.size());
            std::uint32_t id = 0;
            (void)std::from_chars(s.data() + digit, s.data() + s.size(), id);
            if (id < kNumbers) {
                used[id] = true;
            }
        }
    };
    for (const EntityHandle h : objects) {
        if (const EntityProps* p = store.props(h)) {
            used[p->field_id] = true;
        }
        if (h.kind == EntityKind::Text) {
            named_in(store.string_of(*store.text(h)));
        } else if (h.kind == EntityKind::MText) {
            named_in(store.string_of(store.mtext(h)->text));
        }
    }
    for (std::uint32_t b = 0; b < store.block_count(); ++b) {
        if (const BlockDef* def = store.block(static_cast<std::uint16_t>(b))) {
            const BlockContent& c = def->content;
            mark(c.lines);
            mark(c.circles);
            mark(c.arcs);
            mark(c.polylines);
            mark(c.texts);
            mark(c.mtexts);
            mark(c.attdefs);
            mark(c.inserts);
            mark(c.hatches);
            mark(c.mlines);
        }
    }
    static std::mt19937 any{std::random_device{}()};
    const std::size_t start = std::uniform_int_distribution<std::size_t>{1, kNumbers - 1}(any);
    for (std::size_t i = 0; i < kNumbers; ++i) {
        const std::size_t id = (start + i) % kNumbers;
        if (!used[id]) {
            given.insert(static_cast<std::uint16_t>(id));
            return static_cast<std::uint16_t>(id);
        }
    }
    return 0;
}

FieldContext field_context_of(const GeometryStore& store, const IGeometryKernel& kernel, std::string_view path) {
    FieldContext fc = make_field_context(path);
    // The drawing's own: its properties (DWGPROPS) and when it was created and saved.
    const DrawingProps& dp = store.drawing_props();
    fc.title = dp.title;
    fc.subject = dp.subject;
    fc.author = dp.author;
    fc.keywords = dp.keywords;
    fc.comments = dp.comments;
    fc.hyperlink_base = dp.hyperlink_base;
    fc.custom = dp.custom;
    fc.created = store.times().created;
    fc.saved = store.times().updated;
    fc.units = store.units();
    // The objects fields refer to.
    auto objects = std::make_shared<ObjectProperties>();
    const auto collect = [&](const auto& arena, EntityKind kind) {
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (!arena.alive(i)) {
                continue;
            }
            const EntityHandle h{i, arena.generations()[i], kind};
            if (const EntityProps* p = store.props(h); p != nullptr && p->field_id != 0) {
                objects->try_emplace(p->field_id, object_properties(store, kernel, h));
            }
        }
    };
    collect(store.points(), EntityKind::Point);
    collect(store.lines(), EntityKind::Line);
    collect(store.circles(), EntityKind::Circle);
    collect(store.arcs(), EntityKind::Arc);
    collect(store.polylines(), EntityKind::Polyline);
    collect(store.splines(), EntityKind::Spline);
    collect(store.ellipses(), EntityKind::Ellipse);
    collect(store.texts(), EntityKind::Text);
    collect(store.mtexts(), EntityKind::MText);
    collect(store.inserts(), EntityKind::Insert);
    collect(store.hatches(), EntityKind::Hatch);
    collect(store.dimensions(), EntityKind::Dimension);
    collect(store.tables(), EntityKind::Table);
    if (!objects->empty()) {
        fc.objects = std::move(objects);
    }
    return fc;
}

std::string format_property(const ObjectProperty& p, std::string_view format, const DrawingUnits& units) {
    using Kind = ObjectProperty::Kind;
    DrawingUnits u = units;
    if (const int lu = number_after(format, "%lu"); lu >= 1 && lu <= 5) {
        u.linear = static_cast<LinearFormat>(lu);
    }
    if (const int au = number_after(format, "%au"); au >= 0 && au <= 4) {
        u.angular = static_cast<AngleFormat>(au);
    }
    if (const int pr = number_after(format, "%pr"); pr >= 0 && pr <= 8) {
        u.linear_precision = static_cast<std::uint8_t>(pr);
        u.angular_precision = static_cast<std::uint8_t>(pr);
    }
    double factor = 1.0;
    if (const auto f = brackets_after(format, "%ct8[")) {
        factor = std::strtod(std::string(*f).c_str(), nullptr);
    }
    const bool thousands = format.find("%th44") != std::string_view::npos;
    const auto linear = [&](double v) {
        std::string s = units::format_length(v * factor, u);
        return thousands ? with_thousands(std::move(s)) : s;
    };
    std::string s;
    switch (p.kind) {
    case Kind::Length:
    case Kind::Area:
    case Kind::Number:
        s = linear(p.number);
        break;
    case Kind::Angle: {
        double a = std::fmod(p.number, 2.0 * std::numbers::pi);
        s = units::format_angle(a < 0.0 ? a + 2.0 * std::numbers::pi : a, u);
        break;
    }
    case Kind::Point: {
        const int which = number_after(format, "%pt");
        s = which == 1 ? linear(p.point.x) : which == 2 ? linear(p.point.y) : linear(p.point.x) + "," + linear(p.point.y);
        break;
    }
    case Kind::Text:
        s = text_case(p.text, format);
        break;
    }
    if (const auto around = brackets_after(format, "%ps[")) {
        const std::size_t comma = around->find(',');
        s = std::string(around->substr(0, comma)) + s +
            (comma == std::string_view::npos ? std::string() : std::string(around->substr(comma + 1)));
    }
    return s;
}

} // namespace musacad::core::text
