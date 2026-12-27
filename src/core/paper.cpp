// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/paper.hpp"

#include <array>
#include <cctype>

namespace musacad::core {

namespace {

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return r;
}

} // namespace

std::span<const PaperSize> standard_papers() {
    static const std::array<PaperSize, 21> papers{{
        {"ISO A4", 297.0, 210.0},
        {"ISO A3", 420.0, 297.0},
        {"ISO A2", 594.0, 420.0},
        {"ISO A1", 841.0, 594.0},
        {"ISO A0", 1189.0, 841.0},
        {"ISO A5", 210.0, 148.0},
        {"ANSI A (Letter)", 279.4, 215.9},
        {"ANSI B (Tabloid)", 431.8, 279.4},
        {"ANSI C", 558.8, 431.8},
        {"ANSI D", 863.6, 558.8},
        {"ANSI E", 1117.6, 863.6},
        {"US Legal", 355.6, 215.9},
        {"ARCH A", 304.8, 228.6},
        {"ARCH B", 457.2, 304.8},
        {"ARCH C", 609.6, 457.2},
        {"ARCH D", 914.4, 609.6},
        {"ARCH E", 1219.2, 914.4},
        {"ARCH E1", 1066.8, 762.0},
        {"ISO B1", 1000.0, 707.0},
        {"ISO B2", 707.0, 500.0},
        {"ISO B3", 500.0, 353.0},
    }};
    return papers;
}

const PaperSize* find_paper(std::string_view name, std::span<const PaperSize> papers) {
    const std::string want = lower(name);
    if (want.empty()) {
        return nullptr;
    }
    for (const PaperSize& p : papers) {
        if (lower(p.name) == want) {
            return &p;
        }
    }
    for (const PaperSize& p : papers) {
        // The short forms people type: the end of an ISO name ("a4"), the name in brackets of
        // an ANSI one ("letter"), and that one without its brackets ("ansi a").
        const std::string full = lower(p.name);
        const std::size_t open = full.find(" (");
        if (open != std::string::npos) {
            if (full.substr(0, open) == want || full.substr(open + 2, full.size() - open - 3) == want) {
                return &p;
            }
        } else if (full.starts_with("iso ") || full.starts_with("us ")) {
            if (full.substr(full.rfind(' ') + 1) == want) {
                return &p;
            }
        }
    }
    return nullptr;
}

} // namespace musacad::core
