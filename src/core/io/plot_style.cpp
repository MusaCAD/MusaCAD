// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/io/plot_style.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>

#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/inflate.hpp"
#include "musacad/core/text/parse_double.hpp"

// A plot style file is a line of text, "pmzlibcodec", three little-endian numbers (a checksum
// of the packed bytes, the text's length and the packed length) and the text packed by zlib.
// The text is `name=value` lines and `name{ ... }` blocks; a string starts with a quote that
// has no closing one.

namespace musacad::core::io {

namespace {

constexpr std::array<double, 27> kLineweights = {0.00, 0.05, 0.09, 0.10, 0.13, 0.15, 0.18, 0.20, 0.25,
                                                 0.30, 0.35, 0.40, 0.45, 0.50, 0.53, 0.60, 0.65, 0.70,
                                                 0.80, 0.90, 1.00, 1.06, 1.20, 1.40, 1.58, 2.00, 2.11};
constexpr std::string_view kCodec = "pmzlibcodec";

std::uint32_t adler32(std::string_view bytes) {
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (const char c : bytes) {
        a = (a + static_cast<unsigned char>(c)) % 65521U;
        b = (b + a) % 65521U;
    }
    return b << 16U | a;
}

void put_le(std::string& out, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) {
        out += static_cast<char>(v >> (8U * i) & 0xFFU);
    }
}

double number(std::string_view text, double otherwise) {
    double v = otherwise;
    const ParsedDouble r = parse_double(text.data(), text.data() + text.size(), v);
    return r.ok && r.ptr != text.data() && std::isfinite(v) ? v : otherwise;
}

int integer(std::string_view text, int otherwise) {
    int v = otherwise;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    return ec == std::errc{} && end != text.data() ? v : otherwise;
}

std::string_view trimmed(std::string_view s) {
    const std::size_t b = s.find_first_not_of(" \t\r");
    return b == std::string_view::npos ? std::string_view{} : s.substr(b, s.find_last_not_of(" \t\r") - b + 1);
}

std::string color_name(std::size_t index) {
    return "Color_" + std::to_string(index + 1);
}

std::string fixed(double v, int digits) {
    // By way of a whole number: macOS before 13.3 has no to_chars for a double, and printf
    // writes the user's decimal comma.
    double one = 1.0;
    for (int i = 0; i < digits; ++i) {
        one *= 10.0;
    }
    const double steps = std::round(v * one);
    if (!(std::abs(steps) < 1e15)) {
        return "0";
    }
    std::string s = std::to_string(static_cast<long long>(std::abs(steps)));
    if (digits > 0) {
        if (s.size() <= static_cast<std::size_t>(digits)) {
            s.insert(0, static_cast<std::size_t>(digits) + 1 - s.size(), '0');
        }
        s.insert(s.size() - static_cast<std::size_t>(digits), 1, '.');
    }
    return steps < 0.0 ? '-' + s : s;
}

// A string as its line has it: no line breaks, which would end it.
std::string line_text(std::string s) {
    std::replace_if(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 32; }, ' ');
    return s;
}

} // namespace

PlotStyleTable PlotStyleTable::as_drawn() {
    PlotStyleTable t;
    t.styles.resize(255);
    for (std::size_t i = 0; i < t.styles.size(); ++i) {
        t.styles[i].name = color_name(i);
    }
    return t;
}

const PlotStyle* PlotStyleTable::for_color(Rgb color) const {
    if (named) {
        return nullptr;
    }
    static const std::map<std::uint32_t, std::size_t> kIndex = [] {
        std::map<std::uint32_t, std::size_t> m;
        for (std::size_t i = 0; i < 255; ++i) { // the first of two equal colours: 1 to 7 before the rest
            const Rgb c = dxf_aci_to_rgb(static_cast<long>(i + 1));
            m.emplace(static_cast<std::uint32_t>(c.r) << 16U | static_cast<std::uint32_t>(c.g) << 8U | c.b, i);
        }
        return m;
    }();
    const auto it = kIndex.find(static_cast<std::uint32_t>(color.r) << 16U | static_cast<std::uint32_t>(color.g) << 8U | color.b);
    return it == kIndex.end() || it->second >= styles.size() ? nullptr : &styles[it->second];
}

