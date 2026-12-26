// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/core/entity_handle.hpp"

namespace musacad::core {

class GeometryStore;
class IGeometryKernel;

/// What DATAEXTRACTION takes from the objects.
struct ExtractOptions {
    bool all_objects = false; ///< every kind of object, not only block references
    bool attributes = true;   ///< a column for each attribute tag of the block references
    bool combine = true;      ///< equal rows counted as one, their lengths and areas added up
    std::vector<std::string> properties{}; ///< columns, by extract_properties()'s names
    friend bool operator==(const ExtractOptions&, const ExtractOptions&) = default;
};

/// The properties there are, in the order they are offered: Layer, Color, Linetype, Length ...
[[nodiscard]] std::span<const std::string_view> extract_properties();
/// The one `typed` names, whatever its case ("" when there is none).
[[nodiscard]] std::string_view extract_property_named(std::string_view typed);

/// The rows for `objects`, the first one the columns' titles: Count (when rows are combined),
/// Name (the block's, or the kind of object), the properties, then the attribute tags. Only
/// the titles when nothing was found. Anonymous blocks (dimensions, hatches from DXF) are not
/// parts and are left out.
[[nodiscard]] std::vector<std::vector<std::string>> extract_data(const GeometryStore& store, const IGeometryKernel& kernel,
                                                                 std::span<const EntityHandle> objects,
                                                                 const ExtractOptions& options);

} // namespace musacad::core
