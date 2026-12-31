// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/render/prompt_tip.hpp"

#include <algorithm>

namespace musacad::render {

namespace {

bool continuation(unsigned char c) {
    return (c & 0xC0U) == 0x80U;
}

/// The text cut into pieces that end after a space or a "/".
std::vector<std::string> pieces_of(const std::string& text) {
    std::vector<std::string> out;
    std::string piece;
    for (const char c : text) {
        piece += c;
        if (c == ' ' || c == '/') {
            out.push_back(std::move(piece));
            piece.clear();
        }
    }
    if (!piece.empty()) {
        out.push_back(std::move(piece));
    }
    return out;
}

std::string trimmed_end(std::string s) {
    while (!s.empty() && s.back() == ' ') {
        s.pop_back();
    }
    return s;
}

/// Drops the last character (a whole UTF-8 one).
void drop_last_char(std::string& s) {
    while (!s.empty() && continuation(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    if (!s.empty()) {
        s.pop_back();
    }
}

} // namespace

WrappedPrompt wrap_prompt(const std::string& text, double max_width, std::size_t max_lines, const TextAdvance& advance) {
    WrappedPrompt out;
    std::string line;
    const auto flush = [&] {
        std::string t = trimmed_end(std::move(line));
        line.clear();
        if (!t.empty()) {
            out.lines.push_back(std::move(t));
        }
    };
    for (std::string piece : pieces_of(text)) {
        if (advance(trimmed_end(line + piece)) <= max_width) {
            line += piece;
            continue;
        }
        flush();
        // A piece wider than a line alone is cut where the line is full.
        while (advance(trimmed_end(piece)) > max_width && piece.size() > 1) {
            std::string head;
            std::size_t i = 0;
            while (i < piece.size()) {
                std::size_t n = 1;
                while (i + n < piece.size() && continuation(static_cast<unsigned char>(piece[i + n]))) {
                    ++n;
                }
                if (!head.empty() && advance(head + piece.substr(i, n)) > max_width) {
                    break;
                }
                head += piece.substr(i, n);
                i += n;
            }
            out.lines.push_back(head);
            piece.erase(0, i);
        }
        line = std::move(piece);
    }
    flush();
    if (max_lines > 0 && out.lines.size() > max_lines) {
        out.cut = true;
        out.lines.resize(max_lines);
        std::string& last = out.lines.back();
        while (!last.empty() && advance(last + "…") > max_width) {
            drop_last_char(last);
            last = trimmed_end(std::move(last));
        }
        last += "…";
    }
    return out;
}

TipPlacement place_tip(core::Vec2 cursor, core::Vec2 size, core::Vec2 area, double dx, double dy, double margin) {
    TipPlacement p;
    p.x = std::clamp(cursor.x + dx, margin, std::max(margin, area.x - size.x - margin));
    const double below = cursor.y + dy;
    if (below + size.y + margin <= area.y) {
        p.y = below;
        return p;
    }
    const double above = cursor.y - dy - size.y;
    if (above >= margin) {
        p.y = above;
        p.above = true;
        return p;
    }
    p.y = std::max(margin, area.y - size.y - margin);
    return p;
}

} // namespace musacad::render
