// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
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
/// The colour of AutoCAD's 255 nearest to `c`.
[[nodiscard]] int dxf_nearest_aci(Rgb c);

// ASCII DXF (AutoCAD 2000 to 2018, and R12) import/export, scoped to the
// entity families Musa CAD models: LINE, LWPOLYLINE/POLYLINE, CIRCLE, ARC,
// POINT. Unsupported entities are skipped on import and summarized, never fatal.

/// The DXF formats written, by the AutoCAD release that brought each: Release 12 (AC1009),
/// which CNC, laser and older CAD programs read, to 2018 (AC1032). 2007 and later hold UTF-8
/// text; before that a character outside ASCII is written as \U+XXXX.
enum class DxfVersion : std::uint16_t {
    R12 = 12,
    R2000 = 2000,
    R2004 = 2004,
    R2007 = 2007,
    R2010 = 2010,
    R2013 = 2013,
    R2018 = 2018,
};
inline constexpr std::array kDxfVersions = {DxfVersion::R2018, DxfVersion::R2013, DxfVersion::R2010, DxfVersion::R2007,
                                            DxfVersion::R2004, DxfVersion::R2000, DxfVersion::R12};
/// "R12", "2000" ... "2018", as they are named to the user.
[[nodiscard]] std::string dxf_version_name(DxfVersion version);
/// The version such a name means (R before it or not, in either case); nullopt for another text.
[[nodiscard]] std::optional<DxfVersion> dxf_version_named(std::string_view name);

/// Serializes a document to DXF text (HEADER + TABLES + ENTITIES), in any version but R12.
[[nodiscard]] std::string serialize_dxf(const Document& doc, DxfVersion version = DxfVersion::R2000);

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
