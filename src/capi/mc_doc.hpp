// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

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
};
