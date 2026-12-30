// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <span>

// System variables AutoCAD keeps in the registry rather than in a drawing: the commands
// read and set them, and the UI keeps them in Musa CAD's settings between runs.

namespace musacad::command {

/// The system variables SETVAR knows. Each is a command of its own as well, which asks for
/// the new value; SETVAR names them with `?`, and `musacad --dump-wiki-data` exports the
/// same list, so the documentation's variable reference cannot disagree with SETVAR.
[[nodiscard]] inline std::span<const char* const> system_variable_names() noexcept {
    static constexpr const char* kNames[] = {
        "ARRAYASSOCIATIVITY", "ATTDISP",    "AUTOSNAP",       "CECOLOR",   "CELTSCALE",  "CELTYPE",          "CELWEIGHT",
        "CHAMFERA",   "CHAMFERB",       "CHAMFERC",  "CHAMFERD",   "CHAMMODE", "CMLJUST", "CMLSCALE", "DYNDIGRIP", "DYNDIVIS", "DYNMODE", "DYNPICOORDS", "DYNPIFORMAT", "DYNPROMPT",
        "FILLETRAD",  "HPSEPARATE",     "MEASUREINIT", "MEASUREMENT", "PEDITACCEPT", "SPLINESEGS", "SPLINETYPE", "TRIMMODE",
        "3DOSMODE",   "UCSDETECT",      "CETRANSPARENCY",
        "DIMASSOC",   "DIMLAYER",   "DIMSTYLE",       "EDGEMODE",  "FILLMODE",   "GRIPCOLOR",        "GRIPHOT", "GRIPHOVER", "GRIPOBJLIMIT",
        "GRIPS",      "GRIPSIZE",       "HIGHLIGHT", "HPASSOC", "IMAGEFRAME", "INSUNITS", "INSUNITSDEFSOURCE", "INSUNITSDEFTARGET", "LAYERPMODE",
        "LTSCALE",    "LWDISPLAY",      "MIRRTEXT",  "MSLTSCALE",  "OFFSETDIST", "OSMODE",           "PDMODE",
        "PDSIZE",     "PICKADD",        "PICKAUTO",  "PICKBOX",    "PICKDRAG",         "PICKFIRST",
        "POLARANG",   "PROJMODE",       "PSLTSCALE", "SAVETIME", "SELECTIONCYCLING", "SELECTIONPREVIEW", "TEMPOVERRIDES",
        "TEXTEDITMODE", "TEXTSIZE", "TRANSPARENCYDISPLAY", "TRIMEXTENDMODE",
        "CANNOSCALE", "CMDECHO", "POLARADDANG", "POLARDIST", "POLARMODE", "SNAPTYPE", "WSCURRENT"};
    return kNames;
}

/// CMDECHO: 1 the prompts and answers of the commands an AutoLISP routine runs (with `command`)
/// are written to the command line as they are for a typed command; 0 they are not.
[[nodiscard]] inline int& cmdecho() noexcept {
    static int value = 1;
    return value;
}

/// HPSEPARATE: one HATCH makes one hatch of the areas picked or selected (false), or one each.
[[nodiscard]] inline bool& hpseparate() noexcept {
    static bool value = false;
    return value;
}

/// MEASUREINIT: the MEASUREMENT a new drawing starts with -- 1 metric (acadiso.pat and
/// acadiso.lin), 0 imperial (acad.pat and acad.lin).
[[nodiscard]] inline int& measureinit() noexcept {
    static int value = 1;
    return value;
}

/// 3DOSMODE: the 3D object snaps -- 2 vertex, 4 midpoint on an edge, 8 centre of a face, 16
/// knot, 32 perpendicular to a face, 64 nearest to a face; 1 turns them all off (F4). A 2D
/// drawing has no faces or edges of solids for them to find.
[[nodiscard]] inline int& threedosmode() noexcept {
    static int value = 11;
    return value;
}

/// UCSDETECT: Dynamic UCS (F6) on (1) or off (0) -- the UCS following the face of a solid
/// under the cursor, which a 2D drawing has none of.
[[nodiscard]] inline int& ucsdetect() noexcept {
    static int value = 1;
    return value;
}

/// SELECTSIMILARMODE and DIMASSOC as the session has them (the commands keep them; the window
/// saves them between sessions).
[[nodiscard]] int selectsimilarmode() noexcept;
void set_selectsimilarmode(int mode) noexcept;
[[nodiscard]] int dimassoc_value() noexcept;
void set_dimassoc_value(int value) noexcept;

} // namespace musacad::command
