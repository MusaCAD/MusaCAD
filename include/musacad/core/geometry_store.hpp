// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include "musacad/core/drawing_props.hpp"
#include "musacad/core/center_object.hpp"
#include "musacad/core/dynamic_block.hpp"
#include "musacad/core/entity_handle.hpp"
#include "musacad/core/generational_arena.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/core/insert_clip.hpp"
#include "musacad/core/viewport_shape.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/mtext_block.hpp"
#include "musacad/core/table_types.hpp"
#include "musacad/core/entity_group.hpp"
#include "musacad/core/named_view.hpp"
#include "musacad/core/tiled_viewport.hpp"
#include "musacad/core/layout.hpp"
#include "musacad/core/linetype.hpp"
#include "musacad/core/mline.hpp"
#include "musacad/core/page_setup.hpp"
#include "musacad/core/text_style.hpp"
#include "musacad/core/constraints.hpp"
#include "musacad/core/ucs.hpp"
#include "musacad/core/units.hpp"
#include "musacad/core/properties.hpp"
#include "musacad/core/spline_fit.hpp"

namespace musacad::core {

class IFontEngine;
class IImageDecoder;

// ---------------------------------------------------------------------------
// Per-primitive SoA records. Fixed-size primitives store their data inline;
// variable-length primitives (polyline, spline) store an (offset, count) view
// into a shared contiguous vertex pool.
// ---------------------------------------------------------------------------

// Every primitive carries an EntityProps column (layer ref + ByLayer/override
// colour, linetype, lineweight). Defaults to layer 0, fully ByLayer.
struct PointData {
    Vec2 p;
    EntityProps props{};
};

struct LineData {
    Vec2 a;
    Vec2 b;
    EntityProps props{};
};

struct CircleData {
    Vec2 center;
    double radius;
    EntityProps props{};
};

/// Arc on a circle, swept counter-clockwise from start_angle to end_angle
/// (radians). end_angle may exceed start_angle; the kernel normalises the sweep.
struct ArcData {
    Vec2 center;
    double radius;
    double start_angle;
    double end_angle;
    EntityProps props{};
};

struct PolylineData {
    static constexpr std::uint32_t kNoBulges = 0xFFFFFFFFu; ///< all segments straight

    std::uint32_t offset; ///< first vertex index in the polyline vertex pool
    std::uint32_t count;  ///< number of vertices
    std::uint32_t bulge_offset = kNoBulges; ///< first of `count` bulges, or kNoBulges
    bool closed;
    EntityProps props{};
    /// Widths (PLINE Width / Halfwidth): the first of 2 * `count` values in the width
    /// pool, two per vertex (the start and the end width of the segment leaving it), or
    /// kNoWidths for a plain polyline. See polyline_width.hpp.
    static constexpr std::uint32_t kNoWidths = 0xFFFFFFFFu;
    std::uint32_t width_offset = kNoWidths;
    /// Elevation and thickness (DXF 38 / 39): kept and round-tripped; the view is 2D.
    double elevation = 0.0;
    double thickness = 0.0;
    /// Linetype generation (PEDIT Ltype gen, DXF 70 bit 128): the dash pattern runs on
    /// across the vertices; off, it starts again at each one. On unless set off.
    bool ltype_gen = true;
    /// PEDIT Fit or Spline (DXF POLYLINE 70 bits 2 and 4, curve type 75): 0 none, 1 Fit's
    /// arcs, 5 a quadratic and 6 a cubic B-spline. The vertices drawn are the fit's; the frame
    /// -- the vertices placed -- is kept (`frame_count` from `frame_offset` in the vertex pool)
    /// for Decurve, the grips and the vertex editor.
    std::uint8_t fit = 0;
    static constexpr std::uint32_t kNoFrame = 0xFFFFFFFFu;
    std::uint32_t frame_offset = kNoFrame;
    std::uint32_t frame_count = 0;
    /// PEDIT Edit vertex Tangent: a direction (radians; NaN for none) per vertex placed -- the
    /// frame's when fitted -- from `tangent_offset` in the tangent pool, or kNoTangents.
    static constexpr std::uint32_t kNoTangents = 0xFFFFFFFFu;
    std::uint32_t tangent_offset = kNoTangents;
};

struct SplineData {
    std::uint32_t offset; ///< first control point in the spline pool
    std::uint32_t count;  ///< number of control points
    std::uint32_t degree;
    EntityProps props{};
    /// The spline's own knots (count + degree + 1 of them in the knot pool), or kNoKnots for
    /// the clamped uniform ones a spline drawn here has: a spline from an AutoCAD drawing
    /// keeps its knots, and so does each piece of a trimmed or broken one.
    static constexpr std::uint32_t kNoKnots = 0xFFFFFFFFu;
    std::uint32_t knot_offset = kNoKnots;
    /// A spline by fit points: its fit data (GeometryStore::fit_of), or kNoFit.
    static constexpr std::uint32_t kNoFit = 0xFFFFFFFFu;
    std::uint32_t fit_index = kNoFit;
};

/// Single-line text. The string lives in a shared char pool (offset, len) like
/// polyline vertices -- no fat inline buffer on the per-entity struct.
struct TextData {
    Vec2 pos;                  ///< insertion point (justification anchor, on the baseline)
    double height = 1.0;
    double rotation = 0.0;     ///< radians, CCW
    std::uint8_t justify = 0;  ///< text::TextJustify (0 left, 1 center, 2 right, ... 14)
    /// The text's own generation flags (DXF 71): 2 backward, 4 upside down. Kept here, in the
    /// byte after `justify`, so that TextData does not grow.
    std::uint8_t gen = 0;
    std::uint16_t font = 0;    ///< index into the store's font table (0 = Standard/stroke)
    std::uint16_t style = 0;   ///< index into the text-style table (0 = Standard)
    std::uint32_t str_offset = 0;
    std::uint32_t str_len = 0;
    EntityProps props{};
    /// Aligned and Fit: the second end of the baseline (`pos` is the first).
    Vec2 align{};
    /// The text's own width factor (DXF 41), on top of its style's.
    double width_factor = 1.0;
};

/// ATTDEF (attribute definition). A text-like entity that shows its TAG in model
/// space and becomes an attribute of the block it is defined into (BLOCK); an INSERT
/// of that block then carries a value per attribute. `text` holds the placement, font,
/// style and props, with the tag as its content; the prompt and default value live in
/// the same char pool.
struct AttDefData {
    TextData text;
    std::uint32_t prompt_offset = 0;
    std::uint32_t prompt_len = 0;
    std::uint32_t def_offset = 0;
    std::uint32_t def_len = 0;
    std::uint8_t flags = 0; ///< kAttInvisible | kAttConstant | kAttVerify | kAttPreset
};
inline constexpr std::uint8_t kAttInvisible = 1; ///< the value is not displayed
inline constexpr std::uint8_t kAttConstant = 2;  ///< always the default; INSERT does not ask
inline constexpr std::uint8_t kAttVerify = 4;    ///< INSERT asks to confirm the value
inline constexpr std::uint8_t kAttPreset = 8;    ///< INSERT takes the default without asking

/// A composite dimension. The measured value is COMPUTED from the definition
/// points (a, b) -- never baked -- so editing them updates the dimension. `line_pt`
/// positions the dimension line; `style` indexes the dimstyle table. DimType lives
/// in properties.hpp.
///
/// Text decoration (prefix / suffix / tolerance) qualifies the value without ever
/// replacing it: a dimension still cannot lie about the geometry. The two strings
/// live in the shared char pool as (offset, len) -- TextData's pattern, no fat inline
/// buffer -- and are expanded through substitute_text_codes at layout time, so
/// "%%c200 H7" and "6X" work with no dimension-specific code.
struct DimData {
    DimType type = DimType::Linear;
    Vec2 a;       ///< first definition point
    Vec2 b;       ///< second definition point
    Vec2 line_pt; ///< a point the dimension line passes through (placement)
    std::uint16_t style = 0;
    EntityProps props{};
    DimOverrides overrides{}; ///< per-dimension style overrides (ByStyle by default)
    DimTolerance tol{};       ///< tolerance mode + deviations (None by default)
    std::uint32_t prefix_offset = 0; ///< prefix string in the shared char pool
    std::uint32_t prefix_len = 0;
    std::uint32_t suffix_offset = 0; ///< suffix string in the shared char pool
    std::uint32_t suffix_len = 0;
    /// AutoCAD's text OVERRIDE (issue #20), in the shared char pool. Empty = derive the
    /// label from the measurement. `<>` inside it expands to the measured value, so
    /// "<> H7" tracks the geometry. The measurement is still computed either way -- an
    /// override can always be inspected and removed.
    std::uint32_t override_offset = 0;
    std::uint32_t override_len = 0;
    /// Displacement of the label from its DERIVED position (issue #21), in the text's
    /// own frame: x along the baseline, y along baseline->cap. (0,0) = derived, which is
    /// what every existing drawing loads as. Stored rather than baked, so the automatic
    /// ISO 129-1 fit (#12) still runs and the value stays measured.
    Vec2 text_offset{};
    /// One extra datum the newer types need (v23): the ordinate axis (0 = X, 1 = Y), a
    /// jogged dimension's jog position along its line (0..1), or an arc-length
    /// dimension's end angle in radians. A LINEAR dimension's line angle (v38, DXF 50),
    /// kept in (0, pi] -- horizontal is pi -- by linear_dim_aux; 0 there is a linear
    /// dimension from before v38, measured along the axis its points differ most on.
    /// An ANGULAR dimension's arc radius (v38): the angle is then the counter-clockwise
    /// sweep from ray 1 (b) to ray 2 (line_pt), up to a full turn; 0 there is one from
    /// before, the smaller angle between the rays. Zero for the other classic types.
    double aux = 0.0;
    /// The label's angle (the Angle option, DIMTEDIT Angle; DXF 53), in radians from the x
    /// axis (v39). 0 = as the dimension lays it out: along its line, upright on angular ones.
    double text_angle = 0.0;
    /// An arc-length dimension's Leader option (v39): a radial leader from the text to the arc.
    bool arc_leader = false;
    /// Not associative (DIMASSOC 1 when drawn, DIMDISASSOCIATE): it does not follow the
    /// objects its points are on when they are moved or reshaped (#59).
    bool unassoc = false;
    std::uint16_t brk_count = 0;  ///< DIMBREAK: its breaks, pairs in the dim-break pool
    std::uint32_t brk_offset = 0; ///< (in the padding after arc_leader: the size stays 240)
    /// DIMEDIT Oblique (v39, DXF 52): a linear or aligned dimension's extension lines at this
    /// angle (radians from the x axis) instead of square to the dimension line; 0 = square.
    double oblique = 0.0;
    /// DIMJOGLINE (v40): where a linear or aligned dimension's line has its jog, 0..1 from
    /// the first extension line to the second; negative: no jog.
    double jog = -1.0;
    /// DIMINSPECT (v40): 0, none; else the value is an inspection dimension -- 1 framed with
    /// round ends, 2 with angular ends, 3 unframed. Its label (left of the value) and its
    /// inspection rate (right of it) are in the shared char pool; either may be empty.
    std::uint8_t inspect = 0;
    /// Flip Arrow (the dimension grip menu): bit 0 the first arrowhead, bit 1 the second,
    /// turned to the other side of its extension line (linear and aligned dimensions).
    std::uint8_t flip = 0;
    std::uint32_t inspect_label_offset = 0;
    std::uint32_t inspect_label_len = 0;
    std::uint32_t inspect_rate_offset = 0;
    std::uint32_t inspect_rate_len = 0;
    /// An ORDINATE dimension's origin (v41, DXF 10): its value is the feature's X or Y from
    /// this point -- the UCS origin AutoCAD measured from, or QDIM's datum point. (0,0) for
    /// one from before.
    Vec2 origin{};
    /// (Its `oblique` is the angle of the UCS it was drawn in: the axes it measures along.)

