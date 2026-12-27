// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>

#include "musacad/core/io/document.hpp"

namespace musacad::core::io {

/// Puts the objects of layout `space` where they are on a sheet measured in millimetres from
/// its corner: every point p goes to p * `mm` + `origin`, and sizes grow with it. AutoCAD
/// counts a layout in inches or millimetres, from the corner of the printable area.
void place_on_sheet(Document& doc, std::uint8_t space, double mm, Vec2 origin);

} // namespace musacad::core::io
