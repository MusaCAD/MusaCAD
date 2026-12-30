// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "musacad/core/constraints.hpp"
#include "musacad/core/center_object.hpp"
#include "musacad/core/dynamic_block.hpp"
#include "musacad/core/drawing_props.hpp"
#include "musacad/core/entity_handle.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/core/insert_clip.hpp"
#include "musacad/core/viewport_shape.hpp"
#include "musacad/core/linetype.hpp"
#include "musacad/core/layout.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/mline.hpp"
#include "musacad/core/mtext_block.hpp"
#include "musacad/core/named_view.hpp"
#include "musacad/core/tiled_viewport.hpp"
#include "musacad/core/text_style.hpp"
#include "musacad/core/units.hpp"
#include "musacad/core/page_setup.hpp"
#include "musacad/core/properties.hpp"
#include "musacad/core/spline_fit.hpp"
#include "musacad/core/table_types.hpp"
#include "musacad/core/ucs.hpp"

namespace musacad::core {
class GeometryStore;
}

namespace musacad::core::io {

/// The current native document format version. v1: geometry only. v2: layer table
/// + per-entity properties. v3: text + dimensions + dimension styles. v4: leaders +
/// expanded DIMSTYLE (per-element colours, dim lineweight, arrow types). v5: polyline
/// per-vertex arc bulges. v6: MTEXT (paragraph text) + MLEADER (editable leaders).
/// v7: global LTSCALE. Readers reject newer versions; older files load fine (no
/// layers => layer 0; no dims; no bulges => straight polylines; no mtext/mleader;
/// no LTSCALE => 1.0). v8: per-dimension style overrides (no overrides => ByStyle).
/// v9: block definitions (BLOCKDEF..ENDBLOCKDEF) + block references (INSERT). Older
/// files have no blocks; the keys simply never appear. v10: a font-name line after the
/// content of TEXT/MTEXT/LEADER/MLEADER records (older files have none => stroke font).
/// v11: saved plot page setups (PAGESETUP records; older files have none). v12: per-entity
/// CELTSCALE (linetype scale) for line/circle/arc/polyline, written as trailing CELTSCALE
/// records (older files have none => 1.0); the LTSCALE global is still the LTSCALE record.
/// v13: per-leader arrow override block appended to LEADER/MLEADER records (the same
/// override block dimensions use; detected by token count, older files => ByStyle).
/// v14: HATCH entities (boundary loops + pattern name/scale/angle/origin). Older files
/// simply have no HATCH records.
/// v15: dimension text decoration -- three trailing fields on the DIM record (tolerance
/// mode, upper, lower) plus a prefix line and a suffix line after it. Detected by token
/// count (34 vs the v8 31 vs the pre-v8 16); v1-v14 dimensions load undecorated.
/// v16: ISO 129-1 narrow-dimension fit. The shared DimOverrides block gains a 16th
/// field (text_fit), so DIM goes 34 -> 35 tokens and LEADER/MLEADER 29 -> 30; DIMSTYLE
/// gains text_fit BEFORE its name (the name absorbs the rest of the line, so a trailing
/// field would be ambiguous) and is read by version, not token count. v1-v15 files load
/// with text_fit = Auto, which is the default -- so older drawings simply stop colliding.
/// v20: TABLE entities + the TABLESTYLE table. A TABLE record carries the grid shape and
/// the column/row sizes, then one line per cell (`span_cols span_rows align` followed by
/// the raw text on the next line, since it may contain spaces). Older files simply have
/// no TABLESTYLE/TABLE records.
/// v19: dimension text override + text offset -- two trailing fields on the DIM record
/// (the offset) plus a third content line (the raw override, which may contain spaces).
/// Detected by token count; v1-v18 dimensions load with no override and a zero offset,
/// i.e. exactly today's derived placement.
/// v18: raster IMAGE entities. IMAGEDEF records carry the payload (an external source
/// path relative to the drawing, or base64 chunked across following lines because the
/// format is line-oriented); IMAGE records place a definition with a transform + clip.
/// Older files simply have no IMAGEDEF/IMAGE records.
/// v17: GD&T entities -- FCF records (cell count, then one cell string per following
/// line) and DATUM records. Older files simply have no FCF/DATUM records.
/// v35: VPORTS -- VPORT records (the model window's tiles) with VPORTACTIVE, and saved
/// configurations as VPORTSAVE <name> <n> followed by n VPORTCFG records.
/// v34: VPLAYER -- a VPFREEZE line after a VIEWPORT record (the layers frozen in it) and
/// VPFRZNEW lines after the layer table (layers frozen in viewports created later).
/// v50: DIM prefix/suffix, text override and inspection label/rate escape backslashes
/// and newlines. Versions through v49 retain their literal string interpretation.
/// v52: the number fields name an object by, a seventh value of XPROPS.
/// v53: a CONSTRAINT of kind 18, Smooth.
/// v54: a TEXT's and an ATTDEF's own generation flags (backward, upside down), a fourth
/// number after the width factor.
/// v55: each object's handle (EntityProps::handle) and the drawing's HANDSEED, as HANDSEED and
/// HANDLES records. Older files have none: the objects are given handles as the file is opened.
inline constexpr std::uint32_t kFormatVersion = 55;

// Self-contained, pool-free records for serialization: own vertices, no
// generational handles, plus the entity's EntityProps (layer + overrides).
struct DocPoint {
    Vec2 p;
    ObjectProps props{};
    friend bool operator==(const DocPoint&, const DocPoint&) = default;
};
/// A group (v24). Members are (entity kind, index among that kind in this document's
/// order), which is the order document_from_store writes and populate_store re-adds.
struct DocGroup {
    std::string name;
    std::string description;
    bool selectable = true;
    std::vector<std::pair<std::uint8_t, std::uint32_t>> members;
    friend bool operator==(const DocGroup&, const DocGroup&) = default;
};
/// DXF only (#59): a point of an associative dimension on an object, as AutoCAD's DIMASSOC
/// object names it. The engine lists them when it writes DXF, from the objects the
/// dimensions' points are on; they are not kept in the drawing file, where a dimension
/// follows whatever its points are on. `point` is AutoCAD's number for the dimension's
/// point (a linear one's extension lines 0 and 1, a radial one's centre 1, an angular one's
/// rays 0 and 1 and vertex 2, an ordinate one's feature 1); `osnap` the object snap that
/// finds it (1 endpoint, 2 midpoint, 3 centre, 4 node, 10 nearest, 13 start); `segment` a
/// polyline's segment, from 1 (0 for the other objects); `param` where the point is on the
/// object (along a line 0 to 1, round an arc or circle its angle).
struct DocDimRef {
    std::uint32_t dim = 0;   ///< the dimension's index in Document::dims
    std::uint8_t point = 0;
    std::uint8_t kind = 0;   ///< the object's EntityKind
    std::uint32_t index = 0; ///< the object's index among its kind
    std::uint8_t osnap = 0;
    std::uint32_t segment = 0;
    double param = 0.0;
    friend bool operator==(const DocDimRef&, const DocDimRef&) = default;
};
/// DXF only (#41): an object one boundary loop of an associative hatch lies on, as AutoCAD
/// names it in the loop (97, 330). The engine lists them when it writes DXF.
struct DocHatchRef {
    std::uint32_t hatch = 0; ///< the hatch's index in Document::hatches
    std::uint32_t loop = 0;
    std::uint8_t kind = 0;   ///< the object's EntityKind
    std::uint32_t index = 0; ///< the object's index among its kind
    friend bool operator==(const DocHatchRef&, const DocHatchRef&) = default;
};
/// An ellipse / elliptical arc (v22): centre, major half-axis, ratio, parameter range.
struct DocEllipse {
    Vec2 center;
    Vec2 major{1.0, 0.0};
    double ratio = 1.0;
    double start = 0.0;
    double end = 6.283185307179586;
    ObjectProps props{};
    double celtscale = 1.0; ///< per-entity linetype scale (CELTSCALE)
    friend bool operator==(const DocEllipse&, const DocEllipse&) = default;
};
/// A construction line (XLINE/RAY): base, unit direction, and whether it is a RAY (v21).
struct DocXline {
    Vec2 base;
    Vec2 dir{1.0, 0.0};
    bool ray = false;
    ObjectProps props{};
    friend bool operator==(const DocXline&, const DocXline&) = default;
};
/// A multiline (MLINE, v42): its path, style (an index into `mline_styles`), scale,
/// justification and the gaps MLEDIT cut.
struct DocMLine {
    std::vector<Vec2> vertices;
    std::vector<std::vector<std::vector<double>>> breaks{};
    std::uint16_t style = 0;
    double scale = 1.0;
    std::uint8_t justification = 0;
    bool closed = false;
    bool no_start_caps = false;
    bool no_end_caps = false;
    ObjectProps props{};
    friend bool operator==(const DocMLine&, const DocMLine&) = default;
};
struct DocLine {
    Vec2 a;
    Vec2 b;
    ObjectProps props{};
    double celtscale = 1.0; ///< per-entity linetype scale (CELTSCALE; v12+)
    friend bool operator==(const DocLine&, const DocLine&) = default;
};
struct DocCircle {
    Vec2 center;
    double radius = 0.0;
    ObjectProps props{};
    double celtscale = 1.0; ///< per-entity linetype scale (CELTSCALE; v12+)
    friend bool operator==(const DocCircle&, const DocCircle&) = default;
};
struct DocArc {
    Vec2 center;
    double radius = 0.0;
    double start_angle = 0.0;
    double end_angle = 0.0;
    ObjectProps props{};
    double celtscale = 1.0; ///< per-entity linetype scale (CELTSCALE; v12+)
    friend bool operator==(const DocArc&, const DocArc&) = default;
};
struct DocPolyline {
    std::vector<Vec2> points;
    bool closed = false;
    ObjectProps props{};
    std::vector<double> bulges = {}; ///< per-vertex arc bulges (empty = all straight)
    double celtscale = 1.0;          ///< per-entity linetype scale (CELTSCALE; v12+)
    std::vector<double> widths = {}; ///< empty, or two per vertex (v37)
    double elevation = 0.0;          ///< DXF 38 (v37)
    double thickness = 0.0;          ///< DXF 39 (v37)
    bool ltype_gen = true;           ///< v40: the dash pattern runs on across the vertices
    std::uint8_t fit = 0;            ///< v43: PEDIT Fit (1) / Spline (5, 6); `points` are the fit's
    std::vector<Vec2> frame = {};    ///< v43: the vertices placed of a fitted polyline
    std::vector<double> tangents = {}; ///< v43: PEDIT Tangent per vertex placed (NaN none)
    friend bool operator==(const DocPolyline& a, const DocPolyline& b) {
        // NaN tangents compare equal (none is none).
        const auto same_tangents = [&] {
            if (a.tangents.size() != b.tangents.size()) {
                return false;
            }
            for (std::size_t i = 0; i < a.tangents.size(); ++i) {
                const bool an = a.tangents[i] != a.tangents[i];
                const bool bn = b.tangents[i] != b.tangents[i];
                if (an != bn || (!an && a.tangents[i] != b.tangents[i])) {
                    return false;
                }
            }
            return true;
        };
        return a.points == b.points && a.closed == b.closed && a.props == b.props && a.bulges == b.bulges &&
               a.celtscale == b.celtscale && a.widths == b.widths && a.elevation == b.elevation &&
               a.thickness == b.thickness && a.ltype_gen == b.ltype_gen && a.fit == b.fit && a.frame == b.frame &&
               same_tangents();
    }
};
struct DocSpline {
    std::vector<Vec2> control_points;
    std::uint32_t degree = 3;
    ObjectProps props{};
    std::vector<double> knots{}; ///< its own knots, or empty for the clamped uniform ones
    SplineFit fit{};             ///< v44: a spline by fit points -- them, and how it was fitted
    friend bool operator==(const DocSpline&, const DocSpline&) = default;
};
struct DocText {
    Vec2 pos;
    double height = 2.5;
    double rotation = 0.0;
    std::uint8_t justify = 0;
    std::string content;
    ObjectProps props{};
    std::string font{}; ///< font name ("" = stroke "Standard")
    std::uint16_t style = 0; ///< text style index (v26)
    Vec2 align{};              ///< Aligned / Fit: the second end of the baseline (v38)
    double width_factor = 1.0; ///< the text's own width factor (v38)
    std::uint8_t gen = 0;      ///< the text's own generation flags, 2 backward, 4 upside down (v54)
    friend bool operator==(const DocText&, const DocText&) = default;
};
/// ATTDEF (v28): a text-like definition showing its tag; prompt/default/modes ride along.
struct DocAttDef {
    DocText text; ///< placement, props, font, style; `content` = the tag
    std::string prompt;
    std::string def;
    std::uint8_t flags = 0;
    friend bool operator==(const DocAttDef&, const DocAttDef&) = default;
};
/// One attribute value on a block reference (v28), matched to the definition by tag.
struct DocAttrib {
    std::string tag;
    std::string value;
    friend bool operator==(const DocAttrib&, const DocAttrib&) = default;
};
struct DocDim {
    std::uint8_t type = 0;
    Vec2 a;
    Vec2 b;
    Vec2 line_pt;
    std::uint16_t style = 0;
    ObjectProps props{};
    DimOverrides overrides{}; ///< per-dimension style overrides (v8+)
    // v15 text decoration: raw prefix/suffix (codes unexpanded) + the tolerance mode
    // and deviations. The measured VALUE is never serialised -- it is recomputed from
    // the def points on load, so a .musa can never carry a value that lies.
    std::string prefix;
    std::string suffix;
    DimTolerance tol{};
    /// v19: the AutoCAD-style text override (raw; `<>` = the measurement) and the
    /// author's displacement of the label from its derived position.
    std::string text_override;
    Vec2 text_offset{};
    double aux = 0.0; ///< v23: the extra datum of ordinate / jogged / arc-length dims
    double text_angle = 0.0;  ///< v39: the label's angle (DimData::text_angle)
    bool arc_leader = false;  ///< v39: an arc-length dimension's leader
    double oblique = 0.0;     ///< v39: the extension lines' angle (DimData::oblique)
    double jog = -1.0;        ///< v40: DIMJOGLINE's place along the line (DimData::jog)
    std::uint8_t inspect = 0; ///< v40: DIMINSPECT's frame (DimData::inspect)
    std::string inspect_label{};
    std::string inspect_rate{};
    std::vector<Vec2> breaks{}; ///< v40: DIMBREAK's breaks (pairs)
    bool unassoc = false;       ///< v40: not associative (DimData::unassoc)
    std::uint8_t flip = 0;      ///< v40: Flip Arrow (DimData::flip)
    Vec2 origin{};              ///< v41: an ordinate dimension's origin (DimData::origin)
    friend bool operator==(const DocDim&, const DocDim&) = default;
};
struct DocLeader {
    Vec2 tip;
    Vec2 knee;
    double text_height = 2.5;
    std::uint16_t style = 0;
    std::string content;
    ObjectProps props{};
    std::string font{}; ///< font name ("" = stroke "Standard")
    DimOverrides overrides{}; ///< per-leader arrow override (v13+; no overrides => ByStyle)
    friend bool operator==(const DocLeader&, const DocLeader&) = default;
};
struct DocMText {
    MTextBlock block;
    std::string content;
    ObjectProps props{};
    std::string font{}; ///< font name ("" = stroke "Standard"); maps to block.font index
    friend bool operator==(const DocMText&, const DocMText&) = default;
};
struct DocMLeader {
    std::vector<Vec2> vertices;
    std::uint16_t style = 0;
    MTextBlock block;
    std::string content;
    ObjectProps props{};
    std::string font{}; ///< font name ("" = stroke "Standard"); maps to block.font index
    DimOverrides overrides{}; ///< per-leader arrow override (v13+; no overrides => ByStyle)
    std::uint8_t leader_flags = 0; ///< v40: MLeaderData::leader_flags
    std::vector<Vec2> extra_tips{}; ///< v40: MLEADEREDIT's added leaders, by their arrowheads
    std::uint16_t mlstyle = 0;      ///< v44: the multileader style it follows (MLeaderData::mlstyle)
    /// v47 (#61): block content -- the block's name ("" for text); `content` holds its
    /// attribute values (MLeaderData::content), `collect` how collected blocks are laid out.
    std::string content_block{};
    std::uint8_t collect = 0;
    friend bool operator==(const DocMLeader&, const DocMLeader&) = default;
};

/// A HATCH: closed boundary loops (loop 0 = outer, the rest islands) + a pattern name
/// ("SOLID" = filled) and pattern scale / angle(radians) / origin.
struct DocHatch {
    std::vector<std::vector<Vec2>> loops;
    std::string pattern_name = "SOLID";
    double pattern_scale = 1.0;
    double pattern_angle = 0.0; ///< radians, CCW
    Vec2 pattern_origin{};
    ObjectProps props{};
    Rgb color2{}; ///< GRADIENT second colour (v27)
    bool unassoc = false; ///< v40: not associative (HatchData::unassoc)
    bool iso = false;     ///< v41: a standard pattern at acadiso.pat's size (HatchData::iso)
    friend bool operator==(const DocHatch&, const DocHatch&) = default;
};

/// A block reference: a transform (insertion point + X/Y scale + rotation) and the
/// name of the block definition it places. Name-based (DXF/interchange convention);
/// resolved to a block-table index when loaded into the store.
struct DocInsert {
    std::string block_name;
    Vec2 pos;
    double scale_x = 1.0;
    double scale_y = 1.0;
    double rotation = 0.0; ///< radians, CCW
    ObjectProps props{};
    std::vector<DocAttrib> attribs; ///< attribute values (v28)
    std::optional<InsertClip> clip = {}; ///< XCLIP: the part that shows (v52)
    friend bool operator==(const DocInsert&, const DocInsert&) = default;
};

/// A block definition: a name, a base point, and self-contained geometry (the
/// importable subset, mirroring the store's BlockContent). Inserts may nest.
struct DocBlockDef {
    std::string name;
    Vec2 base{0.0, 0.0};
    std::vector<DocLine> lines;
    std::vector<DocCircle> circles;
    std::vector<DocArc> arcs;
    std::vector<DocPolyline> polylines;
    std::vector<DocText> texts;
    std::vector<DocMText> mtexts;
    std::vector<DocAttDef> attdefs; ///< attribute definitions (v28)
    std::vector<DocInsert> inserts; ///< nested block references
    std::vector<DocHatch> hatches;  ///< fills and patterns (v46)
    std::vector<DocMLine> mlines;   ///< multilines (v49)
    std::string xref_path;          ///< XREF source drawing (v32); "" for an ordinary block
    std::uint8_t units = 0;         ///< v40: the block unit (an INSUNITS code; 0 unitless)
    DynamicBlock dynamic{};         ///< v52: a dynamic block's parameters and actions
    std::string dynamic_of{};       ///< v52: the dynamic block this one shows with other values
    ParameterValues dynamic_values{};
    bool region = false; ///< v52: a region's boundary
    CenterObject center{}; ///< v52: a centre mark or centre line
    std::uint8_t xref_flags = 0; ///< v52: BlockDef::kXrefOverlay | kXrefUnloaded
    friend bool operator==(const DocBlockDef&, const DocBlockDef&) = default;
};

/// A GD&T feature control frame in the serializable IR: the cells inline (pool-free).
struct DocFcf {
    std::vector<std::string> cells;
    Vec2 pos;
    double rotation = 0.0;
    std::uint16_t style = 0;
    ObjectProps props{};
    DimOverrides overrides{};
    friend bool operator==(const DocFcf&, const DocFcf&) = default;
};

/// A GD&T datum feature symbol in the serializable IR.
struct DocDatum {
    std::string letter;
    Vec2 tip;
    Vec2 pos;
    double rotation = 0.0;
    std::uint16_t style = 0;
    ObjectProps props{};
    DimOverrides overrides{};
    friend bool operator==(const DocDatum&, const DocDatum&) = default;
};

/// A table cell in the serializable IR: content inline (pool-free).
struct DocTableCell {
    std::string text;
    std::uint16_t span_cols = 1;
    std::uint16_t span_rows = 1;
    std::uint8_t align = 1;
    friend bool operator==(const DocTableCell&, const DocTableCell&) = default;
};

/// A TABLE in the serializable IR.
struct DocTable {
    std::uint16_t rows = 0;
    std::uint16_t cols = 0;
    bool has_title = false;
    bool has_header = false;
    Vec2 pos;
    double rotation = 0.0;
    std::uint16_t style = 0;
    std::vector<double> col_widths;
    std::vector<double> row_heights;
    std::vector<DocTableCell> cells; ///< row-major, rows*cols
    ObjectProps props{};
    std::uint16_t link = 0xFFFF; ///< v40: its data link (an index into data_links)
    friend bool operator==(const DocTable&, const DocTable&) = default;
};

/// A raster image definition in the serializable IR (the payload lives here, once).
struct DocImageDef {
    std::string source;
    std::vector<std::uint8_t> bytes;
    std::uint32_t pixel_w = 0;
    std::uint32_t pixel_h = 0;
    friend bool operator==(const DocImageDef&, const DocImageDef&) = default;
};

/// A placed raster image in the serializable IR.
struct DocImage {
    std::uint16_t def = 0;
    Vec2 pos;
    double width = 1.0;
    double height = 1.0;
    double rotation = 0.0;
    bool clipped = false;
    double clip_u0 = 0.0;
    double clip_v0 = 0.0;
    double clip_u1 = 1.0;
    double clip_v1 = 1.0;
    ObjectProps props{};
    std::vector<Vec2> clip_polygon; ///< polygonal clip in image fractions (v33), or empty
    friend bool operator==(const DocImage&, const DocImage&) = default;
};

/// A paper-space viewport (v31; see ViewportData).
struct DocViewport {
    Vec2 center;
    double width = 100.0;
    double height = 60.0;
    Vec2 view_center;
    double scale = 1.0;
    bool on = true;
    ObjectProps props{};
    std::vector<std::uint16_t> frozen_layers{}; ///< VPLAYER: layers frozen in this viewport
    bool locked = false;                        ///< MVIEW Lock (v52)
    ViewportShape shape{};                      ///< its boundary; empty: the rectangle (v52)
    friend bool operator==(const DocViewport&, const DocViewport&) = default;
};

/// A complete, serializable 2D drawing: metadata, the layer table, and every
/// entity family with its properties.
struct Document {
    std::uint32_t format_version = kFormatVersion;
    std::string units = "unitless";
    DrawingUnits display_units{}; ///< UNITS: display formats (v25)
    std::vector<TextStyle> text_styles; ///< STYLE table (v26; [0] Standard; not in entity_count)
    std::uint16_t current_text_style = 0;
    std::uint16_t current_dimstyle = 0; ///< v38: the style new dimensions use (DXF $DIMSTYLE)
    std::uint16_t current_table_style = 0; ///< v40: the style new tables use (TABLESTYLE)
    std::vector<MLeaderStyle> mleader_styles{};  ///< v40: MLEADERSTYLE (empty: Standard only)
    std::vector<hatch::Pattern> patterns{};      ///< v40: the drawing's own hatch patterns
    std::uint16_t current_mleader_style = 0;     ///< v40
    bool wipeout_frames = true; ///< WIPEOUTFRAME (v27)
    bool wipeout_frames_plot = true; ///< WIPEOUTFRAME 2 (v40): the frames shown but not plotted
    std::vector<LayerState> layer_states; ///< LAYERSTATE (v40)
    std::vector<LayerGroupFilter> layer_filters{}; ///< v40: the layer group filters
    /// v40: the linetypes loaded beyond the built-in four; v48 (#68): the text in them.
    std::vector<LinetypeDef> linetypes{};
    /// v41: the drawing's own Dashed, Center and Hidden (a file from before has Musa CAD's
    /// former definitions).
    BuiltinLinetypes builtin_linetypes = legacy_builtin_linetypes();
    bool fillmode = true;       ///< FILLMODE (v37)
    std::uint8_t pdmode = 0;    ///< PDMODE (v40): how points are drawn
    double pdsize = 0.0;        ///< PDSIZE (v40): their size (0 or less: on screen)
    Vec2 limits_min{0.0, 0.0};        ///< LIMMIN (v40)
    Vec2 limits_max{420.0, 297.0};    ///< LIMMAX (v40)
    bool limits_on = false;           ///< LIMCHECK (v40)
    Vec2 insbase{0.0, 0.0};           ///< INSBASE (v40): the base point when inserted elsewhere
    std::uint8_t attdisp = 0;   ///< ATTDISP (v28): 0 Normal, 1 ON, 2 OFF
    std::uint8_t image_frame = 1; ///< IMAGEFRAME (v29): 0 hidden, 1 shown and plotted, 2 shown only
    std::vector<Layout> layouts;  ///< the layout tabs (v30); entities refer to them by EntityProps::space
    std::uint8_t active_space = 0; ///< 0 model, else a layout id (v30)
    std::uint64_t handle_seed = 0; ///< HANDSEED (v55): the next handle to give out; 0: not given