    /// Grip index of the label. Deliberately outside the contiguous def-point/foot range
    /// so adding grips to any dimension type can never collide with it.
    static constexpr std::uint32_t kTextGripIndex = 100;
};

/// A quick leader: an arrowhead at `tip`, a leader line to `knee`, and a text
/// label anchored at `knee`. Shares the dimstyle arrow + the stroke font.
struct LeaderData {
    Vec2 tip;              ///< arrowhead point (what the leader points at)
    Vec2 knee;            ///< landing / text anchor
    double text_height = 2.5;
    std::uint16_t style = 0; ///< dimstyle (for arrow type/size + colours)
    std::uint16_t font = 0;  ///< index into the store's font table (0 = Standard/stroke)
    std::uint32_t str_offset = 0;
    std::uint32_t str_len = 0;
    EntityProps props{};
    DimOverrides overrides{}; ///< per-leader arrow override (only the arrow bits used; ByStyle default)
};

/// Multi-line paragraph text (MTEXT): a formatting block + layer properties.
struct MTextData {
    MTextBlock text;
    EntityProps props{};
};

/// An editable leader (QLEADER): a leader polyline (vertices in the shared pool;
/// vertex 0 is the arrow tip, the last is the landing) drawn with a dimstyle
/// arrow, plus an OWNED paragraph-text label (the same MTextBlock + layout as
/// MTEXT -- no text fork). Ownership is the association: moving the leader moves
/// the text; there is no cross-entity reference to dangle.
struct MLeaderData {
    std::uint32_t vtx_offset = 0; ///< first leader vertex in the polyline pool
    std::uint32_t vtx_count = 0;  ///< number of leader vertices (>= 1)
    std::uint16_t style = 0;      ///< dimstyle (arrow type/size + colours)
    std::uint8_t leader_flags = 0; ///< the leader's form, LeaderForm bits
    /// MLEADEREDIT's added leaders: their arrowhead points (`extra_count` of them in the
    /// polyline pool from `extra_offset`), each leader straight from there to where the
    /// leader meets its landing (mleader_attach). In the padding before `text`.
    std::uint8_t extra_count = 0;
    std::uint32_t extra_offset = 0;
    MTextBlock text;              ///< the attached label (computed layout)
    EntityProps props{};
    DimOverrides overrides{}; ///< per-leader arrow override (only the arrow bits used; ByStyle default)
    std::uint16_t mlstyle = 0; ///< the multileader style it was drawn with (MLEADERSTYLE): a changed style redraws it
    /// Block content (#61): `content` 1 shows block `block` instead of text -- at text.pos,
    /// scaled by text.height, turned by text.rotation -- its attribute values in the text,
    /// 0x1F between them. MLEADERCOLLECT's collected blocks are items of the text, 0x1E
    /// between them, laid out by `collect`: 0 in a row, 1 in a column, n >= 2 in rows of n.
    std::uint16_t block = 0;
    std::uint8_t content = 0;
    std::uint8_t collect = 0;
};

/// Where a multileader's added leaders meet it: the start of its landing (its last segment,
/// marked so or level), else its last point.
[[nodiscard]] inline Vec2 mleader_attach(std::span<const Vec2> v, std::uint8_t flags) noexcept {
    if (v.empty()) {
        return {};
    }
    const std::size_t n = v.size();
    const bool landing = n >= 2 && ((flags & LeaderForm::kLanding) != 0 ||
                                    (n >= 3 && std::abs(v[n - 1].y - v[n - 2].y) < 1e-9));
    return landing ? v[n - 2] : v[n - 1];
}

/// A HATCH: a filled/patterned region bounded by one or more CLOSED loops (the first
/// loop is the outer boundary; the rest are islands/holes). Loop vertices live in the
/// shared hatch vertex pool (contiguous, all loops back-to-back); the per-loop vertex
/// counts live in a parallel pool (so a loop's vertices are a subspan). The pattern
/// is a NAME (in the string pool; "SOLID" = filled) plus scale/angle/origin. The fill
/// or pattern geometry is COMPUTED at snapshot time (derived-not-baked) -- the store
/// keeps only the boundary + pattern parameters.
struct HatchData {
    std::uint32_t vtx_offset = 0;   ///< first loop vertex in hatch_vtx_pool_
    std::uint32_t vtx_count = 0;    ///< total vertices across all loops
    std::uint32_t loop_offset = 0;  ///< first per-loop length in hatch_loop_lens_
    std::uint32_t loop_count = 0;   ///< number of loops (>= 1; loop 0 = outer)
    std::uint32_t str_offset = 0;   ///< pattern name in the string pool
    std::uint32_t str_len = 0;
    double pattern_scale = 1.0;
    double pattern_angle = 0.0; ///< radians, CCW
    Vec2 pattern_origin{};
    EntityProps props{};
    /// GRADIENT pattern: the second colour (the first is the entity's own colour); the
    /// fill runs from the first to the second along pattern_angle.
    Rgb color2{};
    /// Not associative (HPASSOC 0 when made, DXF 71 = 0): it does not follow its boundary
    /// when the boundary is moved or reshaped (#41).
    bool unassoc = false;
    /// Made with MEASUREMENT 1: a standard pattern is acadiso.pat's, 25.4 times the size of
    /// acad.pat's (GeometryStore::hatch_pattern_scale). In the padding after `unassoc`.
    bool iso = false;
};

/// One cell of a feature control frame. A cell is TEXT -- the characteristic symbol,
/// the tolerance value, or a datum reference -- held in the shared char pool exactly
/// like every other string in the store. The GD&T *meaning* comes from the cell's
/// position (cell 0 is the characteristic) and from the symbols the stroke font now
/// carries (issue #9), so a cell needs no per-cell semantic tag and no second alphabet.
struct FcfCell {
    std::uint32_t str_offset = 0;
    std::uint32_t str_len = 0;
    friend bool operator==(const FcfCell&, const FcfCell&) = default;
};

/// A feature control frame (GD&T). An ordered, VARIABLE-LENGTH cell list held as an
/// (offset, count) view into a shared cell pool -- the polyline/spline pattern -- plus
/// an insertion point, rotation, a dimstyle index and per-entity overrides.
///
/// Borders, dividers, glyphs and cell rectangles are DERIVED from the text height by
/// compute_fcf_geometry at snapshot time, never baked, so editing the dimstyle re-lays
/// every frame out. Sharing DIMSTYLE + DimOverrides with dimensions and leaders is the
/// point of the issue: GD&T annotation matches the drawing's dimensions automatically.
struct FcfData {
    std::uint32_t cell_offset = 0; ///< first cell in the shared FCF cell pool
    std::uint32_t cell_count = 0;  ///< number of cells (>= 1)
    Vec2 pos;                      ///< insertion point: left edge, on the frame's baseline
    double rotation = 0.0;         ///< radians, CCW
    std::uint16_t style = 0;       ///< dimstyle (text height, colours, lineweight)
    EntityProps props{};
    DimOverrides overrides{}; ///< per-frame overrides (the same machinery dimensions use)
};

/// A datum feature symbol: the boxed datum letter, a leader from the box to the
/// feature, and the FILLED triangle that touches it. `tip` is the triangle point;
/// `pos` anchors the box. Like the frame, all of its geometry is derived from the
/// text height at snapshot time.
/// A construction line (AutoCAD XLINE / RAY). Stored as a base point and a UNIT
/// direction; `ray` makes it semi-infinite (extends only in +dir). It has no finite
/// extent, so it is excluded from the spatial index and from ZOOM Extents, and the
/// renderer clips it to the viewport each frame -- exactly AutoCAD's treatment.
struct XlineData {
    Vec2 base;
    Vec2 dir{1.0, 0.0}; ///< unit direction
    bool ray = false;   ///< false = XLINE (both ways), true = RAY (+dir only)
    EntityProps props{};
};

/// An ellipse or elliptical arc (AutoCAD ELLIPSE). Centre, MAJOR half-axis vector (its
/// length is the major radius, its direction the rotation), minor/major RATIO in (0,1],
/// and a counter-clockwise parameter range (full = 0..2pi). Everything drawn is derived
/// from these through core/ellipse.hpp; the DXF ELLIPSE entity has the same fields.
struct EllipseData {
    Vec2 center;
    Vec2 major{1.0, 0.0};
    double ratio = 1.0;
    double start = 0.0;
    double end = kTwoPi;
    EntityProps props{};
};

struct DatumData {
    Vec2 tip;                     ///< the point on the feature (triangle apex)
    Vec2 pos;                     ///< box anchor (left edge, on the box's baseline)
    double rotation = 0.0;        ///< radians, CCW (rotates the box, not the leader)
    std::uint16_t style = 0;      ///< dimstyle
    std::uint32_t str_offset = 0; ///< the datum letter(s), in the shared char pool
    std::uint32_t str_len = 0;
    EntityProps props{};
    DimOverrides overrides{};
};

/// A TABLE: a grid of cells with stored column widths and row heights, plus an insertion
/// point, rotation and a table-style index. Borders, grid lines, cell rectangles and text
/// placement are all DERIVED by compute_table_geometry -- never baked -- so a style edit
/// re-lays out every table on the next snapshot.
///
/// The insertion point is the table's TOP-left corner, because that is the corner a
/// drafter places and the direction rows grow from (AutoCAD's behaviour).
struct TableData {
    std::uint32_t cell_offset = 0; ///< first cell in the shared table-cell pool
    std::uint32_t size_offset = 0; ///< first entry in the shared size pool:
                                   ///< `cols` widths followed by `rows` heights
    std::uint16_t rows = 0;
    std::uint16_t cols = 0;
    bool has_title = false;  ///< row 0 is a title row (title text height, merged across)
    bool has_header = false; ///< the row after any title is a header row
    Vec2 pos;                ///< insertion point: the table's TOP-left corner
    double rotation = 0.0;   ///< radians, CCW
    std::uint16_t style = 0; ///< index into the table-style table
    EntityProps props{};
    std::uint16_t link = 0xFFFF; ///< index into the data-link table (DATALINK); 0xFFFF: none
};

/// A raster image DEFINITION, held in a table on the store parallel to the layer /
/// dimstyle / block-definition tables. N placements of one logo are N small entities
/// plus ONE definition -- the BLOCKDEF/INSERT shape -- which gives dedup and one place
/// for the payload.
///
/// The payload is either an external `source` path resolved RELATIVE TO THE DRAWING, or
/// base64 bytes embedded in the file so a .musa stays self-contained. Both are supported
/// because they trade off differently for version control and for sharing.
///
/// `version` bumps whenever the payload changes, so a renderer-side texture cache keyed
/// by definition index knows when to re-upload. Decoded pixels are NOT stored here.
/// The largest raster payload IMAGEATTACH will embed in a drawing (bigger images are
/// attached by path so a .musa never balloons past what a text file should be).
inline constexpr std::size_t kMaxEmbeddedImageBytes = 8u << 20;

struct ImageDef {
    std::string source;              ///< external path (relative to the drawing) or ""
    std::vector<std::uint8_t> bytes; ///< embedded ENCODED bytes (PNG/JPEG), or empty
    std::uint32_t pixel_w = 0;       ///< as decoded; 0 until the decoder has run
    std::uint32_t pixel_h = 0;
    std::uint32_t version = 1;       ///< bumped on payload change (texture-cache key)
    friend bool operator==(const ImageDef&, const ImageDef&) = default;
};

/// A paper-space viewport (MVIEW): a rectangle on the sheet, in paper millimetres,
/// showing model space around `view_center` at `scale` (paper millimetres per model
/// unit). What it shows is DERIVED at snapshot time from the model entities -- nothing
/// is copied into the layout. `on` = false keeps the frame and hides the view.
struct ViewportData {
    Vec2 center;
    double width = 100.0;
    double height = 60.0;
    Vec2 view_center;
    double scale = 1.0;
    bool on = true;
    EntityProps props{};
    /// Layers frozen in THIS viewport only (VPLAYER): the model seen through it hides
    /// them; other viewports and model space itself are unaffected.
    std::vector<std::uint16_t> frozen_layers{};
    bool locked = false;     ///< its scale and view stay as they are (MVIEW Lock)
    ViewportShape shape{};   ///< its boundary; empty: the rectangle
};

/// A placed raster image: a definition index plus a transform and an optional clip.
/// Its quad is DERIVED from these by resolve_image_quad -- never baked -- so the same
/// rule the rest of the model follows applies here too.
///
/// `clip_*` are FRACTIONS of the image (0..1, u right, v down from the top-left), so a
/// clip survives the image being resized or its definition being re-pointed at a
/// different-resolution file.
struct ImageData {
    std::uint16_t def = 0;   ///< index into the image-definition table
    Vec2 pos;                ///< insertion point (bottom-left corner of the quad)
    double width = 1.0;      ///< drawing units
    double height = 1.0;     ///< drawing units
    double rotation = 0.0;   ///< radians, CCW about `pos`
    bool clipped = false;
    double clip_u0 = 0.0;    ///< clip rectangle in image fractions
    double clip_v0 = 0.0;
    double clip_u1 = 1.0;
    double clip_v1 = 1.0;
    EntityProps props{};
    /// A polygonal clip boundary (image fractions, 3+ points) in the shared vertex
    /// pool; count 0 = the rectangle above. The rectangle is kept as the polygon's
    /// bounding box, so bounds, the placed quad and the UV rectangle stay valid.
    std::uint32_t clip_offset = 0;
    std::uint32_t clip_count = 0;
};

// ---------------------------------------------------------------------------
// Blocks. A block DEFINITION is a named, self-contained collection of geometry
// (kept in the block-definition table, parallel to the layer table -- NOT in the
// model-space arenas, so it never appears in snapshot/pick/all_live on its own).
// A model-space INSERT references a definition by index and carries a transform;
// its geometry is resolved (definition x transform) at snapshot, never baked.
// ---------------------------------------------------------------------------

/// A model-space block reference (its own arena). `block` indexes the block table.
struct InsertData {
    InsertData() = default;
    InsertData(std::uint16_t block_index, Vec2 at, double sx = 1.0, double sy = 1.0, double turned = 0.0,
               EntityProps own = {})
        : block(block_index), pos(at), scale_x(sx), scale_y(sy), rotation(turned), props(own) {}
    std::uint16_t block = 0; ///< index into the block-definition table
    std::uint32_t clip = 0;  ///< XCLIP: which of the store's clips, from 1 (GeometryStore::clip_of); 0 = none
    Vec2 pos;                ///< insertion point (world)
    double scale_x = 1.0;
    double scale_y = 1.0;
    double rotation = 0.0; ///< radians, CCW
    EntityProps props{};   ///< the insert's own layer/colour (ByBlock source for members)
    /// Attribute values, one per definition attdef in order, packed in the char pool
    /// with 0x1F (unit separator) between them (see insert_attribs). Empty = defaults.
    std::uint32_t attr_offset = 0;
    std::uint32_t attr_len = 0;
};

/// A reference inside a block. It has its attribute values and its clip itself, as the pools the
/// ones above are in belong to one drawing, and blocks are copied from drawing to drawing.
struct BlockInsert : InsertData {
    BlockInsert() = default;
    BlockInsert(const InsertData& placed, std::vector<std::string> values = {},
                std::shared_ptr<const InsertClip> shown = {})
        : InsertData(placed), attribs(std::move(values)), clip(std::move(shown)) {
        InsertData::clip = 0;
        attr_offset = 0;
        attr_len = 0;
    }
    std::vector<std::string> attribs; ///< one per definition attdef; empty = defaults
    std::shared_ptr<const InsertClip> clip; ///< XCLIP: the part that shows; null = all
};

// Self-contained block-content primitives (pool-free, unlike the model-space
// records that index shared pools). LineData/CircleData/ArcData are already
// self-contained, so they are reused directly.
struct BlockPolyline {
    std::vector<Vec2> verts;
    std::vector<double> bulges; ///< empty (all straight) or same length as verts
    bool closed = false;
    EntityProps props{};
    std::vector<double> widths = {}; ///< empty, or two per vertex (polyline_width.hpp)
    double elevation = 0.0;
    double thickness = 0.0;
};
struct BlockText {
    Vec2 pos;
    double height = 1.0;
    double rotation = 0.0;
    std::uint8_t justify = 0;
    std::string content;
    EntityProps props{};
    Vec2 align{};
    double width_factor = 1.0;
    std::uint8_t gen = 0; ///< the text's own generation flags (DXF 71)
};
struct BlockMText {
    MTextBlock block; ///< str_offset/str_len ignored; content is inline
    std::string content;
    EntityProps props{};
};
/// An attribute definition inside a block: where the value is drawn (`text`, whose
/// content is unused), the tag, the INSERT prompt, the default value and the modes.
struct BlockAttDef {
    BlockText text;
    std::string tag;
    std::string prompt;
    std::string def;
    std::uint8_t flags = 0;
};

/// The geometry of a block definition. Inserts may nest (a block placing other
/// blocks); resolution composes transforms with a depth guard.
/// A hatch inside a block definition, in the definition's own coordinates. Held whole
/// (no pools): a definition is read far more than it changes, and the fill or pattern is
/// made when the block is drawn, like a model-space hatch's.
struct BlockHatch {
    std::vector<std::vector<Vec2>> loops; ///< closed boundaries; loop 0 outer
    std::string pattern_name = "SOLID";
    double pattern_scale = 1.0;
    double pattern_angle = 0.0; ///< radians, CCW
    Vec2 pattern_origin{};
    EntityProps props{};
    Rgb color2{};     ///< GRADIENT: the second colour
    bool iso = false; ///< HatchData::iso
};

struct BlockContent {
    std::vector<LineData> lines;
    std::vector<CircleData> circles;
    std::vector<ArcData> arcs;
    std::vector<BlockPolyline> polylines;
    std::vector<BlockText> texts;
    std::vector<BlockMText> mtexts;
    std::vector<BlockAttDef> attdefs; ///< attributes (ATTDEF), in prompt order
    std::vector<BlockInsert> inserts; ///< nested block references
    std::vector<BlockHatch> hatches; ///< fills and patterns (v46)
    std::vector<MLineData> mlines;   ///< multilines (v49), in the drawing's multiline styles
    /// The objects' handles, a list for each list above, in the same order. One that is short or
    /// has a 0 is an object without a handle yet: the store gives it one when it holds the block.
    struct Handles {
        std::vector<std::uint64_t> lines, circles, arcs, polylines, texts, mtexts, attdefs, inserts, hatches, mlines;
    } handles;
};

/// The names of blocks and layers are compared without regard to case, as AutoCAD compares
/// them; each keeps the spelling it was made with.
[[nodiscard]] inline bool same_table_name(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; };
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

/// A named block definition + its base point (the local origin INSERTs align to).
struct BlockDef {
    std::string name;
    Vec2 base{0.0, 0.0};
    BlockContent content;
    /// XREF: the drawing this definition is read from (relative to the host drawing's
    /// folder when inside it, else absolute); "" for an ordinary block. The content is
    /// the last read copy, re-read on open and on XREF Reload.
    std::string xref_path;
    static constexpr std::uint8_t kXrefOverlay = 1;  ///< not passed on to a drawing this one is attached to
    static constexpr std::uint8_t kXrefUnloaded = 2; ///< kept, but not read: it has no content
    std::uint8_t xref_flags = 0;
    /// The block's units (an INSUNITS code; 0 unitless): an insert of it is scaled from
    /// them to the drawing's, as AutoCAD's Block unit scales it.
    std::uint8_t units = 0;
    /// Its parameters, actions and visibility states, when it is a dynamic block.
    DynamicBlock dynamic{};
    /// An anonymous block that shows a dynamic block with values of a reference's own: the
    /// dynamic block's name, and the values.
    std::string dynamic_of{};
    ParameterValues dynamic_values{};
    /// A region (REGION): an anonymous block of the closed polylines that bound it.
    bool region = false;
    CenterObject center{}; ///< a centre mark or centre line
};

/// Structure-of-Arrays geometry storage. Each primitive kind lives in its own
/// GenerationalArena; variable-length vertex data lives in shared pools. All
/// access is non-virtual.
///
/// Note (Phase 2): removing a polyline/spline frees its arena slot but leaves
/// its vertices in the pool, so other handles' (offset, count) views stay
/// valid. Pool compaction is a future optimisation.
class GeometryStore {
public:
    // --- creation (props default to layer 0, fully ByLayer) -----------------
    EntityHandle add_point(Vec2 p, EntityProps props = {});
    /// A construction line through `base` along unit `dir`; `ray` = semi-infinite.
    EntityHandle add_xline(Vec2 base, Vec2 dir, bool ray, EntityProps props = {});
    EntityHandle add_mline(MLineData m);
    /// An ellipse / elliptical arc; ratio is clamped to (0,1], a full range is 0..2pi.
    EntityHandle add_ellipse(Vec2 center, Vec2 major, double ratio, double start, double end,
                             EntityProps props = {});
    EntityHandle add_line(Vec2 a, Vec2 b, EntityProps props = {});
    EntityHandle add_circle(Vec2 center, double radius, EntityProps props = {});
    EntityHandle add_arc(Vec2 center, double radius, double start_angle, double end_angle,
                         EntityProps props = {});
    EntityHandle add_polyline(std::span<const Vec2> vertices, bool closed, EntityProps props = {});
    /// Polyline with per-vertex arc bulges (b = tan(theta/4); 0 = straight). `bulges`
    /// must be empty (all straight) or the same length as `vertices`.
    EntityHandle add_polyline(std::span<const Vec2> vertices, std::span<const double> bulges,
                              bool closed, EntityProps props = {});
    /// ... and with widths (empty, or two per vertex), an elevation and a thickness.
    EntityHandle add_polyline(std::span<const Vec2> vertices, std::span<const double> bulges,
                              bool closed, EntityProps props, std::span<const double> widths,
                              double elevation, double thickness);
    EntityHandle add_spline(std::span<const Vec2> control_points, std::uint32_t degree,
                            EntityProps props = {}, std::span<const double> knots = {});
    EntityHandle add_text(Vec2 pos, double height, double rotation, std::uint8_t justify,
                          std::string_view content, EntityProps props = {}, std::uint16_t font = 0,
                          std::uint16_t style = 0);
    /// `prefix`/`suffix` are copied into the shared char pool; they and `tol` decorate
    /// the MEASURED value, never replace it.
    /// Sets the extra datum of a dimension (see DimData::aux); false if `h` is not one.
    bool set_dim_aux(EntityHandle h, double aux) noexcept;
    /// The label's angle and the arc-length leader (DimData::text_angle, ::arc_leader).
    bool set_dim_text(EntityHandle h, double text_angle, bool arc_leader) noexcept;
    bool set_dim_oblique(EntityHandle h, double oblique) noexcept;
    bool set_dim_jog(EntityHandle h, double jog) noexcept;
    bool set_dim_unassoc(EntityHandle h, bool unassoc) noexcept;
    bool set_dim_flip(EntityHandle h, std::uint8_t flip) noexcept;
    bool set_dim_origin(EntityHandle h, Vec2 origin) noexcept;
    bool set_mleader_flags(EntityHandle h, std::uint8_t flags) noexcept;
    /// MLEADEREDIT: the multileader's added leaders, by their arrowhead points (at most 255).
    bool set_mleader_extra(EntityHandle h, std::span<const Vec2> tips);
    /// The multileader style a multileader follows (an index into mleader_styles()).
    bool set_mleader_mlstyle(EntityHandle h, std::uint16_t style) noexcept;
    bool set_hatch_unassoc(EntityHandle h, bool unassoc) noexcept;
    bool set_hatch_iso(EntityHandle h, bool iso) noexcept;
    /// The scale a hatch's pattern is drawn at: its own, times 25.4 for a standard pattern
    /// made with MEASUREMENT 1 (acadiso.pat's size); a pattern of the drawing's own, and the
    /// user-defined ones, as they are.
    [[nodiscard]] double hatch_pattern_scale(const HatchData& d) const noexcept;
    /// DIMINSPECT: the frame (DimData::inspect, 0 = none), the label and the rate.
    bool set_dim_inspect(EntityHandle h, std::uint8_t shape, std::string_view label, std::string_view rate);
    bool set_polyline_ltype_gen(EntityHandle h, bool on) noexcept;
    /// PEDIT Fit / Spline: the polyline's fit (PolylineData::fit) and its frame (0 and an empty
    /// frame: none). The vertices drawn are set separately (add_polyline).
    bool set_polyline_fit(EntityHandle h, std::uint8_t fit, std::span<const Vec2> frame);
    /// PEDIT Edit vertex Tangent: one direction per vertex placed (NaN for none); empty for none.
    bool set_polyline_tangents(EntityHandle h, std::span<const double> tangents);
    EntityHandle add_dimension(DimType type, Vec2 a, Vec2 b, Vec2 line_pt, std::uint16_t style,
                               EntityProps props = {}, DimOverrides overrides = {},
                               std::string_view prefix = {}, std::string_view suffix = {},
                               DimTolerance tol = {}, std::string_view text_override = {},
                               Vec2 text_offset = {});
    EntityHandle add_leader(Vec2 tip, Vec2 knee, double text_height, std::uint16_t style,
                            std::string_view content, EntityProps props = {},
                            std::uint16_t font = 0, DimOverrides overrides = {});
    /// Multi-line paragraph text. `block.str_offset/str_len` are ignored; `content`
    /// is copied into the shared string pool and the range is recorded.
    EntityHandle add_mtext(const MTextBlock& block, std::string_view content,
                           EntityProps props = {});
    /// Editable leader with an owned paragraph label. `vertices[0]` is the arrow tip.
    EntityHandle add_mleader(std::span<const Vec2> vertices, std::uint16_t style,
                             const MTextBlock& text, std::string_view content,
                             EntityProps props = {}, DimOverrides overrides = {});
    /// A multileader's content: a block (MLeaderData::content 1, `block`, `collect`) or text (0).
    bool set_mleader_content(EntityHandle h, std::uint8_t content, std::uint16_t block, std::uint8_t collect) noexcept;
    /// Create a HATCH from closed boundary loops (loop 0 = outer, the rest islands),
    /// a pattern name ("SOLID" = filled), and pattern scale/angle(radians)/origin.
    EntityHandle add_hatch(const std::vector<std::vector<Vec2>>& loops, std::string_view pattern,
                           double scale, double angle, Vec2 origin, EntityProps props = {},
                           Rgb color2 = {});
    /// WIPEOUTFRAME: whether wipeout boundaries are drawn (AutoCAD's default: shown).
    [[nodiscard]] bool wipeout_frames() const noexcept { return wipeout_frames_; }
    /// WIPEOUTFRAME 2 is frames shown (wipeout_frames) but not plotted (this false).
    [[nodiscard]] bool wipeout_frames_plot() const noexcept { return wipeout_frames_plot_; }
    /// FILLMODE: wide polylines and solid hatches are filled (1) or drawn as outlines (0).
    [[nodiscard]] bool fillmode() const noexcept { return fillmode_; }
    void set_fillmode(bool on) noexcept { fillmode_ = on; }
    /// PDMODE / PDSIZE: how points are drawn (0 a dot, 1 nothing, 2 a plus, 3 a cross, 4 a
    /// tick up; +32 in a circle, +64 in a square) and how big (> 0 in drawing units; 0 or
    /// less a size on screen whatever the zoom).
    [[nodiscard]] std::uint8_t pdmode() const noexcept { return pdmode_; }
    [[nodiscard]] double pdsize() const noexcept { return pdsize_; }
    void set_point_display(std::uint8_t mode, double size) noexcept {
        pdmode_ = mode;
        pdsize_ = size;
    }
    /// LIMITS: the drawing's limits (LIMMIN / LIMMAX) and whether points outside them are
    /// refused (LIMCHECK).
    [[nodiscard]] Vec2 limits_min() const noexcept { return limits_min_; }
    [[nodiscard]] Vec2 limits_max() const noexcept { return limits_max_; }
    [[nodiscard]] bool limits_on() const noexcept { return limits_on_; }
    void set_limits(Vec2 lo, Vec2 hi, bool on) noexcept {
        limits_min_ = lo;
        limits_max_ = hi;
        limits_on_ = on;
    }
    /// BASE: the drawing's insertion base point (INSBASE) -- where it sits on the cursor
    /// when it is inserted into another drawing as a block or attached as an xref.
    [[nodiscard]] Vec2 insbase() const noexcept { return insbase_; }
    void set_insbase(Vec2 p) noexcept { insbase_ = p; }
    /// The parametric constraints and the parameters.
    [[nodiscard]] const ConstraintSet& constraints() const noexcept { return constraints_; }
    void set_constraints(ConstraintSet c) { constraints_ = std::move(c); }
    /// The current user coordinate system, and the ones saved by name (UCS).
    [[nodiscard]] const Ucs& ucs() const noexcept { return ucs_; }
    void set_ucs(const Ucs& u) noexcept { ucs_ = u; }
    [[nodiscard]] const std::vector<NamedUcs>& named_ucs() const noexcept { return named_ucs_; }
    void set_named_ucs(std::vector<NamedUcs> v) { named_ucs_ = std::move(v); }
    [[nodiscard]] std::uint8_t attdisp() const noexcept { return attdisp_; }
    [[nodiscard]] std::uint8_t image_frame() const noexcept { return image_frame_; }

