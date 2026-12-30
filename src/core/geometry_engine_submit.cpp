// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/geometry_engine.hpp"

#include <utility>

namespace musacad::core {

// In a file of its own: the code that moves and destroys any of the 240 kinds of command is
// large, and inside geometry_engine.cpp MSVC needed hours to compile it.
void GeometryEngine::submit(Command command) {
    submitted_.fetch_add(1, std::memory_order_acq_rel);
    queue_.push(std::move(command));
}

} // namespace musacad::core
