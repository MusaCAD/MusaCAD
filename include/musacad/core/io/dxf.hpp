// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "musacad/core/io/document.hpp"
#include "musacad/core/io/io_result.hpp"

namespace musacad::core {
class IFontEngine;
}

namespace musacad::core::io {

/// The AutoCAD Color Index palette: the colour of ACI 1..255 (white outside it).
[[nodiscard]] Rgb dxf_aci_to_rgb(long aci);

// ASCII DXF (AC1015 / AutoCAD R2000 baseline) import/export, scoped to the
// entity families Musa CAD models: LINE, LWPOLYLINE/POLYLINE, CIRCLE, ARC,
// POINT. Unsupported entities are skipped on import and summarized, never fatal.

/// Serializes a document to DXF text (HEADER + TABLES + ENTITIES).
[[nodiscard]] std::string serialize_dxf(const Document& doc);

/// The DXF formats written: AutoCAD Release 12 (AC1009), which CNC, laser and older CAD
/// programs read, and AutoCAD 2000 (AC1015).
enum class DxfVersion : std::uint8_t { R12, R2000 };

/// What an R12 file holds as something else, or not at all.
struct R12Conversions {
    std::size_t curves = 0; ///< splines and ellipses, as polylines
    std::size_t hatches = 0;
    std::size_t mtexts = 0;
    std::size_t dims = 0;
    std::size_t leaders = 0;
    std::size_t tolerances = 0;
    std::size_t tables = 0;
    std::size_t mlines = 0;
    std::size_t xlines = 0;
    std::size_t clipped = 0;   ///< clipped block references, as the part that shows
    std::size_t images = 0;    ///< left out
    std::size_t wipeouts = 0;  ///< left out
    std::size_t viewports = 0; ///< left out
    bool renamed = false;      ///< a layer or block name R12 does not allow
    /// "; converted to ...: 2 hatches; left out: 1 image", or "" when nothing was.
    [[nodiscard]] std::string summary() const;
};
/// The drawing as R12 DXF. `fonts` lays out multiline text in its own font (null: the
/// stroke font).
[[nodiscard]] std::string serialize_dxf_r12(const Document& doc, R12Conversions& done,
                                            const IFontEngine* fonts = nullptr);

/// Parses DXF text. Supported entities load into `out`; unsupported ones are
/// counted and named in the result message. Returns failure (out untouched) only
/// on a structurally invalid file.
[[nodiscard]] IoResult parse_dxf(const std::string& text, Document& out);

/// A layer state as AutoCAD's Layer States Manager exports it (.las): one state, tagged
/// lines like DXF's -- LAYERSTATEDICTIONARY, LAYERSTATE, the name, the restore mask, the
/// description, the current layer, then each layer's name (8), flags (90: 1 off, 2 frozen,
/// 4 locked, 8 plotted, 16 frozen in new viewports), colour (62, and 92 for a true colour),
/// lineweight (370), linetype (6), plot style (2) and transparency (440).
[[nodiscard]] std::string serialize_las(const LayerState& state);
/// Reads one: false, with `error` set, when it is not a layer state file.
[[nodiscard]] bool parse_las(std::string_view text, LayerState& out, std::string& error);

[[nodiscard]] IoResult save_dxf(const Document& doc, const std::string& path,
                                DxfVersion version = DxfVersion::R2000, const IFontEngine* fonts = nullptr);
[[nodiscard]] IoResult load_dxf(const std::string& path, Document& out, const std::string& folder = {});

} // namespace musacad::core::io