    // --- layouts / paper space ---------------------------------------------------
    [[nodiscard]] const std::vector<Layout>& layouts() const noexcept { return layouts_; }
    void set_layouts(std::vector<Layout> v) {
        layouts_ = std::move(v);
        if (active_space_ != 0 && layout_by_id(active_space_) == nullptr) {
            active_space_ = 0;
        }
    }
    [[nodiscard]] const Layout* layout_by_id(std::uint8_t id) const noexcept {
        for (const Layout& l : layouts_) {
            if (l.id == id) {
                return &l;
            }
        }
        return nullptr;
    }
    [[nodiscard]] Layout* mutable_layout(std::uint8_t id) noexcept {
        for (Layout& l : layouts_) {
            if (l.id == id) {
                return &l;
            }
        }
        return nullptr;
    }
    /// Adds a layout with the lowest free id (1..15); 0 when all ids are taken.
    std::uint8_t add_layout(const std::string& name, const PageSetup& page = {}) {
        for (std::uint8_t id = 1; id <= 15; ++id) {
            if (layout_by_id(id) == nullptr) {
                layouts_.push_back(Layout{id, name, page});
                return id;
            }
        }
        return 0;
    }
    bool remove_layout(std::uint8_t id) {
        for (auto it = layouts_.begin(); it != layouts_.end(); ++it) {
            if (it->id == id) {
                layouts_.erase(it);
                if (active_space_ == id) {
                    active_space_ = 0;
                }
                return true;
            }
        }
        return false;
    }
    // --- MSPACE: model space edited through a layout's viewport -----------------
    [[nodiscard]] EntityHandle mspace_viewport() const noexcept { return mspace_viewport_; }
    [[nodiscard]] std::uint8_t mspace_layout() const noexcept { return mspace_layout_; }
    [[nodiscard]] double mspace_paper_px_per_mm() const noexcept { return mspace_paper_px_per_mm_; }
    void set_mspace(EntityHandle viewport, std::uint8_t layout, double paper_px_per_mm) noexcept {
        mspace_viewport_ = viewport;
        mspace_layout_ = layout;
        mspace_paper_px_per_mm_ = paper_px_per_mm;
    }
    void clear_mspace() noexcept {
        mspace_viewport_ = EntityHandle::null();
        mspace_layout_ = 0;
        mspace_paper_px_per_mm_ = 1.0;
    }
    /// The view a viewport shows (what PSPACE writes back). Not an undo item: a view.
    bool set_viewport_view(EntityHandle h, Vec2 view_center, double scale) noexcept {
        ViewportData* v = h.kind == EntityKind::Viewport ? viewports_.get(h.index, h.generation) : nullptr;
        if (v == nullptr) {
            return false;
        }
        v->view_center = view_center;
        if (scale > 0.0) {
            v->scale = scale;
        }
        return true;
    }
    /// VPLAYER: replace the layers frozen in viewport `h` (in place; the handle stays).
    bool set_viewport_frozen_layers(EntityHandle h, std::vector<std::uint16_t> layers) noexcept {
        ViewportData* v = h.kind == EntityKind::Viewport ? viewports_.get(h.index, h.generation) : nullptr;
        if (v == nullptr) {
            return false;
        }
        v->frozen_layers = std::move(layers);
        return true;
    }
    /// 0 = model space; otherwise the active layout's id. Only that space is drawn,
    /// picked and edited.
    [[nodiscard]] std::uint8_t active_space() const noexcept { return active_space_; }
    void set_active_space(std::uint8_t s) noexcept {
        active_space_ = (s == 0 || layout_by_id(s) != nullptr) ? s : 0;
    }
    void set_image_frame(std::uint8_t mode) noexcept { image_frame_ = mode <= 2 ? mode : 1; }
    void set_attdisp(std::uint8_t mode) noexcept { attdisp_ = mode <= 2 ? mode : 0; }
    void set_wipeout_frames(bool on) noexcept { wipeout_frames_ = on; }
    void set_wipeout_frames_plot(bool plot) noexcept { wipeout_frames_plot_ = plot; }
    /// A feature control frame. `cells` are the raw cell strings in order (cell 0 is the
    /// characteristic symbol); they are copied into the shared char pool.
    EntityHandle add_fcf(const std::vector<std::string>& cells, Vec2 pos, double rotation,
                         std::uint16_t style, EntityProps props = {}, DimOverrides overrides = {});
    /// A datum feature symbol (boxed letter + leader + filled triangle).
    EntityHandle add_datum(std::string_view letter, Vec2 tip, Vec2 pos, double rotation,
                           std::uint16_t style, EntityProps props = {},
                           DimOverrides overrides = {});
    /// A placed raster image referencing `def` in the image-definition table.
    EntityHandle add_image(std::uint16_t def, Vec2 pos, double width, double height,
                           double rotation, EntityProps props = {});
    /// A paper-space viewport onto model space (see ViewportData).
    EntityHandle add_viewport(Vec2 center, double width, double height, Vec2 view_center,
                              double scale, bool on, EntityProps props = {},
                              std::vector<std::uint16_t> frozen_layers = {}, bool locked = false,
                              ViewportShape shape = {});
    /// A table. `cells` are the raw cell strings in ROW-MAJOR order (`rows * cols` of
    /// them); `col_widths` and `row_heights` size the grid.
    EntityHandle add_table(std::uint16_t rows, std::uint16_t cols,
                           const std::vector<TableCell>& cells,
                           const std::vector<double>& col_widths,
                           const std::vector<double>& row_heights, Vec2 pos, double rotation,
                           std::uint16_t style, bool has_title = false, bool has_header = false,
                           EntityProps props = {}, std::uint16_t link = 0xFFFF);
    /// A model-space block reference into the block-definition table.
    EntityHandle add_insert(std::uint16_t block, Vec2 pos, double scale_x, double scale_y,
                            double rotation, EntityProps props = {},
                            const std::vector<std::string>& attribs = {},
                            std::shared_ptr<const InsertClip> clip = {});
    /// The clip of a reference (XCLIP); null when it has none.
    [[nodiscard]] std::shared_ptr<const InsertClip> clip_of(const InsertData& in) const;
    /// An INSERT's attribute values (unpacked; empty when it carries none).
    [[nodiscard]] std::vector<std::string> insert_attribs(const InsertData& in) const;
    /// Replace an INSERT's attribute values (the old bytes stay orphaned in the pool,
    /// as text edits do).
    bool set_insert_attribs(EntityHandle h, const std::vector<std::string>& values);
    /// ATTDEF: a text-like entity showing `tag`; `prompt`/`def` are what INSERT asks
    /// and offers once the definition is inside a block.
    EntityHandle add_attdef(Vec2 pos, double height, double rotation, std::uint8_t justify,
                            std::string_view tag, std::string_view prompt, std::string_view def,
                            std::uint8_t flags, EntityProps props = {}, std::uint16_t font = 0,
                            std::uint16_t style = 0);

