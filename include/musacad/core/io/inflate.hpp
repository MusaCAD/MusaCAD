// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>

namespace musacad::core::io {

/// Unpacks a DEFLATE stream (RFC 1951: what a zip entry and, after its two header bytes, a
/// zlib stream hold); bytes after its last block are left alone. False when it is damaged.
[[nodiscard]] bool inflate(std::string_view in, std::string& out);

} // namespace musacad::core::io
