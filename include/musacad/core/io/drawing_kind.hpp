// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <string>

namespace musacad::core::io {

enum class DrawingKind { Musa, Dxf, Dwg };

/// What a drawing file is: by its extension (.musa, .dxf or .dwg, in any case), otherwise by
/// how it starts. Musa when neither says, so that opening it reports what is wrong.
[[nodiscard]] DrawingKind drawing_kind(const std::string& path);

} // namespace musacad::core::io