    // --- removal / validity -------------------------------------------------
    bool remove(EntityHandle handle) noexcept;
    [[nodiscard]] bool is_valid(EntityHandle handle) const noexcept;
    [[nodiscard]] std::size_t live_count() const noexcept;

    /// Drops every entity and vertex pool, leaving an empty store (used by
    /// New / Open). Generations are not preserved -- handles are runtime-only.
    void clear() noexcept;

    // --- typed accessors (nullptr if invalid or wrong kind) -----------------
    [[nodiscard]] const PointData* point(EntityHandle h) const noexcept;
    [[nodiscard]] const XlineData* xline(EntityHandle h) const noexcept;
    [[nodiscard]] const MLineData* mline(EntityHandle h) const noexcept;
    [[nodiscard]] MLineData* mutable_mline(EntityHandle h) noexcept;
    [[nodiscard]] const EllipseData* ellipse(EntityHandle h) const noexcept;
    [[nodiscard]] const LineData* line(EntityHandle h) const noexcept;
    [[nodiscard]] const CircleData* circle(EntityHandle h) const noexcept;
    [[nodiscard]] const ArcData* arc(EntityHandle h) const noexcept;
    [[nodiscard]] const PolylineData* polyline(EntityHandle h) const noexcept;
    [[nodiscard]] const SplineData* spline(EntityHandle h) const noexcept;
    [[nodiscard]] const TextData* text(EntityHandle h) const noexcept;
    [[nodiscard]] const AttDefData* attdef(EntityHandle h) const noexcept;
    [[nodiscard]] const DimData* dimension(EntityHandle h) const noexcept;
    [[nodiscard]] const LeaderData* leader(EntityHandle h) const noexcept;
    [[nodiscard]] const MTextData* mtext(EntityHandle h) const noexcept;
    [[nodiscard]] const MLeaderData* mleader(EntityHandle h) const noexcept;
    [[nodiscard]] const InsertData* insert(EntityHandle h) const noexcept;
    [[nodiscard]] const HatchData* hatch(EntityHandle h) const noexcept;
    [[nodiscard]] const FcfData* fcf(EntityHandle h) const noexcept;
    [[nodiscard]] const DatumData* datum(EntityHandle h) const noexcept;
    [[nodiscard]] const ImageData* image(EntityHandle h) const noexcept;
    [[nodiscard]] const ViewportData* viewport(EntityHandle h) const noexcept;
    [[nodiscard]] const TableData* table(EntityHandle h) const noexcept;
    /// Mutable access for the create path only (the clip fields are set right after
    /// insertion); everything else reads through the const accessor.
    [[nodiscard]] ImageData* mutable_image(EntityHandle h) noexcept;
    /// The polygonal clip boundary (image fractions), empty for a rectangular clip.
    [[nodiscard]] std::span<const Vec2> image_clip_polygon(const ImageData& im) const noexcept;
    /// Set (3+ points) or clear (empty) the polygonal clip; the rectangle becomes its box.
    bool set_image_clip_polygon(EntityHandle h, const std::vector<Vec2>& uv);
    /// The string content of a text entity.
    [[nodiscard]] std::string_view string_of(const TextData& t) const noexcept;
    [[nodiscard]] std::string_view attdef_prompt(const AttDefData& a) const noexcept;
    [[nodiscard]] std::string_view attdef_default(const AttDefData& a) const noexcept;
    [[nodiscard]] std::string_view string_of(const LeaderData& l) const noexcept;
    /// A dimension's raw (unexpanded) prefix / suffix strings.
    [[nodiscard]] std::string_view dim_prefix(const DimData& d) const noexcept;
    [[nodiscard]] std::string_view dim_suffix(const DimData& d) const noexcept;
    /// Both at once, in the shape compute_dim_geometry takes. Every consumer of a
    /// dimension's geometry goes through this, so none of them can render an
    /// undecorated label by forgetting a parameter.
    [[nodiscard]] std::string_view dim_override(const DimData& d) const noexcept {
        return {string_pool_.data() + d.override_offset, d.override_len};
    }
    [[nodiscard]] std::string_view dim_inspect_label(const DimData& d) const noexcept {
        return {string_pool_.data() + d.inspect_label_offset, d.inspect_label_len};
    }
    [[nodiscard]] std::string_view dim_inspect_rate(const DimData& d) const noexcept {
        return {string_pool_.data() + d.inspect_rate_offset, d.inspect_rate_len};
    }
    [[nodiscard]] DimTextParts dim_text_parts(const DimData& d) const noexcept {
        return DimTextParts{dim_prefix(d), dim_suffix(d), dim_override(d), dim_inspect_label(d), dim_inspect_rate(d),
                            dim_breaks(d)};
    }
    /// DIMBREAK: a dimension's breaks (pairs; see DimTextParts::breaks).
    [[nodiscard]] std::span<const Vec2> dim_breaks(const DimData& d) const noexcept {
        return d.brk_count == 0 ? std::span<const Vec2>{}
                                : std::span<const Vec2>{dim_break_pool_.data() + d.brk_offset, d.brk_count};
    }
    /// Replaces a dimension's breaks (`pts` in pairs; empty: none).
    bool set_dim_breaks(EntityHandle h, std::span<const Vec2> pts);
    /// Content of a paragraph-text block (MTEXT entity or QLEADER label).
    [[nodiscard]] std::string_view string_of(const MTextBlock& b) const noexcept;
    /// Leader-polyline vertices of an MLeader.
    [[nodiscard]] std::span<const Vec2> vertices_of(const MLeaderData& m) const noexcept;
    /// The arrowhead points of a multileader's added leaders (MLEADEREDIT).
    [[nodiscard]] std::span<const Vec2> extra_tips_of(const MLeaderData& m) const noexcept;
    /// A hatch's pattern name (in the string pool; "SOLID" = filled).
    [[nodiscard]] std::string_view string_of(const HatchData& h) const noexcept;
    /// A wipeout (WIPEOUT, TEXTMASK): kept as a hatch of the pattern WIPEOUT, an object of
    /// its own to the user -- named so, chosen so, written to DXF as a WIPEOUT.
    [[nodiscard]] bool is_wipeout(EntityHandle h) const noexcept;
    [[nodiscard]] std::string_view string_of(const FcfCell& c) const noexcept;
    [[nodiscard]] std::string_view string_of(const DatumData& d) const noexcept;
    /// The frame's cells as a contiguous span into the shared cell pool.
    [[nodiscard]] std::span<const FcfCell> fcf_cells(const FcfData& f) const noexcept;
    /// The frame's cell TEXT, code-substitution deferred to compute_fcf_geometry (the
    /// store keeps the raw strings -- derived-not-baked, like every other text).
    [[nodiscard]] std::vector<std::string_view> fcf_cell_text(const FcfData& f) const;
    /// A hatch's boundary loops, reconstructed (loop 0 = outer, the rest islands).
    [[nodiscard]] std::vector<std::vector<Vec2>> hatch_loops(const HatchData& h) const;
    /// All of a hatch's loop vertices, contiguous (all loops back-to-back) -- for bounds.
    [[nodiscard]] std::span<const Vec2> hatch_verts(const HatchData& h) const noexcept;

