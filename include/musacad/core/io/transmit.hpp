// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/io_result.hpp"

namespace musacad::core::io {

// ETRANSMIT: a drawing with every file it uses, in one folder or ZIP file. All of them stand
// side by side in the package, and the copies of the drawings name them that way, so the
// package opens wherever it is put. The originals are only read.

/// A file of the package.
struct TransmitFile {
    enum class Kind { Drawing, Reference, Image, Data, Font };
    Kind kind = Kind::Drawing;
    std::string path;    ///< where it is; as the drawing names it when `missing`
    std::string name;    ///< its name in the package
    std::string used_by; ///< the drawing that names it ("" for the drawing itself)
    bool missing = false;
};

struct TransmitPackage {
    std::vector<TransmitFile> files; ///< the drawing first
    std::vector<std::string> fonts;  ///< the fonts its texts name
    /// Of those, the ones not packed though they were asked for: not installed here, or their
    /// licence does not let them be passed on.
    std::vector<std::string> fonts_absent;
    std::vector<std::string> fonts_restricted;
    [[nodiscard]] std::size_t missing() const;
};

struct TransmitOptions {
    bool bind = false;      ///< make the references part of the drawing; their files are left out
    DxfVersion dxf_version = DxfVersion::R2000;
    bool dxf = false;       ///< add a DXF copy of the drawing
    bool fonts = false;     ///< pack the font files too
    std::vector<std::string> font_folders{}; ///< where they are looked for; empty: this computer's
    bool overwrite = false; ///< replace files of the same name in the folder
};

/// What the drawing saved at `path` uses, with what its references use. A file that is not
/// there, or is not of a kind a drawing uses, is marked missing.
[[nodiscard]] IoResult transmit_files(const std::string& path, const TransmitOptions& options, TransmitPackage& out);

/// Writes the package: `destination` is a ZIP file when it ends in .zip, else a folder (made
/// when it is not there). A list of the files goes with them, as <drawing>-files.txt.
[[nodiscard]] IoResult transmit(const std::string& path, const std::string& destination, const TransmitOptions& options);

/// XREF Bind on a document: its references become ordinary blocks, and the blocks they
/// brought along, `name|block`, are called `name$0$block`.
void bind_references(Document& doc);

/// A ZIP archive of `files` (name, contents), stored without compression.
[[nodiscard]] std::string zip_archive(const std::vector<std::pair<std::string, std::string>>& files);

} // namespace musacad::core::io
