// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "musacad/core/properties.hpp"

// The Properties-palette (PR) data model. This header is intentionally light --
// it carries only the *aggregated* view of the current selection (values plus a
// per-field "varies" flag), so it can be embedded in the lock-free RenderSnapshot
// and read by the UI without touching the store. The descriptor registry that
// produces these (and applies edits) lives in properties_registry.hpp, which
// depends on Command.

namespace musacad::core {

/// Stable id for an editable/queryable property. Universal ids apply to every
/// entity; the rest are type-specific (shown only for a homogeneous selection).
enum class PropertyId : std::uint16_t {
    // General (universal -- every entity has these via EntityProps).
    Layer = 0,
    Color,
    Linetype,
    Celtscale, ///< per-entity linetype scale (AutoCAD CELTSCALE); shown for dashing kinds
    Lineweight,
    Annotative, ///< text, dimensions, leaders, hatches, blocks: one size on paper
    // Geometry (read-only display; editable is staged).
    GeomLength,
    GeomStart,
    GeomEnd,
    GeomCenter,
    GeomRadius,
    GeomPos,
    GeomStartX, ///< editable coordinates (issue #32)
    GeomStartY,
    GeomEndX,
    GeomEndY,
    GeomCenterX,
    GeomCenterY,
    GeomPosX,
    GeomPosY,
    FcfCells,    ///< feature control frame cells, joined by " | " (editable)
    DatumLetter, ///< datum feature symbol letter (editable)
    // Text / MTEXT.
    TextContent,
    TextHeight,
    TextRotation, ///< shown/edited in degrees
    TextJustify,  ///< 0=L,1=C,2=R
    TextFont,     ///< the font (derived from the style when one is set)
    TextStyleName, ///< TEXT: the named text style (STYLE table); value.text, "" = Standard
    TextBackward,   ///< TEXT: its own Backward flag (DXF 71 bit 2); value.flag
    TextUpsideDown, ///< TEXT: its own Upside down flag (DXF 71 bit 4); value.flag
    MtWidthFactor,
    MtLineSpacing,
    MtAttach, ///< 0..8 = TL,TC,TR,ML,MC,MR,BL,BC,BR
    MtWidth,  ///< MTEXT defined wrap width
    MtColumns,      ///< MTEXT: "None", "Static" or "Dynamic"
    MtColumnCount,
    MtColumnGutter,
    MtColumnHeight,
    MtMask,      ///< MTEXT: its background mask, on or off
    MtMaskColor, ///< the mask's colour: "Background", an index or r,g,b
    MtMaskOffset, ///< how far it reaches, 1 to 5
    // Dimension per-dimension overrides (ByStyle unless overridden). The effective
    // value (override or the dim's DimStyle) is shown; editing sets an override.
    DimArrowType,
    DimArrowSize,
    DimDimColor,
    DimExtColor,
    DimTextHeight,
    DimTextColor,
    DimTextPlacement, ///< Above / Centered
    DimPrecision,
    // Text decoration around the measured value (issue #7). The VALUE stays computed
    // from the def points; only these qualify it.
    DimTextOverride, ///< AutoCAD's text override; `<>` = the measurement (issue #20)
    DimTextMoved,    ///< read-only: is the label displaced? offers "home text" (issue #21)
    DimPrefix,     ///< raw text before the value ("6X", "%%c")
    DimSuffix,     ///< raw text after the value ("TYP", "MAX", " H7")
    DimTolMode,    ///< TolMode: none / symmetric / limits / basic / reference
    DimTextFit,    ///< TextFit: ByStyle / Auto / Inside / Outside (narrow-dimension fit)
    DimTolUpper,   ///< upper deviation
    DimTolLower,   ///< lower deviation
    // Leader / MLeader per-leader arrow overrides (ByStyle unless overridden) -- the same
    // override model as dimensions, on the leader's referenced dimstyle.
    LeaderArrowType,
    LeaderArrowSize,
    LeaderTextColor, ///< the label's colour (ByStyle => the leader's entity colour)
    // Hatch pattern properties (HATCH-family).
    HatchPattern, ///< pattern name ("SOLID" = filled)
    HatchScale,
    HatchAngle,  ///< degrees in the PR
    HatchOrigin, ///< read-only display
    // Polyline (PLINE Width): one width for every segment, the elevation, the thickness.
    PlineWidth,
    PlineElevation,
    PlineThickness,
    // General: the object's own transparency (0..90 percent, ByLayer, ByBlock).
    Transparency,

