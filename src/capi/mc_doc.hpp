// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "musacad/core/geometry_store.hpp"

/// What the C API's handle holds. The modules, which use the same functions inside the
/// program, take the store from here.
struct mc_doc {
    musacad::core::GeometryStore store;
    std::string path;
    std::vector<musacad::core::EntityHandle> order; ///< mc_entity_at's
    bool order_known = false;
    /// A copy of the open drawing a module reads: the objects of it that its run has placed, which are
    /// not in the drawing yet.
    std::vector<musacad::core::EntityHandle> placed;
};

/// An object's number in the C API, and back (null when it is not one).
[[nodiscard]] std::uint64_t mc_entity_of(musacad::core::EntityHandle handle);
[[nodiscard]] musacad::core::EntityHandle mc_handle_of(std::uint64_t entity);
