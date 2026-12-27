// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace musacad::core::io {

/// Unpacks a DEFLATE stream (RFC 1951: what a zip entry and, after its two header bytes, a
/// zlib stream hold); bytes after its last block are left alone. False when it is damaged,
/// or unpacks to more than `most` bytes.
[[nodiscard]] bool inflate(std::string_view in, std::string& out, std::size_t most = static_cast<std::size_t>(-1));

} // namespace musacad::core::io