Rgb plot_style_color(const PlotStyle& style, Rgb object) {
    Rgb c = style.color.value_or(object);
    if (style.grayscale) {
        const double y = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
        const auto g = static_cast<std::uint8_t>(std::clamp(std::lround(y), 0L, 255L));
        c = {g, g, g};
    }
    const int screen = std::clamp(style.screen, 0, 100);
    const auto lighter = [screen](std::uint8_t v) { return static_cast<std::uint8_t>(255 - (255 - v) * screen / 100); };
    return {lighter(c.r), lighter(c.g), lighter(c.b)};
}

const std::vector<StandardPlotStyles>& standard_plot_styles() {
    static const std::vector<StandardPlotStyles> kTables = [] {
        const auto made = [](const char* description, auto&& change) {
            PlotStyleTable t = PlotStyleTable::as_drawn();
            t.description = description;
            for (PlotStyle& s : t.styles) {
                change(s);
            }
            return t;
        };
        std::vector<StandardPlotStyles> all;
        all.push_back({"acad.ctb", made("", [](PlotStyle&) {})});
        all.push_back({"monochrome.ctb", made("All colors black", [](PlotStyle& s) { s.color = Rgb{0, 0, 0}; })});
        all.push_back({"grayscale.ctb", made("Colors as shades of gray", [](PlotStyle& s) { s.grayscale = true; })});
        all.push_back({"Screening 25%.ctb", made("25% of the ink for all colors", [](PlotStyle& s) { s.screen = 25; })});
        all.push_back({"Screening 50%.ctb", made("50% of the ink for all colors", [](PlotStyle& s) { s.screen = 50; })});
        all.push_back({"Screening 75%.ctb", made("75% of the ink for all colors", [](PlotStyle& s) { s.screen = 75; })});
        return all;
    }();
    return kTables;
}