    // --- batch arena access (const; includes dead slots) --------------------
    [[nodiscard]] const GenerationalArena<PointData>& points() const noexcept { return points_; }
    [[nodiscard]] const GenerationalArena<XlineData>& xlines() const noexcept { return xlines_; }
    [[nodiscard]] const GenerationalArena<MLineData>& mlines() const noexcept { return mlines_; }
    [[nodiscard]] const GenerationalArena<EllipseData>& ellipses() const noexcept {
        return ellipses_;
    }
    [[nodiscard]] const GenerationalArena<LineData>& lines() const noexcept { return lines_; }
    [[nodiscard]] const GenerationalArena<CircleData>& circles() const noexcept { return circles_; }
    [[nodiscard]] const GenerationalArena<ArcData>& arcs() const noexcept { return arcs_; }
    [[nodiscard]] const GenerationalArena<PolylineData>& polylines() const noexcept {
        return polylines_;
    }
    [[nodiscard]] const GenerationalArena<SplineData>& splines() const noexcept { return splines_; }
    [[nodiscard]] const GenerationalArena<TextData>& texts() const noexcept { return texts_; }
    [[nodiscard]] const GenerationalArena<AttDefData>& attdefs() const noexcept { return attdefs_; }
    /// The TextData behind a Text or an AttDef entity (nullptr for anything else): the
    /// two share every geometry path -- bounds, pick, snap, layout.
    /// A text's (or an attribute definition's) alignment point and own width factor.
    void set_text_placement(EntityHandle h, Vec2 align, double width_factor, std::uint8_t gen = 0) noexcept;
    [[nodiscard]] const TextData* text_like(EntityHandle h) const noexcept {
        if (h.kind == EntityKind::Text) {
            return text(h);
        }
        if (const AttDefData* a = attdef(h)) {
            return &a->text;
        }
        return nullptr;
    }
    [[nodiscard]] const GenerationalArena<DimData>& dimensions() const noexcept { return dims_; }
    [[nodiscard]] const GenerationalArena<LeaderData>& leaders() const noexcept { return leaders_; }
    [[nodiscard]] const GenerationalArena<MTextData>& mtexts() const noexcept { return mtexts_; }
    [[nodiscard]] const GenerationalArena<MLeaderData>& mleaders() const noexcept {
        return mleaders_;
    }
    [[nodiscard]] const GenerationalArena<InsertData>& inserts() const noexcept { return inserts_; }
    [[nodiscard]] const GenerationalArena<HatchData>& hatches() const noexcept { return hatches_; }
    [[nodiscard]] const GenerationalArena<FcfData>& fcfs() const noexcept { return fcfs_; }
    [[nodiscard]] const GenerationalArena<DatumData>& datums() const noexcept { return datums_; }
    [[nodiscard]] const GenerationalArena<ImageData>& images() const noexcept { return images_; }
    [[nodiscard]] const GenerationalArena<ViewportData>& viewports() const noexcept { return viewports_; }
    [[nodiscard]] const GenerationalArena<TableData>& tables() const noexcept { return tables_; }

    // --- block-definition table (parallel to the layer table) ---------------
    // Definitions are referenced by INSERTs by index. Few in number; a vector is
    // plenty. Indices are stable for a session.
    [[nodiscard]] const std::vector<BlockDef>& blocks() const noexcept { return blocks_; }

    // --- linetypes loaded into the drawing (beyond the built-in four) ----------------
    /// The table: Linetype value kFirstLoadedLinetype + i is linetypes()[i].
    [[nodiscard]] const std::vector<LinetypeDef>& linetypes() const noexcept { return linetypes_; }
    void set_linetypes(std::vector<LinetypeDef> table) {
        linetypes_ = std::move(table);
        if (linetypes_.size() > kMaxLoadedLinetypes) {
            linetypes_.resize(kMaxLoadedLinetypes);
        }
    }
    /// Loads `def`: a linetype of that name already loaded is replaced (reloaded), and one by
    /// a built-in name (DASHED, CENTER, HIDDEN) redefines that one. Nullopt when the table is
    /// full.
    std::optional<Linetype> add_linetype(const LinetypeDef& def);
    /// The drawing's own Dashed, Center and Hidden (Musa CAD's former sizes until a drawing
    /// says otherwise; a new drawing takes acad.lin's or acadiso.lin's).
    [[nodiscard]] const BuiltinLinetypes& builtin_linetypes() const noexcept { return builtin_linetypes_; }
    void set_builtin_linetypes(const BuiltinLinetypes& b) { builtin_linetypes_ = b; }
    /// The linetype a name means (any case): one loaded by that name, else a built-in one.
    [[nodiscard]] std::optional<Linetype> linetype_by_name(std::string_view name) const;
    /// A linetype's name: a built-in one's as the Linetype Manager shows it, or (`dxf`) as
    /// DXF writes it; a loaded one's as loaded. "Continuous" for a value with no definition.
    [[nodiscard]] std::string linetype_name(Linetype lt, bool dxf = false) const;
    [[nodiscard]] std::size_t block_count() const noexcept { return blocks_.size(); }
    /// Goes up whenever a block definition is added, changed, renamed or removed.
    [[nodiscard]] std::uint64_t blocks_serial() const noexcept { return blocks_serial_; }
    [[nodiscard]] const BlockDef* block(std::uint16_t index) const noexcept;
    /// The dynamic block that block `index` shows with other values, or `index` itself.
    [[nodiscard]] std::uint16_t dynamic_source(std::uint16_t index) const noexcept;
    /// The parameters' values in block `index`: its own, or the dynamic block's.
    [[nodiscard]] ParameterValues dynamic_values_of(std::uint16_t index) const;
    /// The name a reference to block `index` goes by: a dynamic block's, whatever its values.
    [[nodiscard]] const std::string& block_name(std::uint16_t index) const noexcept;
    /// A point of the drawing in the coordinates of the reference's block, and back; nothing
    /// when the reference has a scale of zero.
    [[nodiscard]] std::optional<Vec2> into_block(const InsertData& in, Vec2 p) const noexcept;
    [[nodiscard]] Vec2 out_of_block(const InsertData& in, Vec2 p) const noexcept;
    /// Adds a block definition, or returns the existing index if the name is taken.
    std::uint16_t add_block(const BlockDef& def);
    /// Replaces an existing definition in place (every insert of it updates).
    bool redefine_block(std::uint16_t index, const BlockDef& def);
    /// Replaces the block table (Open/Import).
    void set_block_table(std::vector<BlockDef> blocks);

