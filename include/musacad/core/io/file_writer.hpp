// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "musacad/core/io/io_result.hpp"

namespace musacad::core::io {

/// Writes `bytes` to `path` so that a failure leaves the file that was there as it was: the
/// new contents go to a temporary file in the same folder, reach the disk, and are then
/// renamed over the old file. The file's permissions are kept, and a symbolic link is followed.
///
/// The file is written in place instead where a new file cannot stand in for it: a device, a
/// file with several hard links or another owner, a folder that takes no new files, and a file
/// reached through the Flatpak document portal (a file created beside it never arrives).
///
/// The result's message is empty on success, else "Cannot write file: <path>" or
/// "Write failed: <path>".
IoResult write_file(const std::string& path, std::string_view bytes);

/// A number that changes when the file does (its size and time of change); 0 when there is no
/// such file.
std::uint64_t file_stamp(const std::string& path);

} // namespace musacad::core::io