bool parse_plot_styles(std::string_view bytes, PlotStyleTable& out, std::string& error) {
    error = "This is not a plot style table (.ctb or .stb).";
    const std::size_t codec = bytes.substr(0, 256).find(kCodec);
    if (!bytes.starts_with("PIAFILEVERSION") || codec == std::string_view::npos) {
        return false;
    }
    const std::size_t head = codec + kCodec.size();
    // The three numbers (some programs write them 8 bytes long), zlib's two header bytes, and
    // its checksum at the end.
    if (bytes.size() < head + 24 + 6) {
        return false;
    }
    const auto packed_at = [&](std::size_t at) {
        return (bytes[at] & 0x0F) == 8 && (static_cast<unsigned char>(bytes[at]) * 256U + static_cast<unsigned char>(bytes[at + 1])) % 31U == 0;
    };
    const std::size_t start = head + (packed_at(head + 12) ? 12 : 24);
    std::string text;
    if (!packed_at(start) || !inflate(bytes.substr(start + 2), text)) {
        error = "The plot style table is damaged.";
        return false;
    }

    PlotStyleTable t;
    std::vector<double> weights(kLineweights.begin(), kLineweights.end());
    std::map<int, PlotStyle> styles;
    std::map<int, int> weight_of; // each style's place in the lineweight table, which comes last
    std::vector<std::string> open;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t nl = std::min(text.find('\n', at), text.size());
        const std::string_view raw = std::string_view(text).substr(at, nl - at);
        at = nl + 1;
        const std::string_view line = trimmed(raw);
        if (line.empty() || line.front() == '\0') {
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            if (line.back() == '{') {
                open.emplace_back(trimmed(line.substr(0, line.size() - 1)));
            } else if (line.back() == '}' && !open.empty()) {
                open.pop_back();
            }
            continue;
        }
        const std::string_view key = trimmed(line.substr(0, eq));
        std::string_view value = line.substr(eq + 1);
        if (value.starts_with('"')) {
            value.remove_prefix(1);
        }
        const bool yes = value == "TRUE";
        if (open.empty()) {
            if (key == "description") {
                t.description = value;
            } else if (key == "aci_table_available") {
                t.named = !yes;
            } else if (key == "scale_factor") {
                t.scale_factor = number(value, 1.0);
            } else if (key == "apply_factor") {
                t.apply_factor = yes;
            } else if (key == "custom_lineweight_display_units") {
                t.inches = integer(value, 0) == 1;
            }
        } else if (open[0] == "custom_lineweight_table") {
            const int i = integer(key, -1);
            if (i >= 0 && i < 1000) {
                if (weights.size() <= static_cast<std::size_t>(i)) {
                    weights.resize(static_cast<std::size_t>(i) + 1, 0.0);
                }
                weights[static_cast<std::size_t>(i)] = std::clamp(number(value, 0.0), 0.0, 100.0);
            }
        } else if (open[0] == "plot_style" && open.size() == 2) {
            const int i = integer(open[1], -1);
            if (i < 0 || i > 9999) {
                continue;
            }
            PlotStyle& s = styles[i];
            const auto color_of = [](int packed) -> std::optional<Rgb> {
                const auto v = static_cast<std::uint32_t>(packed);
                if (packed == -1 || v == 0xC3FFFFFFU) {
                    return std::nullopt;
                }
                if (v >> 24U == 0xC3U) {
                    return dxf_aci_to_rgb(static_cast<long>(v & 0xFFU));
                }
                return Rgb{static_cast<std::uint8_t>(v >> 16U), static_cast<std::uint8_t>(v >> 8U), static_cast<std::uint8_t>(v)};
            };
            if (key == "name") {
                s.name = value;
            } else if (key == "description") {
                s.description = value;
            } else if (key == "color") {
                s.color = color_of(integer(value, -1));
            } else if (key == "mode_color") { // the colour itself, where `color` may be an index
                if (s.color) {
                    s.color = color_of(integer(value, -1));
                }
            } else if (key == "color_policy") {
                const int bits = integer(value, 1);
                s.dithering = (bits & 1) != 0;
                s.grayscale = (bits & 2) != 0;
            } else if (key == "physical_pen_number") {
                s.pen = integer(value, 0);
            } else if (key == "virtual_pen_number") {
                s.virtual_pen = integer(value, 0);
            } else if (key == "screen") {
                s.screen = std::clamp(integer(value, 100), 0, 100);
            } else if (key == "linepattern_size") {
                s.pattern_size = number(value, 0.5);
            } else if (key == "linetype") {
                s.linetype = integer(value, PlotStyle::kObjectLinetype);
            } else if (key == "adaptive_linetype") {
                s.adaptive = yes;
            } else if (key == "lineweight") {
                weight_of[i] = integer(value, 0);
            } else if (key == "fill_style") {
                s.fill_style = integer(value, PlotStyle::kObjectFill);
            } else if (key == "end_style") {
                s.end_style = integer(value, PlotStyle::kObjectEnd);
            } else if (key == "join_style") {
                s.join_style = integer(value, PlotStyle::kObjectJoin);
            }
        }
    }
    if (styles.empty()) {
        error = "The plot style table is damaged.";
        return false;
    }
    for (const auto& [i, w] : weight_of) {
        if (w > 0 && static_cast<std::size_t>(w) < weights.size()) {
            styles[i].lineweight = weights[static_cast<std::size_t>(w)];
        }
    }
    if (t.named) {
        for (auto& [i, s] : styles) {
            t.styles.push_back(std::move(s));
        }
    } else {
        t.styles = PlotStyleTable::as_drawn().styles;
        for (auto& [i, s] : styles) {
            if (i < 255) {
                t.styles[static_cast<std::size_t>(i)] = std::move(s);
            }
        }
    }
    out = std::move(t);
    error.clear();
    return true;
}

