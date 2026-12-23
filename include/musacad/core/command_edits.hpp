// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include "musacad/core/command.hpp"

/// The edits of an object held as its Add command, as MOVE, ROTATE, SCALE, MIRROR and STRETCH
/// make them.
namespace musacad::core::edits {

void translate(Command& c, Vec2 d);
void rotate(Command& c, Vec2 base, double angle);
void scale(Command& c, Vec2 base, double factor);
void mirror(Command& c, Vec2 a, Vec2 b); ///< text stays readable
/// Moves the stretch points in the window; false when there are none.
bool stretch(Command& c, Vec2 d, Vec2 lo, Vec2 hi);

} // namespace musacad::core::edits
