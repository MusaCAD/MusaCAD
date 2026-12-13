// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <string>
#include <string_view>
#include <vector>
#include "musacad/core/io/io_result.hpp"

namespace musacad::core::io {
using CsvRows = std::vector<std::vector<std::string>>;

/// Read comma-separated cells, including quoted line breaks and empty rows.
/// A leading UTF-8 BOM is ignored. Malformed input leaves rows unchanged.
[[nodiscard]] IoResult parse_csv(std::string_view text, CsvRows& rows);
[[nodiscard]] IoResult load_csv(const std::string& path, CsvRows& rows);
/// Write quoted cells with CRLF row endings; success includes closing the file.
[[nodiscard]] IoResult save_csv(const std::string& path, const CsvRows& rows);
} // namespace musacad::core::io