    std::vector<Layer> layers{Layer{"0"}}; // layer 0 always present
    std::uint16_t current_layer = 0;
    std::vector<DimStyle> dimstyles{DimStyle{"Standard"}}; // index 0 always present
    double ltscale = 1.0;                                  // global linetype scale (LTSCALE)
    std::string annotation_scale = "1:1";                  // CANNOSCALE (v52)
    double annotation_factor = 1.0;
    ConstraintSet constraints;                             // PARAMETERS, GEOMCONSTRAINT (v52)
    bool psltscale = true;                                 // PSLTSCALE (v36)
    bool msltscale = true;                                 // MSLTSCALE (v36)
    DrawingProps props;                                    // DWGPROPS (v36)
    DrawingTimes times;                                    // TIME (v36)
    std::vector<PageSetup> page_setups;                    // saved PLOT configurations (v11)
    std::vector<NamedView> views;
    Ucs ucs{};                                             ///< the current one (v52)
    std::vector<NamedUcs> named_ucs;                       ///< UCS Named (v52)
    std::vector<TiledViewport> vports;     ///< VPORTS: the model window's tiles (fewer than two = one)
    int vports_active = 0;
    std::vector<VportConfig> saved_vports; ///< VPORTS Save         ///< named views (v24; not in entity_count)
    std::vector<DocGroup> groups;         ///< groups (v24; members by kind + order; not in entity_count)
    std::vector<DocDimRef> dim_refs;      ///< DXF only: written as DIMASSOC objects (#59)
    std::vector<DocHatchRef> hatch_refs;  ///< DXF only: each hatch loop's boundary objects (#41)

