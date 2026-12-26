// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include "musacad/core/annotation.hpp"

#include <cmath>
#include <cstdio>
#include <variant>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/grips.hpp"

namespace musacad::core {
namespace {

std::string trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return std::string(s);
}

// 2, 0.5, 1/4, 1 1/2; with ' for feet and " for inches (feet count 12). -1: not a length.
double read_length(std::string text) {
    double total = 0.0;
    bool any = false;
    std::size_t i = 0;
    const auto number = [&](double& v) {
        std::size_t used = i;
        while (used < text.size() && ((text[used] >= '0' && text[used] <= '9') || text[used] == '.')) ++used;
        if (used == i) return false;
        try {
            v = std::stod(text.substr(i, used - i));
        } catch (const std::exception&) {
            return false;
        }
        i = used;
        return true;
    };
    while (i < text.size()) {
        if (text[i] == ' ' || text[i] == '-') {
            ++i;
            continue;
        }
        double v = 0.0;
        if (!number(v)) return -1.0;
        if (i < text.size() && text[i] == '/') {
            ++i;
            double under = 0.0;
            if (!number(under) || !(under > 0.0)) return -1.0;
            v /= under;
        }
        if (i < text.size() && text[i] == '\'') {
            v *= 12.0;
            ++i;
        } else if (i < text.size() && text[i] == '"') {
            ++i;
        }
        total += v;
        any = true;
    }
    return any ? total : -1.0;
}

template <class F>
void each_annotative(const GeometryStore& store, F&& f) {
    const auto over = [&](const auto& slots, EntityKind kind) {
        for (std::uint32_t i = 0; i < slots.slot_count(); ++i) {
            if (slots.alive(i) && slots.data()[i].props.annotative() && slots.data()[i].props.space() == 0) {
                f(EntityHandle{i, slots.generations()[i], kind});
            }
        }
    };
    over(store.texts(), EntityKind::Text);
    over(store.mtexts(), EntityKind::MText);
    over(store.dimensions(), EntityKind::Dimension);
    over(store.leaders(), EntityKind::Leader);
    over(store.mleaders(), EntityKind::MLeader);
    over(store.fcfs(), EntityKind::Fcf);
    over(store.datums(), EntityKind::Datum);
    over(store.hatches(), EntityKind::Hatch);
    over(store.inserts(), EntityKind::Insert);
}

} // namespace

const std::vector<AnnotationScale>& annotation_scales() {
    static const std::vector<AnnotationScale> all{
        {"1:1", 1.0},    {"1:2", 2.0},   {"1:4", 4.0},   {"1:5", 5.0},   {"1:8", 8.0},   {"1:10", 10.0},
        {"1:16", 16.0},  {"1:20", 20.0}, {"1:30", 30.0}, {"1:40", 40.0}, {"1:50", 50.0}, {"1:100", 100.0},
        {"1:200", 200.0}, {"2:1", 0.5},  {"4:1", 0.25},  {"8:1", 0.125}, {"10:1", 0.1},  {"100:1", 0.01}};
    return all;
}

std::optional<AnnotationScale> parse_annotation_scale(std::string_view text) {
    const std::string t = trimmed(text);
    const std::size_t at = t.find_first_of(":=");
    if (at == std::string::npos) {
        return std::nullopt;
    }
    const double paper = read_length(trimmed(std::string_view(t).substr(0, at)));
    const double drawing = read_length(trimmed(std::string_view(t).substr(at + 1)));
    if (!(paper > 0.0) || !(drawing > 0.0) || !(drawing / paper < 1e6) || !(paper / drawing < 1e6)) {
        return std::nullopt;
    }
    return AnnotationScale{t, drawing / paper};
}

std::string annotation_scale_name(double factor) {
    for (const AnnotationScale& s : annotation_scales()) {
        if (std::abs(s.factor - factor) < 1e-9 * factor) {
            return s.name;
        }
    }
    char buf[48];
    const double over = 1.0 / factor;
    if (factor < 1.0 && std::abs(over - std::round(over)) < 1e-9 * over) {
        std::snprintf(buf, sizeof buf, "%.10g:1", over);
    } else {
        std::snprintf(buf, sizeof buf, "1:%.10g", factor);
    }
    return buf;
}

bool can_be_annotative(EntityKind kind) noexcept {
    switch (kind) {
    case EntityKind::Text:
    case EntityKind::MText:
    case EntityKind::Dimension:
    case EntityKind::Leader:
    case EntityKind::MLeader:
    case EntityKind::Fcf:
    case EntityKind::Datum:
    case EntityKind::Hatch:
    case EntityKind::Insert:
        return true;
    default:
        return false;
    }
}

bool is_annotative(const Command& object) {
    return std::visit(
        [](const auto& x) {
            if constexpr (requires { x.props->annotative(); }) {
                return x.props.has_value() && x.props->annotative();
            } else {
                return false;
            }
        },
        object);
}

void set_annotative(Command& object, bool on, double factor) {
    std::visit(
        [&](auto& x) {
            if constexpr (requires { x.props->set_annotative(on); }) {
                if (!x.props) {
                    return;
                }
                x.props->set_annotative(on);
                if constexpr (requires { x.overrides.scale; }) {
                    x.overrides.scale = on ? factor : 1.0;
                    x.overrides.set(DimOverrides::kScale, on);
                }
            }
        },
        object);
}

void scale_annotation(Command& object, double ratio) {
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddTextCommand>) {
                if (x.justify == 3 || x.justify == 5) { // Aligned and Fit: about its first point
                    x.align = x.pos + (x.align - x.pos) * ratio;
                }
                x.height *= ratio;
            } else if constexpr (std::is_same_v<T, AddMTextCommand>) {
                x.block.height *= ratio;
                x.block.width *= ratio;
                x.block.column_gutter *= ratio;
                x.block.column_height *= ratio;
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                x.text_height *= ratio;
                x.overrides.scale *= ratio;
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                x.block.height *= ratio;
                x.block.width *= ratio;
                x.overrides.scale *= ratio;
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                x.pattern_scale *= ratio;
            } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                x.scale_x *= ratio;
                x.scale_y *= ratio;
            } else if constexpr (requires { x.overrides.scale; }) {
                x.overrides.scale *= ratio;
                if constexpr (requires { x.text_offset; }) {
                    x.text_offset = x.text_offset * ratio;
                }
            }
        },
        object);
}

bool has_annotative_objects(const GeometryStore& store) {
    bool any = false;
    each_annotative(store, [&](EntityHandle) { any = true; });
    return any;
}

void scale_annotative_objects(GeometryStore& store, double ratio) {
    std::vector<EntityHandle> all;
    each_annotative(store, [&](EntityHandle h) { all.push_back(h); });
    for (const EntityHandle h : all) {
        Command c = capture_entity(store, h);
        const EntityProps props = *store.props(h);
        scale_annotation(c, ratio);
        store.remove(h);
        add_command_to_store(store, c, props);
    }
}

} // namespace musacad::core
