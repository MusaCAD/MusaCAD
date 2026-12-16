// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/table.hpp"

#include <algorithm>
#include <cmath>

#include "musacad/core/text/stroke_font.hpp"
#include "musacad/core/text/text_codes.hpp"

namespace musacad::core {

namespace {

void seg(std::vector<Vec2>& out, Vec2 a, Vec2 b) {
    out.push_back(a);
    out.push_back(b);
}

/// Local (x right, y DOWN from the top-left insertion point) -> world. Rows grow
/// downward because that is how a table is read and how AutoCAD places one.
struct Frame {
    Vec2 origin;
    double cs;
    double sn;
    [[nodiscard]] Vec2 to_world(double x, double y) const {
        return {origin.x + x * cs + y * sn, origin.y + x * sn - y * cs};
    }
};

/// The text height a row is drawn at: title row, header row, then data rows.
double row_text_height(const TableData& t, const TableStyle& s, std::uint16_t row) {
    if (t.has_title && row == 0) {
        return s.title_height;
    }
    const std::uint16_t header_row = t.has_title ? 1 : 0;
    if (t.has_header && row == header_row) {
        return s.header_height;
    }
    return s.data_height;
}

/// The cell's visible text split at its line breaks (CR, LF or CRLF); always one line at least.
std::vector<std::string_view> split_cell_lines(std::string_view vis) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    for (std::size_t k = 0; k < vis.size(); ++k) {
        if (vis[k] != '\r' && vis[k] != '\n') continue;
        lines.push_back(vis.substr(start, k - start));
        if (vis[k] == '\r' && k + 1 < vis.size() && vis[k + 1] == '\n') ++k;
        start = k + 1;
    }
    lines.push_back(vis.substr(start));
    return lines;
}

/// Line pitch of cell text, as a multiple of its height.
constexpr double kCellLinePitch = 1.2;

/// The height `lines` lines of cell text take, from the first cap top to the last baseline.
double cell_text_height(std::size_t lines, double h) {
    return h + static_cast<double>(std::max<std::size_t>(lines, 1) - 1) * kCellLinePitch * h;
}

} // namespace

std::vector<double> table_fitted_row_heights(const TableData& t, const std::vector<TableCellView>& cells,
                                             std::span<const double> row_heights, const TableStyle& style) {
    std::vector<double> out;
    out.reserve(row_heights.size());
    for (const double v : row_heights) {
        out.push_back(std::max(v, 0.0));
    }
    const std::size_t rows = t.rows;
    const std::size_t cols = t.cols;
    if (rows == 0 || cols == 0 || out.size() < rows || cells.size() < rows * cols) {
        return out;
    }
    // Single-row cells first, so a merged cell only adds what the rows it spans still lack.
    for (const bool merged : {false, true}) {
        for (std::size_t r = 0; r < rows; ++r) {
            for (std::size_t c = 0; c < cols; ++c) {
                const TableCellView& cv = cells[r * cols + c];
                if (cv.span_cols == 0) {
                    continue;
                }
                const std::size_t r1 = std::min(rows, r + std::max<std::size_t>(cv.span_rows, 1));
                if ((r1 - r > 1) != merged) {
                    continue;
                }
                const double h = row_text_height(t, style, static_cast<std::uint16_t>(r));
                const std::string vis = text::substitute_text(cv.text);
                const double need = cell_text_height(split_cell_lines(vis).size(), h) + 2.0 * style.margin * h;
                double have = 0.0;
                for (std::size_t k = r; k < r1; ++k) {
                    have += out[k];
                }
                if (need > have + 1e-9) {
                    out[r1 - 1] += need - have;
                }
            }
        }
    }
    return out;
}

std::string TableTextLine::text_source() const {
    std::string out;
    constexpr char hex[] = "0123456789ABCDEF";
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto ch = static_cast<unsigned char>(text[i]);
        unsigned cp = ch;
        std::size_t length = 1;
        if (ch >= 0xC2 && ch <= 0xDF) length = 2;
        else if (ch >= 0xE0 && ch <= 0xEF) length = 3;
        bool valid = i + length <= text.size();
        if (length > 1 && valid) {
            cp = ch & (length == 2 ? 0x1Fu : 0x0Fu);
            for (std::size_t k = 1; k < length; ++k) {
                const auto next = static_cast<unsigned char>(text[i + k]);
                valid = valid && (next & 0xC0u) == 0x80u;
                cp = (cp << 6u) | (next & 0x3Fu);
            }
            valid = valid && cp >= (length == 2 ? 0x80u : 0x800u) && !(cp >= 0xD800u && cp <= 0xDFFFu);
        }
        if (ch == '%' || ch == '\\' || (length > 1 && valid)) {
            // BMP symbols use the Unicode escape understood by legacy DXF readers.
            out += "\\U+";
            for (int shift = 12; shift >= 0; shift -= 4) out += hex[(cp >> shift) & 0xFu];
            i += length - 1;
        } else {
            out += static_cast<char>(ch);
        }
    }
    return out;
}

EntityProps table_component_props(EntityProps props, const TableStyle& style, bool is_text) {
    const ElementColor& color = is_text ? style.text_color : style.line_color;
    if (!color.by_layer) {
        props.set_color_by_layer(false);
        props.color = color.color;
    }
    props.set_lineweight_by_layer(false);
    props.lineweight = style.lineweight;
    props.set_linetype_by_layer(false);
    props.linetype = Linetype::Continuous;
    return props;
}