    std::vector<DocPoint> points;
    std::vector<DocXline> xlines;        ///< construction lines (v21)
    std::vector<DocEllipse> ellipses;    ///< ellipses / elliptical arcs (v22)
    std::vector<DocLine> lines;
    std::vector<DocCircle> circles;
    std::vector<DocArc> arcs;
    std::vector<DocPolyline> polylines;
    std::vector<DocSpline> splines;
    std::vector<DocText> texts;
    std::vector<DocAttDef> attdefs; ///< ATTDEF entities in model space (v28)
    std::vector<DocDim> dims;
    std::vector<DocLeader> leaders;
    std::vector<DocMText> mtexts;
    std::vector<DocMLeader> mleaders;
    std::vector<DocHatch> hatches;        ///< filled / patterned regions (v14)
    std::vector<DocFcf> fcfs;             ///< GD&T feature control frames (v17)
    std::vector<DocDatum> datums;         ///< GD&T datum feature symbols (v17)
    std::vector<DocImage> images;         ///< placed raster images (v18)
    std::vector<DocViewport> viewports;   ///< paper-space viewports (v31)
    std::vector<DocTable> tables;         ///< tables (v20)
    std::vector<DocMLine> mlines;         ///< multilines (v42)
    std::vector<MLineStyle> mline_styles{MLineStyle{}}; ///< v42: MLSTYLE ([0] STANDARD; not in entity_count)
    std::uint16_t current_mline_style = 0; ///< v42: CMLSTYLE
    std::uint8_t cmljust = 0;              ///< v42: CMLJUST
    double cmlscale = 20.0;                ///< v42: CMLSCALE
    std::vector<TableStyle> table_styles; ///< table-style table (not in entity_count)
    std::vector<DataLink> data_links;     ///< v40: DATALINK
    std::vector<DocImageDef> image_defs;  ///< image-definition table (not in entity_count)
    std::vector<DocInsert> inserts;        ///< model-space block references
    std::vector<DocBlockDef> block_defs;   ///< block-definition table (not in entity_count)