    // --- font table (index 0 = "" = the built-in stroke font "Standard") -----
    // Few in number (the distinct font names a drawing references); a vector is
    // plenty. A text entity's `font` field indexes here; the snapshot resolves the
    // name through the injected IFontEngine (stroke vs TTF).
    [[nodiscard]] const std::vector<std::string>& fonts() const noexcept { return fonts_; }
    [[nodiscard]] std::string_view font_name(std::uint16_t index) const noexcept {
        return index < fonts_.size() ? std::string_view(fonts_[index]) : std::string_view();
    }
    /// Adds a font name (or returns the existing index). Empty name maps to 0 (Standard).
    std::uint16_t add_font(std::string_view name);
    /// Replaces the font table (Open/Import); ensures index 0 is the stroke font ("").
    void set_font_table(std::vector<std::string> fonts);
    /// The injected font engine that resolves outline-font names to glyph geometry +
    /// metrics. Non-owning; set by the GeometryEngine. Null = stroke font only. The same
    /// pointer feeds render/bounds/pick/grips so text geometry never forks.
    void set_font_engine(const IFontEngine* engine) noexcept { font_engine_ = engine; }
    [[nodiscard]] const IFontEngine* font_engine() const noexcept { return font_engine_; }

    // --- dimension styles ("Standard" always at index 0) --------------------
    [[nodiscard]] const std::vector<DimStyle>& dimstyles() const noexcept { return dimstyles_; }
    [[nodiscard]] const DimStyle* dimstyle(std::uint16_t index) const noexcept;
    std::uint16_t add_dimstyle(const DimStyle& style);
    bool set_dimstyle(std::uint16_t index, const DimStyle& style);
    /// The style new dimensions, leaders and GD&T frames are drawn in (DIMSTYLE's Set
    /// Current; DXF $DIMSTYLE). Always a valid index.
    [[nodiscard]] std::uint16_t current_dimstyle() const noexcept { return current_dimstyle_; }
    void set_current_dimstyle(std::uint16_t i) noexcept {
        if (i < dimstyles_.size()) {
            current_dimstyle_ = i;
        }
    }
    /// The index of the style called `name`, or 0xFFFF.
    [[nodiscard]] std::uint16_t dimstyle_index(std::string_view name) const noexcept {
        for (std::size_t i = 0; i < dimstyles_.size(); ++i) {
            if (dimstyles_[i].name == name) {
                return static_cast<std::uint16_t>(i);
            }
        }
        return 0xFFFF;
    }
    /// Replaces the dimstyle table (Open/Import); ensures "Standard" at index 0.
    void set_dimstyle_table(std::vector<DimStyle> styles);

    // --- image-definition table (parallel to the layer / dimstyle tables) ---
    [[nodiscard]] const std::vector<ImageDef>& image_defs() const noexcept { return image_defs_; }
    [[nodiscard]] const ImageDef* image_def(std::uint16_t i) const noexcept {
        return i < image_defs_.size() ? &image_defs_[i] : nullptr;
    }
    /// Get-or-add by source path (the add_layer/add_dimstyle/add_block shape), so a
    /// drawing that places one logo ten times holds one definition.
    std::uint16_t add_image_def(const ImageDef& def);
    void set_image_def_table(std::vector<ImageDef> defs);

    // --- multiline styles (MLSTYLE), and MLINE's current style, justification and scale ---
    [[nodiscard]] const std::vector<MLineStyle>& mline_styles() const noexcept { return mline_styles_; }
    [[nodiscard]] const MLineStyle* mline_style(std::uint16_t i) const noexcept {
        return i < mline_styles_.size() ? &mline_styles_[i] : nullptr;
    }
    /// The style named `name` (any case) replaced, else added; its index.
    std::uint16_t define_mline_style(const MLineStyle& s);
    void set_mline_style_table(std::vector<MLineStyle> styles);
    /// The index of the style named `name` (any case), or 0xFFFF.
    [[nodiscard]] std::uint16_t mline_style_index(std::string_view name) const noexcept;
    [[nodiscard]] bool mline_style_in_use(std::uint16_t index) const noexcept;
    /// Deletes an unused style that is neither STANDARD nor current; false otherwise.
    bool remove_mline_style(std::uint16_t index);
    /// Renames the style at `index` (not STANDARD, and not to a name in use); false otherwise.
    bool rename_mline_style(std::uint16_t index, const std::string& name);
    /// CMLSTYLE, CMLJUST (0 Top, 1 Zero, 2 Bottom) and CMLSCALE.
    [[nodiscard]] std::uint16_t current_mline_style() const noexcept { return current_mline_style_; }
    void set_current_mline_style(std::uint16_t i) noexcept {
        current_mline_style_ = i < mline_styles_.size() ? i : 0;
    }
    [[nodiscard]] std::uint8_t cmljust() const noexcept { return cmljust_; }
    void set_cmljust(std::uint8_t j) noexcept { cmljust_ = j <= 2 ? j : 0; }
    [[nodiscard]] double cmlscale() const noexcept { return cmlscale_; }
    void set_cmlscale(double s) noexcept { cmlscale_ = s; }

    // --- table-style table (parallel to the layer / dimstyle tables) ---
    [[nodiscard]] const std::vector<TableStyle>& table_styles() const noexcept {
        return table_styles_;
    }
    [[nodiscard]] const TableStyle* table_style(std::uint16_t i) const noexcept {
        return i < table_styles_.size() ? &table_styles_[i] : nullptr;
    }
    std::uint16_t add_table_style(const TableStyle& s);
    void set_table_style_table(std::vector<TableStyle> styles);
    /// Replaces the style at `i` (its name too; Standard keeps its name). False if out of range.
    bool set_table_style(std::uint16_t i, const TableStyle& s);
    /// TABLESTYLE's Set Current: the style new tables take.
    [[nodiscard]] std::uint16_t current_table_style() const noexcept { return current_table_style_; }
    void set_current_table_style(std::uint16_t i) noexcept {
        current_table_style_ = i < table_styles_.size() ? i : 0;
    }
    /// The index of the style named `name` (any case), or 0xFFFF.
    [[nodiscard]] std::uint16_t table_style_index(std::string_view name) const noexcept;
    /// The drawing's own hatch patterns (from an AutoCAD drawing's custom patterns), looked
    /// up before the built-in ones by pattern().
    [[nodiscard]] const std::vector<hatch::Pattern>& custom_patterns() const noexcept { return custom_patterns_; }
    void set_custom_patterns(std::vector<hatch::Pattern> v) { custom_patterns_ = std::move(v); }
    /// Adds a pattern, or replaces the one of the same name (any case).
    void add_custom_pattern(hatch::Pattern p);
    /// The pattern called `name` (any case): the drawing's own, else a built-in; nullptr
    /// for SOLID and names neither knows.
    [[nodiscard]] const hatch::Pattern* pattern(std::string_view name) const noexcept;
    /// MLEADERSTYLE: the multileader styles (Standard first) and the current one.
    [[nodiscard]] const std::vector<MLeaderStyle>& mleader_styles() const noexcept { return mleader_styles_; }
    void set_mleader_styles(std::vector<MLeaderStyle> v) {
        if (!v.empty()) {
            mleader_styles_ = std::move(v);
        }
        if (current_mleader_style_ >= mleader_styles_.size()) {
            current_mleader_style_ = 0;
        }
    }
    [[nodiscard]] std::uint16_t current_mleader_style() const noexcept { return current_mleader_style_; }
    void set_current_mleader_style(std::uint16_t i) noexcept {
        current_mleader_style_ = i < mleader_styles_.size() ? i : 0;
    }
    /// The index of the multileader style named `name` (any case), or 0xFFFF.
    [[nodiscard]] std::uint16_t mleader_style_index(std::string_view name) const noexcept;
    /// DATALINK: the drawing's data links (a link is never taken out from under a table:
    /// removing one leaves its slot with an empty name, so table indices stay valid).
    [[nodiscard]] const std::vector<DataLink>& data_links() const noexcept { return data_links_; }
    void set_data_links(std::vector<DataLink> links) { data_links_ = std::move(links); }
    /// The index of the link named `name` (any case), or 0xFFFF.
    [[nodiscard]] std::uint16_t data_link_index(std::string_view name) const noexcept;

    /// A table's cells / column widths / row heights, as spans into the shared pools.
    [[nodiscard]] std::span<const TableCell> table_cells(const TableData& t) const noexcept;
    [[nodiscard]] std::span<const double> table_col_widths(const TableData& t) const noexcept;
    [[nodiscard]] std::span<const double> table_row_heights(const TableData& t) const noexcept;
    [[nodiscard]] std::string_view string_of(const TableCell& c) const noexcept;
    /// Copy `s` into the shared char pool and return its offset. Used by the create path
    /// for pooled-string entities whose command carries the text inline.
    [[nodiscard]] std::uint32_t intern_string(std::string_view s);
    /// The cells in the shape compute_table_geometry takes, so no consumer can build a
    /// table's geometry without its text.
    [[nodiscard]] std::vector<TableCellView> table_cell_views(const TableData& t) const;

    /// The injected raster decoder (IImageDecoder), or null. Null is not an error: the
    /// image's QUAD still resolves, so bounds, pick and grips work headlessly with no
    /// decoder at all -- only the pixels are unavailable.
    void set_image_decoder(const IImageDecoder* d) noexcept { image_decoder_ = d; }
    [[nodiscard]] const IImageDecoder* image_decoder() const noexcept { return image_decoder_; }

    // --- vertex pools -------------------------------------------------------
    [[nodiscard]] std::span<const Vec2> polyline_vertices() const noexcept {
        return polyline_pool_;
    }
    [[nodiscard]] std::span<const Vec2> spline_control_pool() const noexcept {
        return spline_pool_;
    }
    /// The vertex view for a given polyline/spline record.
    [[nodiscard]] std::span<const Vec2> vertices_of(const PolylineData& pl) const noexcept;
    /// Per-vertex bulges for a polyline, or an empty span when all segments are
    /// straight. Same length as vertices_of() when non-empty.
    [[nodiscard]] std::span<const double> bulges_of(const PolylineData& pl) const noexcept;
    /// The widths of a polyline (two per vertex), or an empty span for a plain one.
    [[nodiscard]] std::span<const double> widths_of(const PolylineData& pl) const noexcept;
    /// A fitted polyline's frame (PolylineData::fit), or an empty span.
    [[nodiscard]] std::span<const Vec2> frame_of(const PolylineData& pl) const noexcept;
    /// The tangent directions of the vertices placed, or an empty span.
    [[nodiscard]] std::span<const double> tangents_of(const PolylineData& pl) const noexcept;
    [[nodiscard]] std::span<const Vec2> control_points_of(const SplineData& sp) const noexcept;
    /// A spline's own knots, or an empty span for the clamped uniform ones.
    [[nodiscard]] std::span<const double> knots_of(const SplineData& sp) const noexcept;
    /// A spline by fit points: what it was fitted with; nullptr for one by control vertices.
    [[nodiscard]] const SplineFit* fit_of(const SplineData& sp) const noexcept;
    /// Keeps (or, empty, drops) a spline's fit data.
    bool set_spline_fit(EntityHandle h, SplineFit fit);

    void reserve_lines(std::size_t n) { lines_.reserve(n); }

    // --- per-entity properties ----------------------------------------------
    /// The entity's property attributes (nullptr if invalid). Read-only.
    [[nodiscard]] const EntityProps* props(EntityHandle h) const noexcept;
    /// Replaces an entity's property attributes. Returns false if invalid.
    bool set_props(EntityHandle h, const EntityProps& props) noexcept;

    // --- draw order (DRAWORDER) --------------------------------------------------
    /// The orders a new object is given (EntityProps::kFirstOrder, kOrderStep).
    static constexpr std::uint32_t kFirstOrder = EntityProps::kFirstOrder;
    static constexpr std::uint32_t kOrderStep = EntityProps::kOrderStep;
    /// `p` with the next draw order when it has none (a new object is drawn over the rest);
    /// an order it has is kept, and the next one given stays above it.
    [[nodiscard]] EntityProps stamped(EntityProps p) noexcept {
        if (p.order == 0) {
            next_order_ = next_order_ <= 0xFFFFFFFFu - kOrderStep ? next_order_ + kOrderStep : next_order_;
            p.order = next_order_;
        } else if (p.order > next_order_) {
            next_order_ = p.order;
        }
        return p;
    }
    /// The order the next new object will be drawn above.
    [[nodiscard]] std::uint32_t top_order() const noexcept { return next_order_; }