    // Geometry worked out from the object. A circle's diameter, circumference and area can be
    // edited (they set its radius); the others are for reading.
    GeomDiameter,
    MeasureLength, ///< "Length", "Perimeter", "Circumference" or "Arc length"
    MeasureArea,
    MeasureAngle,
    DeltaX,
    DeltaY,
    StartAngle,
    EndAngle,
    TotalAngle,
    MajorRadius,
    MinorRadius,
    RectangleLength, ///< the longer side of a closed polyline that is a rectangle
    RectangleWidth,
    SizeX, ///< of the box around the object
    SizeY,
    VertexCount,
    TotalLength, ///< over the selection
    TotalArea,
};

/// How the UI renders + edits a field. The UI is generic over these.
enum class PropEditor : std::uint8_t {
    ReadOnly = 0,    ///< value.text shown as a label
    Number,          ///< value.num, free numeric entry
    Text,            ///< value.text, single-line entry
    Bool,            ///< value.flag, a checkbox
    TextContentEdit, ///< value.text, opens the (multi-line capable) content editor
    LayerCombo,      ///< value.choice = layer index
    ColorOverride,   ///< value.flag = ByLayer; value.color = override
    LinetypeCombo,   ///< value.flag = ByLayer; value.choice = Linetype
    LineweightCombo, ///< value.flag = ByLayer; value.num = hundredths-mm
    JustifyCombo,    ///< value.choice 0..2
    AttachCombo,     ///< value.choice 0..8
    FontCombo,       ///< font dropdown, value.text
    StyleCombo,      ///< text-style dropdown (the STYLE table), value.text = name, "" = Standard
    PatternCombo,    ///< value.text = hatch pattern name (SOLID + built-in line patterns)
    // Dimension overrides: value.flag = ByStyle (no override). The combos put
    // "ByStyle" at index 0 (like LinetypeCombo's ByLayer); editing index>0 / a
    // number / a colour sets the override.
    NumberOverride,    ///< value.flag = ByStyle; value.num = effective/override value
    DimArrowTypeCombo, ///< value.choice: 0=ByStyle, 1..4 = ArrowType+1
    DimPlacementCombo, ///< value.choice: 0=ByStyle, 1=Above, 2=Centered
    DimTolModeCombo,   ///< value.choice = TolMode (0=None..4=Reference); NOT a ByStyle combo
    DimTextFitCombo,   ///< value.choice: 0=ByStyle, 1=Auto, 2=Inside, 3=Outside
    TransparencyCombo, ///< value.flag = ByLayer; value.text "ByBlock"; else value.num = percent
    List,              ///< value.choice = index into PropertyField::choices
};

/// A dynamic block's parameters have rows of their own: the parameter's place in the block,
/// and for a point's which of its two numbers.
inline constexpr std::uint16_t kFirstDynamicProperty = 0x8000;
[[nodiscard]] constexpr PropertyId dynamic_property(std::size_t parameter, std::size_t part) noexcept {
    return static_cast<PropertyId>(kFirstDynamicProperty + parameter * 2 + part);
}
[[nodiscard]] constexpr bool dynamic_property_of(PropertyId id, std::size_t& parameter, std::size_t& part) noexcept {
    const auto n = static_cast<std::uint16_t>(id);
    if (n < kFirstDynamicProperty) {
        return false;
    }
    parameter = (n - kFirstDynamicProperty) / 2u;
    part = (n - kFirstDynamicProperty) % 2u;
    return true;
}

/// A typed value carried by a field / a SetPropertyCommand. Only the members
/// relevant to the field's editor are meaningful; equality compares all so the
/// "varies" aggregation is trivial.
struct PropertyValue {
    double num = 0.0;
    std::string text;
    Rgb color{};
    bool flag = false; ///< by-layer for color/linetype/lineweight
    int choice = 0;    ///< enum / index selection

