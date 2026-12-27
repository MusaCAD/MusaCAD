// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <span>
#include <string>
#include <string_view>

namespace musacad::core {

/// A sheet of paper: its name and its long and short edges in millimetres.
struct PaperSize {
    std::string name;
    double long_mm = 0.0;
    double short_mm = 0.0;
    friend bool operator==(const PaperSize&, const PaperSize&) = default;
};

/// The standard sheets, in the order the Plot window lists them: ISO A, ANSI, ARCH, ISO B.
[[nodiscard]] std::span<const PaperSize> standard_papers();

/// The sheet `name` means among `papers`, null when there is none. The case does not matter,
/// and the short form does as well: "A4", "ISO A4", "Letter", "ARCH D".
[[nodiscard]] const PaperSize* find_paper(std::string_view name, std::span<const PaperSize> papers);

} // namespace musacad::core