    // --- handles (HANDLE, DXF group 5) -----------------------------------------
    // Every object has a handle of its own that it keeps through edits, undo, saving and opening
    // (ObjectProps::handle). They are given out in order from the seed (HANDSEED), which only
    // grows: the handle of an erased object is never given to another one. The store keeps them
    // beside the arenas, not in the objects.
    /// The first handle a new drawing gives out.
    static constexpr std::uint64_t kFirstHandle = 0x30;
    /// HANDSEED: the next handle to give out.
    [[nodiscard]] std::uint64_t handle_seed() const noexcept { return next_handle_; }
    /// Makes sure the seed is at least `seed` (a file's HANDSEED); it never goes down.
    void raise_handle_seed(std::uint64_t seed) noexcept {
        if (seed > next_handle_) {
            next_handle_ = seed;
        }
    }
    /// The handle the next object added takes, when it is not 0 and no other object has it (an
    /// object made again by undo, or read from a file); otherwise the added one gets a new one.
    void give_next_handle(std::uint64_t handle) noexcept { pending_handle_ = handle; }
    /// The object's handle, 0 if it is not a live object.
    [[nodiscard]] std::uint64_t handle_of(EntityHandle h) const noexcept;
    /// The live object that has `handle` in the model and layout spaces, or a null handle.
    /// Objects inside block definitions are found by find_block_object.
    [[nodiscard]] EntityHandle find_handle(std::uint64_t handle) const noexcept;
    /// An object inside a block definition: its block, its kind and its place in the
    /// definition's list of that kind (BlockContent::lines, ::circles and so on).
    struct BlockObject {
        std::uint16_t block = 0;
        EntityKind kind = EntityKind::Point;
        std::size_t index = 0;
    };
    [[nodiscard]] std::optional<BlockObject> find_block_object(std::uint64_t handle) const noexcept;
    /// Takes the handles off the objects of a block definition's content: they are new objects
    /// (a block made from objects, one read from another drawing) and get handles when added.
    static void clear_handles(BlockContent& content) noexcept;

    // --- layer table --------------------------------------------------------
    // Layer 0 always exists at index 0. Layers are few; a contiguous vector is
    // plenty. Indices are stable for a session's lifetime (no mid-session
    // removal reindex beyond the removed slot -- see remove_layer).
    [[nodiscard]] const std::vector<Layer>& layers() const noexcept { return layers_; }
    [[nodiscard]] std::size_t layer_count() const noexcept { return layers_.size(); }
    [[nodiscard]] const Layer* layer(std::uint16_t index) const noexcept;
    [[nodiscard]] std::uint16_t current_layer() const noexcept { return current_layer_; }
    void set_current_layer(std::uint16_t index) noexcept;

    /// Global linetype scale (AutoCAD LTSCALE): multiplies every dash pattern. Dash
    /// geometry is derived at snapshot from this + the stored linetype (not baked).
    [[nodiscard]] double ltscale() const noexcept { return ltscale_; }
    void set_ltscale(double scale) noexcept { ltscale_ = scale > 0.0 ? scale : ltscale_; }
    /// PSLTSCALE: linetypes seen through a layout viewport are scaled by its scale, so a
    /// dash is LTSCALE long on the sheet whatever the zoom. MSLTSCALE: model-space
    /// linetypes follow the annotation scale (recorded; there is no annotation scale yet).
    /// CANNOSCALE: the annotation scale and its factor, drawing units for one on paper.
    [[nodiscard]] const std::string& annotation_scale() const noexcept { return annotation_scale_; }
    [[nodiscard]] double annotation_factor() const noexcept { return annotation_factor_; }
    void set_annotation_scale(std::string name, double factor) {
        if (factor > 0.0) {
            annotation_scale_ = std::move(name);
            annotation_factor_ = factor;
        }
    }
    [[nodiscard]] bool psltscale() const noexcept { return psltscale_; }
    void set_psltscale(bool on) noexcept { psltscale_ = on; }
    [[nodiscard]] bool msltscale() const noexcept { return msltscale_; }
    void set_msltscale(bool on) noexcept { msltscale_ = on; }
    /// DWGPROPS and TIME: the summary information and the drawing's times, saved with it.
    [[nodiscard]] const DrawingProps& drawing_props() const noexcept { return drawing_props_; }
    void set_drawing_props(DrawingProps p) { drawing_props_ = std::move(p); }
    [[nodiscard]] const DrawingTimes& times() const noexcept { return times_; }
    void set_times(DrawingTimes t) noexcept { times_ = t; }

    /// Per-entity linetype scale (AutoCAD CELTSCALE, DXF code 48); default 1.0. SPARSE:
    /// only entities with a non-default scale have an entry, so the hot data structs stay
    /// unfattened. The effective dash scale is LTSCALE * CELTSCALE (applied at snapshot).
    [[nodiscard]] double celtscale(EntityHandle h) const noexcept {
        const auto it = celtscale_.find(celtscale_key(h));
        return it != celtscale_.end() ? it->second : 1.0;
    }
    void set_celtscale(EntityHandle h, double scale) noexcept {
        const std::uint64_t k = celtscale_key(h);
        if (scale > 0.0 && scale != 1.0) {
            celtscale_[k] = scale;
        } else {
            celtscale_.erase(k); // 1.0 (or invalid) is the default -> no entry
        }
    }

    /// Saved PLOT page setups (persisted in the native format). Read-only for plotting;
    /// mutated only via add_page_setup / set_page_setups (Open/Import + the Save action).
    [[nodiscard]] const std::vector<PageSetup>& page_setups() const noexcept { return page_setups_; }
    void set_page_setups(std::vector<PageSetup> setups) { page_setups_ = std::move(setups); }
    /// Adds a setup, replacing any existing one with the same name (names are unique).
    // --- text styles (STYLE) ---------------------------------------------------
    [[nodiscard]] const std::vector<TextStyle>& text_styles() const noexcept { return text_styles_; }
    void set_text_styles(std::vector<TextStyle> v) {
        text_styles_ = std::move(v);
        if (text_styles_.empty()) {
            text_styles_.push_back(TextStyle{});
        }
        if (current_text_style_ >= text_styles_.size()) {
            current_text_style_ = 0;
        }
    }
    /// Adds, or replaces the style of the same name; returns its index.
    std::uint16_t add_text_style(const TextStyle& ts) {
        for (std::size_t i = 0; i < text_styles_.size(); ++i) {
            if (text_styles_[i].name == ts.name) {
                text_styles_[i] = ts;
                return static_cast<std::uint16_t>(i);
            }
        }
        text_styles_.push_back(ts);
        return static_cast<std::uint16_t>(text_styles_.size() - 1);
    }
    /// RENAME: the block, text style or named view called `from` takes the name `to`; false
    /// when there is none by that name, `to` is taken, or it is the Standard text style.
    bool rename_block(std::string_view from, std::string_view to) {
        BlockDef* hit = nullptr;
        for (BlockDef& b : blocks_) {
            if (same_table_name(b.name, to) && !same_table_name(b.name, from)) {
                return false; // taken (a change of case alone is a rename of the same one)
            }
            hit = same_table_name(b.name, from) ? &b : hit;
        }
        if (hit == nullptr) {
            return false;
        }
        for (BlockDef& b : blocks_) {
            if (same_table_name(b.dynamic_of, from)) {
                b.dynamic_of = std::string(to);
            }
        }
        hit->name = std::string(to);
        ++blocks_serial_;
        return true;
    }
    bool rename_text_style(std::string_view from, std::string_view to) {
        const std::uint16_t i = text_style_index(from);
        if (i == 0 || i == 0xFFFF || text_style_index(to) != 0xFFFF) {
            return false;
        }
        text_styles_[i].name = std::string(to);
        return true;
    }
    bool rename_named_view(std::string_view from, std::string_view to) {
        NamedView* hit = nullptr;
        for (NamedView& v : named_views_) {
            if (v.name == to) {
                return false;
            }
            hit = v.name == from ? &v : hit;
        }
        if (hit == nullptr) {
            return false;
        }
        hit->name = std::string(to);
        return true;
    }
    [[nodiscard]] std::uint16_t text_style_index(std::string_view name) const noexcept {
        for (std::size_t i = 0; i < text_styles_.size(); ++i) {
            if (text_styles_[i].name == name) {
                return static_cast<std::uint16_t>(i);
            }
        }
        return 0xFFFF;
    }
    [[nodiscard]] std::uint16_t current_text_style() const noexcept { return current_text_style_; }
    void set_current_text_style(std::uint16_t i) noexcept {
        if (i < text_styles_.size()) {
            current_text_style_ = i;
        }
    }
    /// The style a text entity draws with (Standard when its index is stale).
    [[nodiscard]] const TextStyle& text_style_of(const TextData& t) const noexcept {
        static const TextStyle kStandard{};
        if (t.style < text_styles_.size()) {
            return text_styles_[t.style];
        }
        return text_styles_.empty() ? kStandard : text_styles_[0];
    }
    [[nodiscard]] bool text_style_in_use(std::uint16_t index) const noexcept;
    bool remove_text_style(std::uint16_t index);

    // --- drawing units (UNITS): how lengths/angles are displayed ----------------
    [[nodiscard]] const DrawingUnits& units() const noexcept { return units_; }
    void set_units(const DrawingUnits& u) noexcept { units_ = u; }

    // --- table purges (PURGE): remove an UNUSED entry and reindex references ----
    [[nodiscard]] bool dimstyle_in_use(std::uint16_t index) const noexcept;
    bool remove_dimstyle(std::uint16_t index);
    [[nodiscard]] bool table_style_in_use(std::uint16_t index) const noexcept;
    bool remove_table_style(std::uint16_t index);
    [[nodiscard]] bool block_in_use(std::uint16_t index) const noexcept;
    bool remove_block(std::uint16_t index);
    [[nodiscard]] bool image_def_in_use(std::uint16_t index) const noexcept;
    bool remove_image_def(std::uint16_t index);
    // The same, the other way (UNDO of a purge): the entry goes back to `index` and every
    // reference at or above it moves up again. The current style or layer keeps its entry.
    void insert_layer(std::uint16_t index, const Layer& layer);
    void insert_dimstyle(std::uint16_t index, const DimStyle& style);
    void insert_table_style(std::uint16_t index, const TableStyle& style);
    void insert_block(std::uint16_t index, const BlockDef& def);
    void insert_image_def(std::uint16_t index, const ImageDef& def);
    void insert_text_style(std::uint16_t index, const TextStyle& style);