    [[nodiscard]] std::size_t entity_count() const noexcept {
        return points.size() + xlines.size() + ellipses.size() + lines.size() + circles.size() +
               arcs.size() +
               polylines.size() +
               splines.size() + texts.size() + attdefs.size() + dims.size() + leaders.size() + mtexts.size() +
               mleaders.size() + hatches.size() + inserts.size() + fcfs.size() + datums.size() +
               images.size() + viewports.size() + tables.size() + mlines.size();
    }
    [[nodiscard]] bool empty() const noexcept { return entity_count() == 0; }

    friend bool operator==(const Document&, const Document&) = default;
};

/// Reads every live entity out of a store into a Document (geometry thread).
/// Every entity's properties in a Document (or a DocBlockDef), list by list: `fn(key, index,
/// props)`, the key naming the list as the drawing file's XPROPS and DRAWORDER records do.
template <class Doc, class Fn>
void for_each_entity_props(Doc& doc, Fn&& fn) {
    const auto each = [&](const char* key, auto& list) {
        for (std::size_t i = 0; i < list.size(); ++i) {
            if constexpr (requires { list[i].text.props; }) {
                fn(key, i, list[i].text.props); // an attribute definition's are its text's
            } else {
                fn(key, i, list[i].props);
            }
        }
    };
    if constexpr (requires { doc.points; }) {
        each("POINT", doc.points);
        each("XLINE", doc.xlines);
        each("ELLIPSE", doc.ellipses);
    }
    each("LINE", doc.lines);
    each("CIRCLE", doc.circles);
    each("ARC", doc.arcs);
    each("POLYLINE", doc.polylines);
    if constexpr (requires { doc.splines; }) {
        each("SPLINE", doc.splines);
    }
    each("TEXT", doc.texts);
    each("ATTDEF", doc.attdefs);
    if constexpr (requires { doc.dims; }) {
        each("DIM", doc.dims);
        each("LEADER", doc.leaders);
    }
    each("MTEXT", doc.mtexts);
    if constexpr (requires { doc.mleaders; }) {
        each("MLEADER", doc.mleaders);
        each("HATCH", doc.hatches);
        each("FCF", doc.fcfs);
        each("DATUM", doc.datums);
        each("IMAGE", doc.images);
        each("VIEWPORT", doc.viewports);
        each("TABLE", doc.tables);
        each("MLINE", doc.mlines);
    }
    each("INSERT", doc.inserts);
}

[[nodiscard]] Document document_from_store(const GeometryStore& store);

/// Where entity `h` is in the Document document_from_store makes of `store`: its index
/// among the entities of its kind.
[[nodiscard]] std::uint32_t document_index(const GeometryStore& store, EntityHandle h);

/// Adds all of a Document's entities to a store. The caller is responsible for
/// clearing the store first (and rebuilding any spatial index afterwards).
void populate_store(GeometryStore& store, const Document& doc);

} // namespace musacad::core::io
