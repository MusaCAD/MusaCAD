// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/text/text_frame.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/text/mtext.hpp"
#include "musacad/core/text/stroke_font.hpp"
#include "musacad/core/font_engine.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/text/text_run.hpp"

namespace musacad::core::text {

namespace {
TextFrame from_frame(const JustifyFrame& f, double unit, double oblique, std::uint8_t justify = 0,
                     std::uint8_t gen = 0) {
    TextFrame out;
    out.origin = f.origin;
    out.height = f.height;
    out.rotation = f.rotation;
    out.width_factor = f.width_factor;
    out.oblique = oblique;
    out.advance = unit * f.height;
    out.own_gen = static_cast<std::uint8_t>(gen & (kTextBackward | kTextUpsideDown));
    out.gen = out.own_gen;
    if (two_point(justify)) {
        out.pivot_along = out.width() * 0.5; // between its two points
    } else {
        double along = 0.0;
        double up = 0.0;
        justify_anchor(justify, along, up);
        out.pivot_along = along * out.width();
        out.pivot_up = up * f.height;
    }
    return out;
}
} // namespace

void TextFrame::corners(Vec2 (&out)[4]) const noexcept {
    text_box_corners(advance, height, width_factor, oblique, out);
    if (vertical) {
        out[0] = {0.0, -across * 0.5};
        out[1] = {advance, -across * 0.5};
        out[2] = {advance, across * 0.5};
        out[3] = {0.0, across * 0.5};
    }
    const double cs = std::cos(rotation);
    const double sn = std::sin(rotation);
    const bool fx = !vertical && (gen & kTextBackward) != 0;
    const bool fy = !vertical && (gen & kTextUpsideDown) != 0;
    for (Vec2& c : out) {
        if (fx) {
            c.x = 2.0 * pivot_along - c.x;
        }
        if (fy) {
            c.y = 2.0 * pivot_up - c.y;
        }
        c = {origin.x + c.x * cs - c.y * sn, origin.y + c.x * sn + c.y * cs};
    }
}

void TextFrame::flip(Vec2* pts, std::size_t count) const noexcept {
    const bool fx = (gen & kTextBackward) != 0;
    const bool fy = (gen & kTextUpsideDown) != 0;
    if ((!fx && !fy) || vertical) {
        return;
    }
    const double cs = std::cos(rotation);
    const double sn = std::sin(rotation);
    for (std::size_t i = 0; i < count; ++i) {
        const Vec2 d = pts[i] - origin;
        double lx = d.x * cs + d.y * sn;
        double ly = -d.x * sn + d.y * cs;
        lx = fx ? 2.0 * pivot_along - lx : lx;
        ly = fy ? 2.0 * pivot_up - ly : ly;
        pts[i] = {origin.x + lx * cs - ly * sn, origin.y + lx * sn + ly * cs};
    }
}

TextFrame frame_of(const GeometryStore& store, const TextData& t) {
    const TextStyle& style = store.text_style_of(t);
    // What is measured is what is seen: the control codes expanded.
    const std::string visible = substitute_text(store.string_of(t));
    const double unit = text_advance(store.font_engine(), store.font_name(t.font), visible, 1.0);
    const double factor = style.width_factor * t.width_factor;
    const std::uint8_t style_gen = static_cast<std::uint8_t>((style.backwards ? kTextBackward : 0) |
                                                             (style.upside_down ? kTextUpsideDown : 0));
    if (style.vertical &&
        (store.font_engine() == nullptr || !store.font_engine()->is_outline_font(store.font_name(t.font)))) {
        // Of the justifications only the place along the run means anything here, as in AutoCAD.
        double widest = 0.0;
        const std::vector<std::string_view> letters = text_letters(visible);
        for (const std::string_view c : letters) {
            widest = std::max(widest, text_width(c, t.height));
        }
        double along = 0.0;
        double up = 0.0;
        justify_anchor(t.justify, along, up);
        TextFrame out;
        out.vertical = true;
        out.height = t.height;
        out.rotation = t.rotation;
        out.width_factor = factor;
        out.oblique = style.oblique;
        out.across = widest * factor;
        out.advance = letters.empty() ? 0.0
                                      : (static_cast<double>(letters.size() - 1) * kVerticalPitch + 1.0) * t.height;
        out.origin = {t.pos.x - along * out.advance * std::cos(t.rotation),
                      t.pos.y - along * out.advance * std::sin(t.rotation)};
        out.own_gen = static_cast<std::uint8_t>(t.gen & (kTextBackward | kTextUpsideDown));
        out.gen = static_cast<std::uint8_t>(out.own_gen ^ style_gen);
        return out;
    }
    TextFrame out = from_frame(justify_frame(t.justify, t.pos, t.align, t.height, t.rotation, unit, factor), unit,
                               style.oblique, t.justify, t.gen);
    out.gen = static_cast<std::uint8_t>(out.own_gen ^ style_gen);
    return out;
}

TextFrame frame_of(std::string_view content, std::uint8_t justify, Vec2 pos, Vec2 align, double height,
                   double rotation, double width_factor, std::uint8_t gen) {
    const double unit = text_width(substitute_text(content), 1.0);
    return from_frame(justify_frame(justify, pos, align, height, rotation, unit, width_factor), unit, 0.0, justify,
                      gen);
}

} // namespace musacad::core::text