    // --- named views (VIEW) -------------------------------------------------
    // --- VPORTS: the model-space window's tiled viewports (fewer than two = one) -----
    // The UI follows `vports_version` (a change means "apply this configuration"); Sync
    // records the live views without a bump so a save carries them.
    [[nodiscard]] const std::vector<TiledViewport>& vports() const noexcept { return vports_; }
    [[nodiscard]] int vports_active() const noexcept { return vports_active_; }
    [[nodiscard]] std::uint32_t vports_version() const noexcept { return vports_version_; }
    void set_vports(std::vector<TiledViewport> tiles, int active) {
        vports_ = std::move(tiles);
        vports_active_ = active;
        ++vports_version_;
    }
    void sync_vports(std::vector<TiledViewport> tiles, int active) {
        vports_ = std::move(tiles);
        vports_active_ = active;
    }
    [[nodiscard]] const std::vector<VportConfig>& saved_vports() const noexcept { return saved_vports_; }
    void set_saved_vports(std::vector<VportConfig> configs) { saved_vports_ = std::move(configs); }
    /// Saves (or replaces) the configuration `name`.
    void save_vports(const std::string& name, std::vector<TiledViewport> tiles) {
        for (VportConfig& c : saved_vports_) {
            if (c.name == name) {
                c.tiles = std::move(tiles);
                return;
            }
        }
        saved_vports_.push_back(VportConfig{name, std::move(tiles)});
    }
    [[nodiscard]] const VportConfig* saved_vport(const std::string& name) const noexcept {
        for (const VportConfig& c : saved_vports_) {
            if (c.name == name) {
                return &c;
            }
        }
        return nullptr;
    }
    bool remove_saved_vports(const std::string& name) {
        for (auto it = saved_vports_.begin(); it != saved_vports_.end(); ++it) {
            if (it->name == name) {
                saved_vports_.erase(it);
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] const std::vector<LayerState>& layer_states() const noexcept { return layer_states_; }
    void set_layer_states(std::vector<LayerState> s) { layer_states_ = std::move(s); }
    [[nodiscard]] const std::vector<LayerGroupFilter>& layer_filters() const noexcept { return layer_filters_; }
    void set_layer_filters(std::vector<LayerGroupFilter> f) { layer_filters_ = std::move(f); }
    [[nodiscard]] const std::vector<NamedView>& named_views() const noexcept { return named_views_; }
    void set_named_views(std::vector<NamedView> views) { named_views_ = std::move(views); }
    /// Adds or replaces (by name).
    void add_named_view(const NamedView& v) {
        for (NamedView& e : named_views_) {
            if (e.name == v.name) {
                e = v;
                return;
            }
        }
        named_views_.push_back(v);
    }
    bool remove_named_view(const std::string& name) {
        const auto n = named_views_.size();
        std::erase_if(named_views_, [&](const NamedView& v) { return v.name == name; });
        return named_views_.size() != n;
    }

    // --- groups (GROUP / UNGROUP) --------------------------------------------
    [[nodiscard]] const std::vector<EntityGroup>& groups() const noexcept { return groups_; }
    void set_groups(std::vector<EntityGroup> g) { groups_ = std::move(g); }
    std::size_t add_group(EntityGroup g) {
        groups_.push_back(std::move(g));
        return groups_.size() - 1;
    }
    bool remove_group(std::size_t index) {
        if (index >= groups_.size()) {
            return false;
        }
        groups_.erase(groups_.begin() + static_cast<std::ptrdiff_t>(index));
        return true;
    }
    /// The first group containing `h` (dead members are ignored), or npos.
    [[nodiscard]] std::size_t group_of(EntityHandle h) const noexcept {
        for (std::size_t i = 0; i < groups_.size(); ++i) {
            for (const EntityHandle m : groups_[i].members) {
                if (m == h) {
                    return i;
                }
            }
        }
        return static_cast<std::size_t>(-1);
    }
    [[nodiscard]] std::size_t group_index(const std::string& name) const noexcept {
        for (std::size_t i = 0; i < groups_.size(); ++i) {
            if (groups_[i].name == name) {
                return i;
            }
        }
        return static_cast<std::size_t>(-1);
    }
    /// The next unnamed-group name, "*A1", "*A2", ... (AutoCAD's convention).
    [[nodiscard]] std::string next_group_name() const {
        int best = 0;
        for (const EntityGroup& g : groups_) {
            if (g.name.size() > 2 && g.name[0] == '*' && g.name[1] == 'A') {
                best = std::max(best, std::atoi(g.name.c_str() + 2));
            }
        }
        return "*A" + std::to_string(best + 1);
    }

    void add_page_setup(const PageSetup& setup) {
        for (PageSetup& p : page_setups_) {
            if (p.name == setup.name) {
                p = setup;
                return;
            }
        }
        page_setups_.push_back(setup);
    }
    /// PAGESETUP's Delete; false if there is no setup by that name.
    bool remove_page_setup(std::string_view name) {
        const auto n = std::erase_if(page_setups_, [&](const PageSetup& p) { return p.name == name; });
        return n > 0;
    }

    /// Adds a layer, or returns the existing index if the name is already taken
    /// (layer names are unique, AutoCAD-style).
    std::uint16_t add_layer(const Layer& layer);
    /// Replaces the entire layer table (used by Open/Import). Ensures at least
    /// layer 0 exists and clamps the current index.
    void set_layer_table(std::vector<Layer> layers, std::uint16_t current);
    /// Updates the layer at `index` (keeps the name unique; ignores a rename of
    /// layer 0). Returns false if the index is invalid.
    bool set_layer(std::uint16_t index, const Layer& layer);
    /// True if any live entity references the layer.
    [[nodiscard]] bool layer_in_use(std::uint16_t index) const noexcept;
    /// Removes a layer. Fails (returns false) for layer 0, the current layer, or
    /// a layer that still contains entities (AutoCAD rule). Remaining entities'
    /// layer indices above the removed one are shifted down to stay valid.
    bool remove_layer(std::uint16_t index);

private:
    void shift_layer_refs_after_removal(std::uint16_t removed) noexcept;

    /// Sparse-map key for CELTSCALE: (kind, slot). Stable while the entity lives; the
    /// entry is cleared on remove(), so a reused slot starts at the 1.0 default.
    [[nodiscard]] static std::uint64_t celtscale_key(EntityHandle h) noexcept {
        return (static_cast<std::uint64_t>(h.kind) << 32) | h.index;
    }

    GenerationalArena<PointData> points_;
    GenerationalArena<XlineData> xlines_;
    GenerationalArena<MLineData> mlines_;
    std::vector<MLineStyle> mline_styles_{MLineStyle{}}; // index 0: STANDARD, always there
    std::uint16_t current_mline_style_ = 0;
    std::uint8_t cmljust_ = 0;
    double cmlscale_ = 20.0; // a metric drawing's (acadiso): an imperial one's is 1
    GenerationalArena<EllipseData> ellipses_;
    GenerationalArena<LineData> lines_;
    GenerationalArena<CircleData> circles_;
    GenerationalArena<ArcData> arcs_;
    GenerationalArena<PolylineData> polylines_;
    GenerationalArena<SplineData> splines_;
    GenerationalArena<TextData> texts_;
    GenerationalArena<AttDefData> attdefs_;
    GenerationalArena<DimData> dims_;
    GenerationalArena<LeaderData> leaders_;
    GenerationalArena<MTextData> mtexts_;
    GenerationalArena<MLeaderData> mleaders_;
    GenerationalArena<InsertData> inserts_;
    GenerationalArena<HatchData> hatches_;
    GenerationalArena<FcfData> fcfs_;
    GenerationalArena<DatumData> datums_;
    GenerationalArena<ImageData> images_;
    GenerationalArena<ViewportData> viewports_;
    GenerationalArena<TableData> tables_;
    std::vector<TableCell> table_cell_pool_;  ///< shared, like the polyline vertex pool
    std::vector<double> table_size_pool_;     ///< column widths then row heights
    std::vector<TableStyle> table_styles_{TableStyle{"Standard"}}; // index 0 always present
    std::uint16_t current_table_style_ = 0;
    std::vector<MLeaderStyle> mleader_styles_{MLeaderStyle{}}; // MLEADERSTYLE
    std::vector<hatch::Pattern> custom_patterns_;                // the drawing's own hatch patterns
    std::uint16_t current_mleader_style_ = 0;
    std::vector<DataLink> data_links_; // DATALINK
    std::vector<ImageDef> image_defs_;                     // parallel to the layer table
    const IImageDecoder* image_decoder_ = nullptr;         // non-owning; injected service
    std::vector<FcfCell> fcf_cell_pool_; ///< shared, like the polyline vertex pool

    std::vector<Vec2> polyline_pool_;
    std::vector<Vec2> dim_break_pool_; // DIMBREAK
    std::vector<double> bulge_pool_; // per-vertex polyline arc bulges
    std::vector<double> width_pool_; // polyline widths, two per vertex
    std::vector<double> tangent_pool_; // polyline vertex tangents (PEDIT Tangent), NaN for none
    std::vector<Vec2> spline_pool_;
    std::vector<double> spline_knot_pool_; // splines' own knots
    std::vector<SplineFit> spline_fits_;    // splines' fit data (SplineData::fit_index)
    std::uint32_t next_order_ = kFirstOrder; // the draw order the last new object was given
    std::uint64_t next_handle_ = kFirstHandle; // HANDSEED: the next handle to give out
    std::uint64_t pending_handle_ = 0;         // give_next_handle
    static constexpr std::size_t kKindCount = 32;
    /// The handle of each object, by kind and slot (as the arenas are indexed).
    std::vector<std::uint64_t> handles_[kKindCount];
    /// handle -> (kind + 1) << 32 | index of the live object that has it; 0 for none. A table
    /// indexed by the handle while handles are close to the count of objects (they are given out
    /// in order), a map for a far one (a file from another program).
    std::vector<std::uint64_t> handle_slots_;
    std::unordered_map<std::uint64_t, std::uint64_t> handle_far_;
    [[nodiscard]] bool handle_in_use(std::uint64_t handle) const noexcept;
    EntityHandle entered(EntityHandle h);
    void forget_handle(EntityHandle h) noexcept;
    /// Gives the objects of a block definition a handle when they have none.
    void give_handles(BlockContent& c) noexcept;
    std::vector<char> string_pool_; // text content
    std::vector<std::shared_ptr<const InsertClip>> insert_clips_; // InsertData::clip
    std::vector<Vec2> hatch_vtx_pool_;            // hatch boundary-loop vertices (all loops)
    std::vector<std::uint32_t> hatch_loop_lens_;  // per-loop vertex counts

    std::vector<Layer> layers_{Layer{"0"}}; // layer 0 always present
    std::uint16_t current_layer_ = 0;
    std::vector<DimStyle> dimstyles_{DimStyle{"Standard"}}; // index 0 always present
    double ltscale_ = 1.0;                                  // global linetype scale
    BuiltinLinetypes builtin_linetypes_ = legacy_builtin_linetypes(); // Dashed, Center, Hidden
    std::string annotation_scale_ = "1:1";                  // CANNOSCALE
    double annotation_factor_ = 1.0;
    bool psltscale_ = true;                                 // PSLTSCALE
    bool msltscale_ = true;                                 // MSLTSCALE
    DrawingProps drawing_props_;                            // DWGPROPS
    DrawingTimes times_;                                    // TIME
    std::unordered_map<std::uint64_t, double> celtscale_;  // sparse per-entity CELTSCALE (def 1.0)
    std::vector<PageSetup> page_setups_;
    std::vector<NamedView> named_views_;
    std::vector<TiledViewport> vports_; // VPORTS: the model window's tiles (fewer than two = one)
    int vports_active_ = 0;
    std::uint32_t vports_version_ = 0;
    std::vector<VportConfig> saved_vports_;
    DrawingUnits units_;
    std::vector<TextStyle> text_styles_{TextStyle{}}; // [0] = Standard
    std::uint16_t current_text_style_ = 0;
    std::uint16_t current_dimstyle_ = 0;
    bool wipeout_frames_ = true;
    std::vector<LayerState> layer_states_; ///< LAYERSTATE
    std::vector<LayerGroupFilter> layer_filters_; ///< the Layer Properties Manager's group filters
    bool wipeout_frames_plot_ = true;
    bool fillmode_ = true;
    std::uint8_t pdmode_ = 0;
    double pdsize_ = 0.0;
    Vec2 limits_min_{0.0, 0.0};
    Vec2 limits_max_{420.0, 297.0}; // an A3 sheet: AutoCAD's metric template
    bool limits_on_ = false;
    Vec2 insbase_{0.0, 0.0}; // INSBASE
    ConstraintSet constraints_{};
    Ucs ucs_{};
    std::vector<NamedUcs> named_ucs_;
    std::uint8_t attdisp_ = 0; ///< ATTDISP: 0 Normal (per attribute), 1 all ON, 2 all OFF
    std::uint8_t image_frame_ = 1; ///< IMAGEFRAME: 0 hidden, 1 shown and plotted, 2 shown only
    std::vector<Layout> layouts_{Layout{1, "Layout1", {}}, Layout{2, "Layout2", {}}};
    std::uint8_t active_space_ = 0;
    EntityHandle mspace_viewport_{}; ///< MSPACE: the viewport being edited through (null = none)
    std::uint8_t mspace_layout_ = 0;  ///< ... and the layout to return to
    double mspace_paper_px_per_mm_ = 1.0;
    std::vector<EntityGroup> groups_;                    // saved PLOT page setups
    std::vector<BlockDef> blocks_;                          // block-definition table
    std::uint64_t blocks_serial_ = 0;                       // blocks_serial()
    std::vector<LinetypeDef> linetypes_;                    // loaded linetypes (-LINETYPE Load)
    std::vector<std::string> fonts_{std::string{}};        // font table; [0] = stroke "Standard"
    const IFontEngine* font_engine_ = nullptr;             // non-owning; injected service
};

/// What PURGE took out of the tables, each entry with the slot it had, in the order they
/// went: UNDO puts them back, last first.
struct PurgedTables {
    enum class Table : std::uint8_t { Layer, DimStyle, TableStyle, Block, ImageDef, TextStyle };
    struct Entry {
        Table table = Table::Layer;
        std::uint16_t index = 0;
        std::variant<Layer, DimStyle, TableStyle, BlockDef, ImageDef, TextStyle> what;
    };
    std::vector<Entry> entries;
};

} // namespace musacad::core
