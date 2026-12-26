// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/core/command.hpp"
#include "musacad/core/entity_handle.hpp"

// Annotation scaling (CANNOSCALE). An annotative object has one size on paper: in model space
// it is that size times the annotation scale's factor, and a layout viewport shows it at the
// size its own scale gives.
//
// The drawing keeps annotative objects at their model size for the CURRENT annotation scale,
// so picking, grips, snaps and the extents need nothing of it. Changing the scale sizes them
// again (one undo step), and a viewport of another scale is drawn from a copy sized for it.

namespace musacad::core {

class GeometryStore;

struct AnnotationScale {
    std::string name = "1:1";
    double factor = 1.0; ///< drawing units for one unit on paper: 50 for 1:50
    friend bool operator==(const AnnotationScale&, const AnnotationScale&) = default;
};

/// The scales offered, AutoCAD's metric list.
[[nodiscard]] const std::vector<AnnotationScale>& annotation_scales();
/// "1:50", "2:1" or an architectural 1/4"=1'-0"; nullopt for anything else.
[[nodiscard]] std::optional<AnnotationScale> parse_annotation_scale(std::string_view text);
/// A name for a factor: "1:50" for 50, "2:1" for 0.5.
[[nodiscard]] std::string annotation_scale_name(double factor);

/// Text, multiline text, dimensions, leaders, tolerances, hatches and block references.
[[nodiscard]] bool can_be_annotative(EntityKind kind) noexcept;
/// Is the object the command makes annotative?
[[nodiscard]] bool is_annotative(const Command& object);
/// Makes it annotative or not. A dimension or a leader takes the sizes of its style times
/// `factor`; the others keep the size they have.
void set_annotative(Command& object, bool on, double factor);
/// The object `ratio` times as large on the drawing, about its own point; what it measures or
/// points at stays.
void scale_annotation(Command& object, double ratio);

/// Are there annotative objects in model space?
[[nodiscard]] bool has_annotative_objects(const GeometryStore& store);
/// Every annotative object of model space `ratio` times as large (a copy made for a viewport).
void scale_annotative_objects(GeometryStore& store, double ratio);

} // namespace musacad::core