std::string write_plot_styles(const PlotStyleTable& table) {
    std::vector<double> weights(kLineweights.begin(), kLineweights.end());
    const auto weight_index = [&weights](double mm) -> std::size_t {
        if (!(mm > 0.0)) {
            return 0;
        }
        for (std::size_t i = 1; i < weights.size(); ++i) {
            if (std::abs(weights[i] - mm) < 0.0005) {
                return i;
            }
        }
        weights.push_back(mm);
        return weights.size() - 1;
    };
    const auto truth = [](bool b) { return b ? "TRUE" : "FALSE"; };
    std::string s = "description=\"" + line_text(table.description) + "\n";
    s += std::string("aci_table_available=") + truth(!table.named) + "\n";
    s += "scale_factor=" + fixed(table.scale_factor, 1) + "\n";
    s += std::string("apply_factor=") + truth(table.apply_factor) + "\n";
    s += std::string("custom_lineweight_display_units=") + (table.inches ? "1" : "0") + "\n";
    if (!table.named) {
        s += "aci_table{\n";
        for (std::size_t i = 0; i < table.styles.size(); ++i) {
            s += " " + std::to_string(i) + "=\"" + color_name(i) + "\n";
        }
        s += "}\n";
    }
    s += "plot_style{\n";
    for (std::size_t i = 0; i < table.styles.size(); ++i) {
        const PlotStyle& p = table.styles[i];
        const std::string name = line_text(p.name.empty() ? color_name(i) : p.name);
        s += " " + std::to_string(i) + "{\n";
        s += "  name=\"" + name + "\n  localized_name=\"" + name + "\n  description=\"" + line_text(p.description) + "\n";
        if (p.color) {
            const std::uint32_t v = 0xC2000000U | static_cast<std::uint32_t>(p.color->r) << 16U |
                                    static_cast<std::uint32_t>(p.color->g) << 8U | p.color->b;
            const std::string packed = std::to_string(static_cast<std::int32_t>(v));
            s += "  color=" + packed + "\n  mode_color=" + packed + "\n";
        } else {
            s += "  color=-1\n";
        }
        s += "  color_policy=" + std::to_string((p.dithering ? 1 : 0) | (p.grayscale ? 2 : 0) | (table.named ? 4 : 0)) + "\n";
        s += "  physical_pen_number=" + std::to_string(p.pen) + "\n  virtual_pen_number=" + std::to_string(p.virtual_pen) + "\n";
        s += "  screen=" + std::to_string(p.screen) + "\n  linepattern_size=" + fixed(p.pattern_size, 6) + "\n";
        s += "  linetype=" + std::to_string(p.linetype) + "\n  adaptive_linetype=" + truth(p.adaptive) + "\n";
        s += "  lineweight=" + std::to_string(weight_index(p.lineweight)) + "\n  fill_style=" + std::to_string(p.fill_style) + "\n";
        s += "  end_style=" + std::to_string(p.end_style) + "\n  join_style=" + std::to_string(p.join_style) + "\n }\n";
    }
    s += "}\ncustom_lineweight_table{\n";
    for (std::size_t i = 0; i < weights.size(); ++i) {
        s += " " + std::to_string(i) + "=" + fixed(weights[i], 6) + "\n";
    }
    s += "}\n";
    s += '\0';

    // zlib's stream with the text in stored blocks: any reader of zlib takes it.
    std::string packed("\x78\x01", 2);
    for (std::size_t at = 0; at < s.size();) {
        const std::size_t n = std::min<std::size_t>(s.size() - at, 65535);
        packed += static_cast<char>(at + n == s.size() ? 1 : 0);
        for (const std::size_t v : {n, ~n}) {
            packed += static_cast<char>(v & 0xFFU);
            packed += static_cast<char>(v >> 8U & 0xFFU);
        }
        packed.append(s, at, n);
        at += n;
    }
    const std::uint32_t sum = adler32(s);
    for (int shift = 24; shift >= 0; shift -= 8) {
        packed += static_cast<char>(sum >> static_cast<unsigned>(shift) & 0xFFU);
    }
    std::string out = std::string("PIAFILEVERSION_2.0,") + (table.named ? "STBVER1" : "CTBVER1") + ",compress\r\n" + std::string(kCodec);
    put_le(out, adler32(packed));
    put_le(out, static_cast<std::uint32_t>(s.size()));
    put_le(out, static_cast<std::uint32_t>(packed.size()));
    return out + packed;
}

} // namespace musacad::core::io