    friend bool operator==(const PropertyValue&, const PropertyValue&) = default;
};

/// The MATCHPROP category a property belongs to -- the registry tags each descriptor
/// with one. Each slot maps 1:1 to a checkbox in the MA Settings dialog. `None` means
/// the property is not copied by MATCHPROP (content, placement, or read-only geometry).
/// Universal slots (Color/Layer/Lineweight/Linetype) copy across any entity kinds;
/// family-scoped slots (Text/Dimension) copy only within a shared EntityFamily.
enum class MatchSlot : std::uint8_t {
    None = 0,
    Color,
    Layer,
    Lineweight,
    Linetype,
    Celtscale,
    Text,
    Dimension,
    Hatch,
    Polyline,
    Transparency,
};

/// True for the universal MATCHPROP slots (copy regardless of entity family).
[[nodiscard]] constexpr bool match_slot_universal(MatchSlot s) noexcept {
    return s == MatchSlot::Color || s == MatchSlot::Layer || s == MatchSlot::Lineweight ||
           s == MatchSlot::Linetype || s == MatchSlot::Celtscale || s == MatchSlot::Transparency;
}

/// Which MATCHPROP categories a run copies (the Settings dialog state). All on by
/// default (AutoCAD's default-all-on). `celtscale` is the per-entity "Linetype scale"
/// toggle; `plotstyle`/`hatch`/`polyline` are surfaced for AutoCAD parity but gate no
/// registry descriptors yet (plot style/hatch unmodelled, polyline has no type-specific
/// registry property).
struct MatchPropFilter {
    bool color = true;
    bool layer = true;
    bool lineweight = true;
    bool linetype = true;
    bool celtscale = true; ///< per-entity linetype scale (AutoCAD MA "Linetype scale")
    bool plotstyle = true; ///< reserved (plot style not modelled)
    bool text = true;
    bool dimension = true;
    bool hatch = true;     ///< HATCH pattern/scale/angle (family-scoped, hatch<->hatch)
    bool polyline = true;  ///< a polyline's width (family-scoped, polyline<->polyline)
    // AutoCAD's remaining Property Settings. They are kept (and shown in the dialog)
    // so a saved filter reads the same; the ones without a modelled property are
    // inert until it exists: thickness (issue #68), material and shadow display (3D),
    // the viewport's own properties, a multileader's and a table's style.
    bool transparency = true; ///< an object's own transparency (MatchSlot::Transparency)
    bool thickness = true;
    bool material = true;
    bool shadow = true;
    bool multileader = true;
    bool table = true;
    bool viewport = true;
    bool center_object = true;

    /// Whether the category gating `slot` is currently enabled.
    [[nodiscard]] constexpr bool allows(MatchSlot s) const noexcept {
        switch (s) {
        case MatchSlot::Color:
            return color;
        case MatchSlot::Layer:
            return layer;
        case MatchSlot::Lineweight:
            return lineweight;
        case MatchSlot::Linetype:
            return linetype;
        case MatchSlot::Celtscale:
            return celtscale;
        case MatchSlot::Text:
            return text;
        case MatchSlot::Dimension:
            return dimension;
        case MatchSlot::Hatch:
            return hatch;
        case MatchSlot::Polyline:
            return polyline;
        case MatchSlot::Transparency:
            return transparency;
        case MatchSlot::None:
            return false;
        }
        return false;
    }

    friend bool operator==(const MatchPropFilter&, const MatchPropFilter&) = default;
};

/// One aggregated row for the panel.
struct PropertyField {
    PropertyId id{};
    std::string group; ///< "General" / "Geometry" / "Text"
    std::string label;
    PropEditor editor = PropEditor::ReadOnly;
    bool varies = false; ///< values differ across the selection
    PropertyValue value{};
    std::vector<std::string> choices{}; ///< PropEditor::List

    friend bool operator==(const PropertyField&, const PropertyField&) = default;
};

/// The whole palette view of the current selection.
struct SelectionSummary {
    int count = 0;
    bool mixed = false;            ///< selection spans more than one entity kind
    std::uint8_t kind_plus1 = 0;   ///< EntityKind+1 when homogeneous, else 0
    std::uint8_t family_plus1 = 0; ///< EntityFamily+1 when all share a family, else 0
    std::string type_label;        ///< e.g. "Line", "3 Texts", "Mixed (5)"
    std::vector<PropertyField> fields;

    friend bool operator==(const SelectionSummary&, const SelectionSummary&) = default;
};

} // namespace musacad::core
