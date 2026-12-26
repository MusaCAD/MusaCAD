// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <vector>

#include "musacad/core/geometry_store.hpp"

namespace musacad::core {

/// Add copies of the objects to a block definition's content, in world coordinates. `taken`
/// receives the objects a block can hold; `skipped` counts the ones it cannot.
void collect_block_content_from(const GeometryStore& st, const std::vector<EntityHandle>& handles,
                                BlockContent& content, std::vector<EntityHandle>& taken,
                                int& skipped);

} // namespace musacad::core
