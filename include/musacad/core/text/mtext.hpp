// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/core/math/math.hpp"
#include "musacad/core/mtext_block.hpp"
#include "musacad/core/properties.hpp"

namespace musacad::core {
class IFontEngine;
}

namespace musacad::core::text {

/// The computed layout of a paragraph (MTEXT / QLEADER label): the world-space glyph
/// geometry and the block's axis-aligned bounding box (for pick, bounds, and the width
/// grip). The stroke font fills `segments` (line pairs); an outline (TTF) font fills
/// `fills` (triangles). Computed entirely from the MTextBlock + content -- nothing baked.
/// One laid-out line: its text and where its baseline starts (world), left-justified
/// at the block's rotation. What EXPLODE turns into a TEXT entity per line.
struct MTextLine {
    std::string text;
    Vec2 origin{};
    double width = 0.0;  ///< along the baseline, as drawn
    double height = 0.0; ///< its tallest capitals
};

/// A run of the text in a colour of its own (an MTEXT format code, \C or \c): the range
/// of `segments` and of `fills` its glyphs (and its underline) take.
struct MTextColorSpan {
    std::size_t seg_begin = 0;
    std::size_t seg_end = 0;
    std::size_t fill_begin = 0;
    std::size_t fill_end = 0;
    Rgb color{};
};

struct MTextLayout {
    std::vector<Vec2> segments; ///< 2 Vec2 per glyph stroke (stroke font)
    std::vector<Vec2> fills;    ///< 3 Vec2 per glyph triangle (outline font)
    Vec2 min{};                 ///< block AABB (world)
    Vec2 max{};
    double box_w = 0.0;         ///< the text box in its own frame: the wrap width, else the longest line
    double box_h = 0.0;         ///< cap top of the first line to the baseline of the last
    int line_count = 0;
    std::vector<MTextLine> lines; ///< per line, in reading order
    std::vector<MTextColorSpan> colors; ///< in order; what no span covers takes the text's colour
};

/// Whether `content` carries AutoCAD's MTEXT format codes (\H, \C, \f, \L, \S, \P ...);
/// one that does not is laid out as plain text, its braces and all.
[[nodiscard]] bool has_mtext_codes(std::string_view content);

/// The text `content` shows: its format codes taken out, paragraphs as '\n', a stack as
/// "top/bottom". The %% codes and \U+ escapes stay as they are (they expand when drawn).
/// Content has_mtext_codes does not take for formatted comes back as it is, unless
/// `all_codes` (then \~, \\, \{ \}, { } and lone toggles are read as codes too).
[[nodiscard]] std::string mtext_plain(std::string_view content, bool all_codes = false);

/// Lays out `content` within `block`: splits on '\n', word-wraps each paragraph to
/// `block.width` (0 = no wrap), stacks lines by `line_spacing`, anchors by `attach`
/// (TL..BR), applies `rotation`. The ONE layout path (snapshot, bounds, placement
/// preview, grips). When `fonts` resolves `font_name` to an outline face, wrapping/metrics
/// use the face's advances and glyphs go to `fills`; otherwise the stroke font is used and
/// glyphs go to `segments`. A null engine / unknown name => stroke font.
[[nodiscard]] MTextLayout layout_mtext(const MTextBlock& block, std::string_view content,
                                       const IFontEngine* fonts = nullptr,
                                       std::string_view font_name = {});

/// Gives `block` the attachment `attach` with its box left where it is: the insertion point
/// goes to the new attachment's place on the box and the lines line up inside it, as
/// AutoCAD justifies existing MTEXT. `layout` is the block's layout before the change.
void reattach_in_box(MTextBlock& block, std::uint8_t attach, const MTextLayout& layout);

/// The columns of a text in columns, each as a text of its own that looks the same: for
/// formats without them. Every text and what joins it to the next, one after the other, are
/// the whole content.
struct MTextColumn {
    MTextBlock block;
    std::string content; ///< in MTEXT's codes: \\ for a backslash, \P between paragraphs
    std::string next;    ///< " ", "\P" or "\N"; "" after the last
};
[[nodiscard]] std::vector<MTextColumn> mtext_columns(const MTextBlock& block, std::string_view content,
                                                     const IFontEngine* fonts = nullptr, std::string_view font_name = {});

/// The corners of the block's background mask around `layout`, in order round it.
[[nodiscard]] std::array<Vec2, 4> mtext_mask(const MTextBlock& block, const MTextLayout& layout);

/// The paragraph settings a \p code gives (\pi-2,l2,t2;): what it does not name stays as it
/// was, and `*` puts the usual back. In text heights.
struct ParagraphStyle {
    double first = 0.0;       ///< the first line's indent, from the left one
    double left = 0.0;
    double right = 0.0;
    char align = 0;           ///< l, c, r, j or d; 0 as the text's justification has it
    double line_spacing = 0.0; ///< a multiple for its lines; 0 the text's own
    std::vector<double> tabs{};
    friend bool operator==(const ParagraphStyle&, const ParagraphStyle&) = default;
};
void read_paragraph_code(std::string_view argument, ParagraphStyle& style);

/// World advance width of single-line `text` at cap `height` in the named font: the
/// outline face's advance when `fonts` resolves `font_name`, else the stroke-font width.
/// The ONE width metric shared by single-line bounds and pick (no fork with rendering).
[[nodiscard]] double text_advance(const IFontEngine* fonts, std::string_view font_name,
                                  std::string_view text, double height);

} // namespace musacad::core::text
