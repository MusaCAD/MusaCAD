// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "musacad/core/entity_handle.hpp"
#include "musacad/core/math/math.hpp"

/// COMPARE (#178): which objects two drawings share, and where they differ.
namespace musacad::core {

class GeometryStore;
class IGeometryKernel;

struct CompareOptions {
    double tolerance = 1e-6; ///< coordinates this near are the same
    bool text = true;        ///< compare texts
    bool hatches = true;     ///< compare hatches
    std::vector<std::string> ignored_layers{};
};

/// An object as COMPARE sees it: what must be equal, and the numbers that must be near.
struct ComparedObject {
    EntityHandle handle;
    std::string what; ///< the kind, layer, color, linetype and texts
    std::vector<double> numbers;
    Vec2 lo{};
    Vec2 hi{};
};

/// The model space objects of a drawing, less those `options` leaves out.
[[nodiscard]] std::vector<ComparedObject> compared_objects(const GeometryStore& store, const IGeometryKernel& kernel,
                                                           const std::vector<EntityHandle>& objects,
                                                           const CompareOptions& options);

/// One change: an object moved or edited has a box where it was and one where it is, or one
/// for both when they meet; differences that touch are one change.
struct DrawingChange {
    std::vector<std::pair<Vec2, Vec2>> boxes;
};

struct DrawingComparison {
    std::vector<EntityHandle> same;       ///< in both (the first drawing's handles)
    std::vector<EntityHandle> only_first;
    std::vector<EntityHandle> only_second;
    std::vector<DrawingChange> changes; ///< from the top down, left to right
};

[[nodiscard]] DrawingComparison compare_objects(const std::vector<ComparedObject>& first,
                                                const std::vector<ComparedObject>& second, double tolerance);

/// The layer COMPARE draws its clouds on, and the category of the views of the changes.
inline constexpr const char* kCompareLayer = "Comparison";
/// The view size, in pixels, those views' scales are for.
inline constexpr Vec2 kCompareViewSize{1000.0, 700.0};

} // namespace musacad::core