TableGeometry compute_table_geometry(const TableData& t, const std::vector<TableCellView>& cells,
                                     std::span<const double> col_widths,
                                     std::span<const double> row_heights, const TableStyle& style,
                                     Rgb base_color) {
    TableGeometry g;
    g.lineweight = style.lineweight;
    g.line_color = style.line_color.resolve(base_color);
    g.text_color = style.text_color.resolve(base_color);
    g.rotation = t.rotation;

    const std::size_t rows = t.rows;
    const std::size_t cols = t.cols;
    if (rows == 0 || cols == 0 || col_widths.size() < cols || row_heights.size() < rows ||
        cells.size() < rows * cols) {
        return g; // a malformed table draws nothing rather than a stray box
    }

    // Cumulative edges, so a cell's rectangle and the grid lines come from one place.
    std::vector<double> x(cols + 1, 0.0);
    for (std::size_t c = 0; c < cols; ++c) {
        x[c + 1] = x[c] + std::max(col_widths[c], 0.0);
    }
    // Rows grow to fit their text (#162); the stored heights are a minimum.
    const std::vector<double> fitted = table_fitted_row_heights(t, cells, row_heights, style);
    std::vector<double> y(rows + 1, 0.0);
    for (std::size_t r = 0; r < rows; ++r) {
        y[r + 1] = y[r] + fitted[r];
    }
    g.width = x[cols];
    g.height = y[rows];

    const double cs = std::cos(t.rotation);
    const double sn = std::sin(t.rotation);
    const Frame fr{t.pos, cs, sn};

    // Outer border.
    const Vec2 tl = fr.to_world(0.0, 0.0);
    const Vec2 tr = fr.to_world(g.width, 0.0);
    const Vec2 br = fr.to_world(g.width, g.height);
    const Vec2 bl = fr.to_world(0.0, g.height);
    seg(g.lines, tl, tr);
    seg(g.lines, tr, br);
    seg(g.lines, br, bl);
    seg(g.lines, bl, tl);

    const auto cell = [&](std::size_t r, std::size_t c) -> const TableCellView& {
        return cells[r * cols + c];
    };

    // Interior grid. A merged cell suppresses only the edges INSIDE its span, so a merge
    // reads as one box while every other boundary keeps its line -- drawing the full grid
    // and then erasing would be the other way round, and would fight the fill order.
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            const TableCellView& cv = cell(r, c);
            if (cv.span_cols == 0) {
                continue; // covered by a merge: its edges belong to the spanning cell
            }
            const std::size_t c1 = std::min(cols, c + std::max<std::size_t>(cv.span_cols, 1));
            const std::size_t r1 = std::min(rows, r + std::max<std::size_t>(cv.span_rows, 1));
            // Right edge (unless it is the outer border, already drawn).
            if (c1 < cols) {
                seg(g.lines, fr.to_world(x[c1], y[r]), fr.to_world(x[c1], y[r1]));
            }
            // Bottom edge.
            if (r1 < rows) {
                seg(g.lines, fr.to_world(x[c], y[r1]), fr.to_world(x[c1], y[r1]));
            }

            // The cell rectangle + its text.
            const double h = row_text_height(t, style, static_cast<std::uint16_t>(r));
            const double pad = style.margin * h;
            g.cell_quads.push_back({fr.to_world(x[c], y[r1]), fr.to_world(x[c1], y[r1]),
                                    fr.to_world(x[c1], y[r]), fr.to_world(x[c], y[r])});
            g.cell_index.push_back(static_cast<std::uint32_t>(r * cols + c));

            // Expand control codes ONCE, here, so the measured width and the drawn glyphs
            // are the same string and the entity keeps its raw cells.
            std::string vis = text::substitute_text(cv.text);
            const std::vector<std::string_view> lines = split_cell_lines(vis);
            const double advance = kCellLinePitch * h;
            const double text_height = cell_text_height(lines.size(), h);
            const double first_baseline = y[r] + ((y[r1] - y[r]) - text_height) * 0.5 + h;
            for (std::size_t k = 0; k < lines.size(); ++k) {
                const double tw = text::text_width(lines[k], h);
                const double avail = x[c1] - x[c];
                double tx = x[c] + pad;
                switch (static_cast<CellAlign>(cv.align)) {
                case CellAlign::Center: tx = x[c] + (avail - tw) * 0.5; break;
                case CellAlign::Right: tx = x[c1] - pad - tw; break;
                case CellAlign::Left: break;
                }
                const Vec2 pos = fr.to_world(tx, first_baseline + static_cast<double>(k) * advance);
                if (k == 0) g.text_pos.push_back(pos);
                g.text_lines.push_back({std::string(lines[k]), pos, h});
            }
            g.text_height.push_back(h);
            g.cell_text.push_back(std::move(vis));
        }
    }
    return g;
}

int table_cell_at(const TableGeometry& g, Vec2 p) {
    for (std::size_t i = 0; i < g.cell_quads.size(); ++i) {
        const std::array<Vec2, 4>& q = g.cell_quads[i];
        bool pos = false;
        bool neg = false;
        for (int k = 0; k < 4; ++k) {
            const Vec2 e =
                q[static_cast<std::size_t>((k + 1) % 4)] - q[static_cast<std::size_t>(k)];
            const Vec2 r = p - q[static_cast<std::size_t>(k)];
            const double cr = e.x * r.y - e.y * r.x;
            pos = pos || cr > 1e-12;
            neg = neg || cr < -1e-12;
        }
        if (!(pos && neg)) {
            return static_cast<int>(g.cell_index[i]);
        }
    }
    return -1;
}

} // namespace musacad::core
