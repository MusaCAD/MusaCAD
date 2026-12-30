// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "musacad/core/data_extract.hpp"
#include "musacad/core/compare.hpp"
#include "musacad/core/constraints.hpp"
#include "musacad/core/dynamic_block.hpp"
#include "musacad/core/block_attdef_info.hpp"
#include "musacad/core/drawing_props.hpp"
#include "musacad/core/entity_group.hpp"
#include "musacad/core/entity_handle.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/mtext_block.hpp"
#include "musacad/core/table_types.hpp"
#include "musacad/core/named_view.hpp"
#include "musacad/core/tiled_viewport.hpp"
#include "musacad/core/text_style.hpp"
#include "musacad/core/ucs.hpp"
#include "musacad/core/units.hpp"
#include "musacad/core/page_setup.hpp"
#include "musacad/core/properties.hpp"
#include "musacad/core/properties_palette.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/core/insert_clip.hpp"
#include "musacad/core/viewport_shape.hpp"
#include "musacad/core/mline.hpp"
#include "musacad/core/spline_fit.hpp"

namespace musacad::core {

// Commands are the ONLY thing that crosses the UI -> geometry boundary (via the
// MPSC queue). The geometry thread applies them to the store and maintains the
// undo log. Entity-creating commands carry a `group` id: all messages emitted by
// one command-line invocation share a group, so a single command-line undo
// removes the whole invocation. `group` defaults to 0 for ad-hoc submitters.

/// Which entities ERASE targets (selection/picking arrives in Phase 5).
enum class EraseScope : std::uint8_t { Last, All };

/// REVCLOUD's Object option: convert the curve under `pick` into a revision cloud with
/// lobes of ~`arc_len` chord, replacing it (as AutoCAD does) as one undo group.
struct RevcloudObjectCommand {
    Vec2 pick;
    double pick_radius = 0.0;
    double arc_len = 0.5;
    std::uint64_t group = 0;
    bool calligraphy = false; ///< the Calligraphy style: tapered lobes (calligraphy_widths)
    /// Modify: the polyline at `pick` gets a new stretch of cloud along `path`, from the vertex
    /// nearest its first point to the vertex nearest its last; the section between them on the
    /// side of `side` goes. `reverse` turns every arc of the cloud the other way.
    bool modify = false;
    std::vector<Vec2> path{};
    Vec2 side{};
    bool reverse = false;
};

/// REVCLOUD's "Reverse direction": flip every lobe of the selected cloud polylines
/// (bulge signs), which turns outward lobes inward and back.
struct RevcloudReverseCommand {
    std::uint64_t group = 0;
};

/// EXPLODE (AutoCAD): break every selected compound object into its components, as one
/// undo group. What each kind becomes follows AutoCAD's table: a polyline into lines and
/// arcs, a block reference one level down, a dimension or leader into lines, solids and
/// text, a hatch into pattern lines (a SOLID hatch into its boundary loops), MTEXT into
/// one TEXT per line, a table into lines and text. Simple objects are left alone and
/// counted in the report.
struct ExplodeSelectionCommand {
    std::uint64_t group = 0;
    /// BURST: a block's attributes become text with the values the reference had (the
    /// hidden ones go), instead of their definitions again.
    bool burst = false;
};

/// PURGE (AutoCAD): drop symbol-table entries nothing refers to. Today that means
/// unused LAYERS, which is what an imported drawing accumulates dozens of; dimension
/// styles, text styles and block definitions are not purgeable yet (see docs/COMMANDS.md).
/// Reports how many went, so an empty purge says so rather than looking like success.
struct PurgeCommand {
    std::uint64_t group = 0;
    /// What to purge: 0 all, 1 blocks, 2 dimstyles, 3 groups, 4 layers, 5 table styles,
    /// 6 image definitions, 7 text styles, 8 zero-length geometry, 9 empty text objects.
    std::uint8_t what = 0;
    /// A single name (or `*` / a wildcard pattern) within the table; empty = every entry.
    std::string name = {};
    /// Report what would go (by name) without purging it.
    bool list_only = false;
};

/// UNITS: set how lengths and angles are displayed (stored with the drawing).
struct SetUnitsCommand {
    DrawingUnits units;
};
/// AUDIT: validate references and structure; with `fix`, repair what can be repaired.
struct AuditCommand {
    bool fix = false;
    std::uint64_t group = 0; ///< the undo step of what it fixes
};
/// BLOCK: make the CURRENT SELECTION a block definition named `name` with base point
/// `base`, and replace the originals by one INSERT of it (in place). Kinds the block
/// content cannot hold are left in place and counted.
struct DefineBlockCommand {
    std::string name;
    Vec2 base{};
    std::uint64_t group = 0;
    /// ATTREDEF: the block must exist and the objects must hold attribute definitions; the
    /// objects go into the definition (no reference is put in their place), and its
    /// references keep their attribute values by tag.
    bool attredef = false;
    bool pasted = false; ///< PASTEBLOCK: the objects are what was just pasted, so none means an empty clipboard
};
/// INSERT by block NAME (the command line's form).
struct InsertBlockCommand {
    std::string name;
    Vec2 pos{};
    double scale_x = 1.0;
    double scale_y = 1.0;
    double rotation = 0.0;
    std::uint64_t group = 0;
    std::vector<std::string> attribs; ///< attribute values in the block's attdef order
};
/// WBLOCK: write a block definition (or the whole drawing when `name` is empty) to a
/// .musa file; a block's geometry is written with its base point at the origin.
struct WriteBlockCommand {
    std::string name;
    std::string path;
};
/// REGEN: rebuild and republish the scene.
struct RegenCommand {};

/// PEDIT: one edit on the polyline under `pick` (a line or arc there is turned into a
/// polyline first, as AutoCAD offers). `op`: 0 Close, 1 Open, 2 Reverse, 3 Decurve,
/// 4 Spline (a fit spline through the vertices), 5 insert a vertex at p1, 6 delete the
/// vertex nearest p1, 7 move the vertex nearest p1 to p2, 8 Width (p1.x is the new width
/// of every segment), 9 the widths of the segment leaving the vertex nearest p1 (p2.x the
/// start width, p2.y the end width). 24 only turns a line or arc there into a polyline
/// (the Yes to "turn it into one?"). One undo group each.
struct PeditCommand {
    Vec2 pick{};
    double pick_radius = 0.0;
    std::uint8_t op = 0;
    Vec2 p1{};
    Vec2 p2{};
    std::uint64_t group = 0;
    /// Multiple: the edit on every selected polyline (and line and arc, made polylines)
    /// instead of the one at `pick`. op 10 is Fit (polyline_ops::fit_arcs).
    bool selection = false;
    /// The vertex editor (Edit vertex) works on a current vertex, marked with an X: op 11
    /// starts it on the polyline at `pick` (its first vertex), 12 Next, 13 Previous, 14
    /// marks the current vertex for Break / Straighten (15 Go breaks, 16 Go straightens
    /// between the two; 21 drops the mark), 18 inserts `p1` after the current vertex, 19
    /// moves it to `p1`, 20 sets the next segment's widths (`p2` x start, y end), 17 ends.
};

/// REVERSE: the selected lines, polylines and splines run the other way (a polyline's
/// bulges and widths with it). One undo group.
struct ReverseSelectionCommand {
    std::uint64_t group = 0;
};
/// COPYTOLAYER: copies of the selected objects on another layer -- the layer named (made
/// when there is none of that name) or the layer of the object at `pick` -- moved by
/// `offset`. One undo group; the copies are selected.
struct CopyToLayerCommand {
    std::string name;
    std::optional<Vec2> pick{};
    double radius = 0.0;
    Vec2 offset{};
    std::uint64_t group = 0;
};
/// CHPROP: the selected objects' colour, layer (by name), linetype, linetype scale and
/// lineweight -- those given here; the rest stay. Each pair is (ByLayer, the value).
/// One undo group.
struct ChangePropsCommand {
    std::optional<std::pair<bool, Rgb>> color{};
    std::string layer;    ///< empty: unchanged
    std::optional<std::pair<bool, Linetype>> linetype{};
    double celtscale = 0.0; ///< 0: unchanged
    std::optional<std::pair<bool, std::uint8_t>> lineweight{}; ///< 1/100 mm
    std::uint64_t group = 0;
    /// Which of colour, linetype and lineweight are ByBlock rather than ByLayer
    /// (EntityProps::kColorByBlock | kLinetypeByBlock | kLineweightByBlock), when they are set.
    std::uint8_t by_block = 0;
};
/// OVERKILL: duplicates among the selected objects deleted -- the same kind, properties
/// and geometry within `tolerance` -- and, with `combine`, collinear lines that overlap
/// (with `end_to_end`, that meet too) made one line. One undo group.
struct OverkillCommand {
    double tolerance = 1e-6;
    bool combine = true;
    bool end_to_end = false;
    std::uint64_t group = 0;
};
/// BLEND: a spline between the ends of the objects at `pick1` and `pick2` (the end nearer
/// each pick), leaving each end along the object's own direction: Tangent a cubic, Smooth
/// a quintic that is also straight where it leaves (the curvature of a line). One undo
/// group.
struct BlendCommand {
    Vec2 pick1{};
    Vec2 pick2{};
    double radius = 0.0;
    bool smooth = false;
    std::uint64_t group = 0;
};
/// BOUNDARY: closed polylines round the area enclosing `point`, as HATCH's pick point
/// finds it -- its outer boundary and, with `islands`, the islands inside. One undo group.
struct BoundaryCommand {
    Vec2 point{};
    bool islands = true;
    std::uint64_t group = 0;
    bool region = false; ///< one region, less its islands, in place of polylines
};
/// CENTERLINE: a centre line between the lines at `pick1` and `pick2`, from the midpoint
/// of their starts to the midpoint of their ends (the second taken the way the first
/// runs), `extension` past each end, in the Center linetype.
struct CenterlineCommand {
    Vec2 pick1{};
    Vec2 pick2{};
    double radius = 0.0;
    double extension = 3.5;
    std::uint64_t group = 0;
    bool associative = false; ///< one object that follows the two lines
};
/// CENTERDISASSOCIATE and CENTERRESET (the size of now) for the selected centre marks and
/// centre lines; CENTERREASSOCIATE for the one at the first pick, with the circle or arc at the
/// second, or the lines at the second and third.
struct CenterObjectCommand {
    enum class Op : std::uint8_t { Disassociate, Reset, Reassociate };
    Op op = Op::Disassociate;
    std::array<Vec2, 3> picks{};
    double radius = 0.0;
    std::uint64_t group = 0;
};

/// STYLE: add or replace a text style; optionally make it current.
struct SetTextStyleCommand {
    TextStyle style;
    bool make_current = true;
};
/// STYLE: make an existing style current (by name).
struct SetCurrentTextStyleCommand {
    std::string name;
};

/// ALIGN (AutoCAD): move, rotate and optionally uniformly scale the selection so that
/// `src1` lands on `dst1` and the direction src1->src2 lines up with dst1->dst2. With
/// `scale` true the distance dst1..dst2 also sets the size, which is how a detail is
/// fitted between two known points in one step.
struct AlignSelectionCommand {
    Vec2 src1;
    Vec2 dst1;
    Vec2 src2;
    Vec2 dst2;
    bool scale = false;
    std::uint64_t group = 0;
};

/// LENGTHEN (AutoCAD): change the length of the open curve under `pick`. The END NEARER
/// the pick is the one that moves, which is how AutoCAD decides. `mode` selects what
/// `value` means: Delta adds to the current length, Percent sets it to a percentage of
/// it, Total sets it outright.
struct LengthenCommand {
    /// Delta / Percent / Total by length; DeltaAngle / TotalAngle (an arc's, radians);
    /// Dynamic moves the end nearer `pick` to where `to` is along the object; Measure only
    /// reports the length (and an arc's included angle).
    enum class Mode : std::uint8_t { Delta = 0, Percent = 1, Total = 2, Measure = 3, DeltaAngle = 4, TotalAngle = 5, Dynamic = 6 };
    Vec2 pick;
    double pick_radius = 0.0;
    Mode mode = Mode::Total;
    double value = 0.0;
    std::uint64_t group = 0;
    Vec2 to{};
};

/// BREAK (AutoCAD BR): remove the piece of the curve under `pick` that lies between
/// `p1` and `p2`. When the two points coincide it is BREAK AT POINT (AutoCAD's BREAKATPOINT):
/// the curve is split in two with no gap. A circle becomes a single arc, since a circle
/// with a piece missing is an arc.
struct BreakCommand {
    Vec2 pick;
    double pick_radius = 0.0;
    Vec2 p1;
    Vec2 p2;
    std::uint64_t group = 0;
};

/// DIVIDE and MEASURE (AutoCAD): place POINT entities along the curve under `pick`.
/// `segments` > 0 selects DIVIDE (that many equal parts); otherwise `distance` selects
/// MEASURE (a point every `distance` along the curve). The curve itself is not changed.
struct DividePathCommand {
    Vec2 pick;
    double pick_radius = 0.0;
    int segments = 0;
    double distance = 0.0;
    std::uint64_t group = 0;
    /// [Block]: references of this block at the marks instead of points, turned to the
    /// curve's direction when `align`.
    std::string block{};
    bool align = true;
};

/// A construction line (AutoCAD XLINE / RAY): base point, unit direction, and whether
/// it is a semi-infinite RAY. Excluded from bounds and the spatial index; the renderer
/// clips it to the viewport each frame.
struct AddXlineCommand {
    Vec2 base;
    Vec2 dir{1.0, 0.0};
    bool ray = false;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
};

/// A multiline (MLINE): its path, the style (an index into the drawing's multiline styles),
/// scale and justification (0 Top, 1 Zero, 2 Bottom), and the gaps MLEDIT cut (see
/// MLineData::breaks).
struct AddMLineCommand {
    std::vector<Vec2> points;
    bool closed = false;
    std::uint16_t style = 0;
    double scale = 1.0;
    std::uint8_t justification = 0;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::vector<std::vector<std::vector<double>>> breaks{};
    bool no_start_caps = false;
    bool no_end_caps = false;
};

/// MLSTYLE and MLINE's settings: a style defined (added, or replaced by name), deleted,
/// renamed (`name` to `new_name`) or made current, and CMLJUST / CMLSCALE.
struct MLineStyleCommand {
    enum class Op : std::uint8_t { Define, Delete, Rename, SetCurrent, Justification, Scale };
    Op op = Op::Define;
    MLineStyle style{};
    std::string name;
    std::string new_name;
    std::uint8_t justification = 0;
    double scale = 1.0;
};

/// MLEDIT's tools on the multilines at `pick` (and `pick2`): Closed / Open / Merged Cross and
/// Tee (the first multiline picked, then the second), Corner Joint, Add Vertex and Delete Vertex
/// (at `pick`), Cut Single and Cut All (between `pick` and `pick2` on one multiline), Weld All.
struct MLineEditCommand {
    enum class Op : std::uint8_t {
        ClosedCross,
        OpenCross,
        MergedCross,
        ClosedTee,
        OpenTee,
        MergedTee,
        CornerJoint,
        AddVertex,
        DeleteVertex,
        CutSingle,
        CutAll,
        WeldAll,
    };
    Op op = Op::AddVertex;
    Vec2 pick;
    Vec2 pick2;
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};

/// XLINE [Offset]: a construction line parallel to the line under `pick` (a line,
/// construction line, ray or polyline segment), `distance` away on the side of `side` --
/// or, with `through`, passing through `side`.
struct XlineOffsetCommand {
    Vec2 pick;
    double pick_radius = 0.0;
    double distance = 0.0;
    Vec2 side;
    bool through = false;
    std::uint64_t group = 0;
};

/// XLINE Ang [Reference]: a construction line through `base` at `angle` from the line
/// under `ref_pick`.
struct XlineReferenceCommand {
    Vec2 base;
    Vec2 ref_pick;
    double pick_radius = 0.0;
    double angle = 0.0; ///< radians, from the reference line's direction
    std::uint64_t group = 0;
};

/// An ellipse / elliptical arc (AutoCAD ELLIPSE): centre, major half-axis vector, ratio
/// (minor/major, 0..1], counter-clockwise parameter range (full = 0..2pi).
struct AddEllipseCommand {
    Vec2 center;
    Vec2 major{1.0, 0.0};
    double ratio = 1.0;
    double start = 0.0;
    double end = 6.283185307179586;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
};

/// A SPLINE entity: a clamped B-spline with uniform interior knots through these
/// CONTROL points (the SPLINE command's Fit method interpolates the fit points into
/// control points before submitting, see core/spline_eval.hpp).
struct AddSplineCommand {
    std::vector<Vec2> control_points;
    std::uint32_t degree = 3;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    /// The spline's own knots (control points + degree + 1), or empty for the clamped
    /// uniform ones. An edit that changes the number of control points clears them.
    std::vector<double> knots = {};
    /// A spline by fit points: them and how it was fitted (empty for one by control vertices).
    /// An edit of its control vertices drops them, as AutoCAD drops a spline's fit data.
    SplineFit fit = {};
};

/// VIEW Save: store (or replace) a named view. VIEW Delete: remove one by name.
struct SaveNamedViewCommand {
    NamedView view;
};
/// VPORTS (tiled model-space viewports). Set replaces the configuration (the UI follows
/// the snapshot's vports_version); Sync records the live views without a bump (before a
/// save); Save / Restore / Delete / List manage named configurations.
struct VportsCommand {
    enum class Op : std::uint8_t { Set, Sync, Save, Restore, Delete, List };
    Op op = Op::Set;
    std::string name;
    std::vector<TiledViewport> tiles;
    int active = 0;
};
struct DeleteNamedViewCommand {
    std::string name;
};

/// GROUP: make the CURRENT SELECTION a group (unnamed groups get "*A<n>").
struct CreateGroupCommand {
    std::string name;
    std::string description;
};
/// UNGROUP: dissolve the group containing the entity under `pick`, or the group named.
struct UngroupCommand {
    std::string name;
    Vec2 pick{};
    double pick_radius = 0.0;
    bool by_name = false;
};
/// PICKSTYLE: whether picking a group member selects the whole group (bit 1) and
/// whether picking an associative hatch selects its boundary too (bit 2; recorded
/// for when hatches carry their boundary, issue #41).
struct SetPickStyleCommand {
    bool group_select = true;
    bool hatch_assoc = false;
};
/// -GROUP / GROUPEDIT (issue #53). `op`: 0 add the selection to the named group, 1
/// remove the selection from it, 2 rename it to `text`, 3 set its description to
/// `text`, 4 set whether it is selectable (`flag`), 5 reorder: member `from` moves to
/// position `to`, 6 explode it (dissolve; the objects stay).
struct GroupEditCommand {
    std::string name;
    std::uint8_t op = 0;
    std::string text;
    bool flag = true;
    int from = 0;
    int to = 0;
    /// GROUPEDIT's pick: the group is the one the object under `pick` belongs to.
    bool by_pick = false;
    Vec2 pick{};
    double pick_radius = 0.0;
};
/// CANNOSCALE: the annotation scale of model space. The annotative objects take their size for
/// it, in one undo step.
struct SetAnnotationScaleCommand {
    std::string name = "1:1";
    double factor = 1.0;
    std::uint64_t group = 0;
    std::string was_name{}; ///< filled by the engine, for undo
    double was_factor = 1.0;
};
/// Where a constraint takes hold: the object under `at`, or its point nearest there.
struct ConstraintPick {
    Vec2 at{};
    bool point = false;
};
/// GEOMCONSTRAINT and DIMCONSTRAINT: a relation the picked objects keep from now on. What was
/// picked first stays where it is.
struct AddConstraintCommand {
    ConstraintKind kind = ConstraintKind::Coincident;
    std::vector<ConstraintPick> picks{};
    double radius = 0.0;    ///< how near a pick an object has to be
    Vec2 line_pt{};         ///< a dimensional one: where its dimension goes
    std::string value{};    ///< "50", "width/2", "d1=50"; empty: as measured
    bool either = false;    ///< horizontal or vertical, by where `line_pt` is (DCLINEAR)
    std::uint64_t group = 0;
};
/// AUTOCONSTRAIN and DELCONSTRAINT on the selected objects, and CONSTRAINTBAR.
struct ConstraintToolCommand {
    enum class Op : std::uint8_t { Auto, DeleteOfSelected, ShowBars, HideBars } op = Op::Auto;
    double tolerance = 0.05;
    std::uint64_t group = 0;
};
/// PARAMETERS: a new parameter or another expression for one, another name (`text`), or none.
struct SetParameterCommand {
    enum class Op : std::uint8_t { Set, Rename, Delete } op = Op::Set;
    std::string name;
    std::string text;
    std::uint64_t group = 0;
};
/// The undo step of a change to the constraints. Never submitted.
struct ChangeConstraintsCommand {
    std::shared_ptr<const ConstraintSet> before;
    std::shared_ptr<const ConstraintSet> after;
};
/// CELTSCALE: the linetype scale new objects are created with.
struct SetCeltscaleCommand {
    double scale = 1.0;
};
/// FILL / FILLMODE: wide polylines and solid fills are filled (on) or outlined (off).
struct SetFillModeCommand {
    bool on = true;
};
/// PDMODE / PDSIZE (PTYPE): how points are drawn and how big (GeometryStore::set_point_display).
struct SetPointDisplayCommand {
    std::uint8_t mode = 0;
    double size = 0.0;
};
/// LIMITS: the drawing's limits, and whether points outside them are refused.
struct SetLimitsCommand {
    Vec2 min{};
    Vec2 max{};
    bool on = false;
    bool corners = true; ///< false: ON / OFF only, the corners kept
};
/// DIMBREAK: breaks in a dimension's lines where objects cross them. `mode` Auto: every
/// object crossing; Object: the one at `object`; Manual: the stretch from `p1` to `p2`
/// (taken onto the line nearest them); Remove: every break taken away. The dimension is
/// the one at `pick`, or with `selection` (Multiple) every selected one. One undo step.
struct DimBreakCommand {
    enum class Mode : std::uint8_t { Auto, Object, Manual, Remove };
    Mode mode = Mode::Auto;
    bool selection = false;
    Vec2 pick{};
    double pick_radius = 0.0;
    Vec2 object{};
    Vec2 p1{};
    Vec2 p2{};
    std::uint64_t group = 0;
};
/// EXTRIM (Express Tools): every object crossing the cutting edge at `edge` (a line, arc,
/// circle, ellipse or polyline) trimmed away on the side `side` is on -- inside or outside
/// a closed edge. One undo step.
struct ExtrimCommand {
    Vec2 edge{};
    Vec2 side{};
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};
/// ATTOUT (Express Tools): the attribute values of the selected block references written to
/// `path` as tab-separated text -- HANDLE, BLOCKNAME and a column per tag ("<>" where a
/// block has no such tag) -- for a spreadsheet. ATTIN reads such a file back and sets the
/// values in it, by handle (written as AutoCAD's ATTOUT does, an apostrophe and the handle in
/// hexadecimal, `'2A`; the handle stays through edits, saving and opening), as one undo step.
struct AttOutCommand {
    std::string path;
};
struct AttInCommand {
    std::string path;
    std::uint64_t group = 0;
};
/// INSUNITSDEFSOURCE / INSUNITSDEFTARGET: the units taken for a unitless drawing inserted
/// or attached (source), and for this drawing when it is unitless (target).
struct SetUnitsDefaultsCommand {
    std::uint8_t source = 4;
    std::uint8_t target = 4;
};
/// BASE: the drawing's insertion base point (INSBASE).
/// UCS: the current user coordinate system, and the named ones.
struct UcsCommand {
    enum class Op : std::uint8_t { Set, FromObject, Previous, Save, Delete };
    Op op = Op::Set;
    Ucs ucs{};             ///< Set
    std::string name{};    ///< Save (the current one, under this name), Delete
    Vec2 pick{};           ///< FromObject: the object at this point
    double radius = 0.0;
};
struct SetInsBaseCommand {
    Vec2 base{};
};
/// INSERT of a drawing file: `path` read as the block `name` -- its model space, with
/// its INSBASE as the base point; its own blocks come along by their names, the ones
/// this drawing already has kept as they are. An existing `name` is only replaced
/// when `redefine`.
struct LoadBlockFileCommand {
    std::string path;
    std::string name;
    bool redefine = false;
};
/// GROUP ?: list the groups with their descriptions and member counts.
struct ListGroupsCommand {};
/// PSLTSCALE / MSLTSCALE: whether linetypes in paper space (viewports) and in model
/// space are scaled by the viewport / annotation scale.
struct SetLtscaleModesCommand {
    bool psltscale = true;
    bool msltscale = true;
};

/// A POINT entity (AutoCAD POINT). Points are already stored, drawn, picked, bounded
/// and persisted; this is the command that creates one, which is what the POINT command
/// and DIVIDE/MEASURE all needed.
struct AddPointCommand {
    Vec2 p;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
};

// Add* commands carry an optional EntityProps. Empty => the engine stamps the
// current layer (a fresh user draw); set => exact props (capture/undo/move,
// preserving layer + overrides).
// `celtscale` is the per-entity linetype scale (AutoCAD CELTSCALE, default 1.0); it
// round-trips capture/undo/clipboard for the linetype-dashing entity kinds. The store
// holds it sparsely (not in the hot data struct), so it travels on the command, not props.
struct AddLineCommand {
    Vec2 a;
    Vec2 b;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    double celtscale = 1.0;
};

struct AddPolylineCommand {
    std::vector<Vec2> points;
    bool closed = false;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    /// Per-vertex arc bulges (b = tan(theta/4); 0 = straight). Empty = all straight.
    std::vector<double> bulges = {};
    double celtscale = 1.0;
    /// Widths: empty, or two per vertex (the start and end width of the segment leaving
    /// it); a single pair spreads over every segment. See polyline_width.hpp.
    std::vector<double> widths = {};
    double elevation = 0.0; ///< DXF 38
    double thickness = 0.0; ///< DXF 39
    bool ltype_gen = true;  ///< PolylineData::ltype_gen
    /// PEDIT Fit / Spline (PolylineData::fit): `points` are the fit's, `frame` the vertices
    /// placed; `tangents` (PEDIT Edit vertex Tangent) one per vertex placed, NaN for none.
    std::uint8_t fit = 0;
    std::vector<Vec2> frame = {};
    std::vector<double> tangents = {};
};

struct AddCircleCommand {
    Vec2 center;
    double radius = 0.0;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    double celtscale = 1.0;
};

/// CIRCLE's Ttr and Tan, Tan, Tan: a circle tangent to the objects under the picks --
/// two of them with `radius`, or three (radius 0) solved for. Resolved geometry-side
/// (the picks name lines, circles, arcs, construction lines or polyline segments); the
/// branch nearest the picks is taken, and "Circle does not exist." is reported when
/// none satisfies the constraints.
struct AddCircleTangentCommand {
    std::vector<Vec2> picks;
    double radius = 0.0;      ///< Ttr; 0 = three tangents
    double pick_radius = 0.0; ///< the pick aperture in world units
    std::uint64_t group = 0;
};

struct AddArcCommand {
    Vec2 center;
    double radius = 0.0;
    double start_angle = 0.0; ///< radians, CCW
    double end_angle = 0.0;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    double celtscale = 1.0;
};

struct EraseCommand {
    EraseScope scope = EraseScope::Last;
    std::uint64_t group = 0;
};

/// Undo the most recent command group (command-line `U` / Ctrl+Z).
struct UndoLastGroupCommand {
    /// A command's own [Undo]: the group the command started with. The last group is undone
    /// only when it was made since then (a step that changed nothing leaves none, and the
    /// work before the command stays). 0: the last group, whatever made it (U, Ctrl+Z).
    std::uint64_t since = 0;
    /// The objects the undo brings back are selected, in place of those it takes away
    /// (PEDIT Multiple's Undo: the polylines as they were stay the ones being edited).
    bool reselect = false;
};

/// Redo the most recently undone command group (Ctrl+Y).
struct RedoLastGroupCommand {
    std::uint32_t count = 1; ///< MREDO: this many undone steps (or as many as there are)
};

/// Undo a single most-recent op (a command's in-progress `[Undo]` option).
struct UndoLastOpCommand {};

/// Updates the geometry thread's notion of the cursor so it can compute the
/// active object-snap and publish it in the snapshot. Lightweight and coalesced;
/// never blocks the UI.
struct SetCursorCommand {
    Vec2 world;
    double pick_radius = 0.0; ///< snap aperture in world units (0 disables)
    bool osnap = true;
    std::uint32_t snap_mask = 0xFFFFFFFFu; ///< running-osnap mask (which types are on)
    Vec2 from{};                           ///< previous command point (deferred snaps)
    bool has_from = false;
};

/// Erases the entity nearest `world` within `pick_radius` (cursor-pick, via the
/// shared spatial index). Undoable.
struct ErasePickCommand {
    Vec2 world;
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};

// ---------------------------------------------------------------------------
// Phase 7 -- selection (the rubber-band visual is render-side; these mutate the
// geometry-side selection set) and modify operations on the selection.
// ---------------------------------------------------------------------------

/// Select the entity nearest `world` within `radius` (single-click pick).
struct SelectPickCommand {
    Vec2 world;
    double radius = 0.0;
    bool additive = false; ///< Shift: add to selection rather than replace
    /// True while a command is at its "Select objects:" prompt: the engine then echoes
    /// AutoCAD's "N found" / "N found, M total" through the status channel. Off for idle
    /// selection, where that would be noise.
    bool announce = false;
    bool remove = false; ///< take the object OUT of the selection (Remove mode)
    /// Shift + click (PICKADD 2): an object already selected comes out, one that is not
    /// goes in.
    bool toggle = false;
    /// Selection cycling: when several objects lie within the aperture, publish them as
    /// `pick_candidates` (the UI offers the list) besides picking the nearest.
    bool cycle = false;
};

/// Box select. `crossing` false = window (entities fully enclosed), true =
/// crossing (entities touched/crossed).
struct SelectWindowCommand {
    Vec2 min;
    Vec2 max;
    bool crossing = false;
    bool additive = false;
    bool announce = false; ///< see SelectPickCommand::announce
    bool remove = false;   ///< Remove mode: take the caught objects out instead
};

struct SelectAllCommand {
    bool announce = false; ///< "N found" at a "Select objects:" prompt
    bool remove = false;   ///< after Remove: ALL takes everything out
};
struct ClearSelectionCommand {
    bool as_previous = false; ///< the set is what "Select objects: Previous" finds next
};

/// The rest of AutoCAD's "Select objects:" answers (issue #46). Each accumulates into
/// the selection (or takes out of it with `remove`) and, with `announce`, echoes
/// "N found" / "N found, M total" the way a pick or window does.
struct SelectFenceCommand {
    std::vector<Vec2> points; ///< the fence: every object it crosses is selected
    bool remove = false;
    bool announce = true;
};
struct SelectPolygonCommand {
    std::vector<Vec2> points; ///< WPolygon (inside) / CPolygon (inside or crossed); a lasso
    bool crossing = false;
    bool remove = false;
    bool announce = true;
};
/// Last: the most recently created object still on screen.
struct SelectLastCommand {
    bool remove = false;
    bool announce = true;
};
/// Previous: the selection set the last edit command worked on.
struct SelectPreviousCommand {
    bool announce = true;
    bool remove = false; ///< after Remove: takes the previous selection out
};
/// Group: every member of the named group.
struct SelectGroupCommand {
    std::string name;
    bool remove = false;
    bool announce = true;
};
/// Undo: the selection as it was before the last pick / window / keyword.
struct SelectUndoCommand {};
/// One object by handle (the selection-cycling list, a right-click choice).
struct SelectHandleCommand {
    EntityHandle handle;
    bool additive = false;
    bool announce = false;
};
/// What a window, crossing, polygon or fence WOULD select right now, published as
/// `preview_line_vertices` for the drag highlight (SELECTIONPREVIEW); an empty command
/// clears it. Read-only.
struct SelectPreviewCommand {
    Vec2 min{};
    Vec2 max{};
    std::vector<Vec2> polygon; ///< a lasso / polygon (else the box)
    bool crossing = false;
    bool fence = false;
};
/// SELECTSIMILAR: every object of the same kind as a selected one that also matches it
/// in the properties `mode` names (SELECTSIMILARMODE bits: 1 colour, 2 layer, 4
/// linetype, 8 linetype scale, 16 lineweight, 32 plot style, 64 object style (text,
/// dimension, table style), 128 name (block name)). AutoCAD's default is 130.
struct SelectSimilarCommand {
    std::uint32_t mode = 130;
};
/// QSELECT / FILTER: choose by object type and one property. `kind` -1 = any type,
/// kWipeout a wipeout (Hatch, then, is the hatches that are not).
/// `property`: 0 none (the type alone), 1 colour (`text` "ByLayer" or "r,g,b"), 2 layer
/// name, 3 linetype name, 4 lineweight (hundredths of a mm), 5 linetype scale, 6
/// radius, 7 length, 8 text contents, 9 block name, 10 text height, 11 area.
/// `op`: 0 equals, 1 not equal, 2 greater than, 3 less than, 4 wildcard match
/// (`*` and `?`). `whole_drawing` false looks at the current selection only;
/// `include` false keeps everything BUT the matches; `append` adds to the selection.
struct SelectFilterCommand {
    static constexpr int kWipeout = 100;
    int kind = -1;
    std::uint8_t property = 0;
    std::uint8_t op = 0;
    double number = 0.0;
    std::string text;
    bool whole_drawing = true;
    bool include = true;
    bool append = false;
};
/// ISOLATEOBJECTS (0: hide everything but the selection), HIDEOBJECTS (1: hide the
/// selection), UNISOLATEOBJECTS (2: show everything again). Hidden objects are neither
/// drawn nor selectable until shown; the flag travels with the object (saved).
struct IsolateObjectsCommand {
    std::uint8_t mode = 0;
};
/// OOPS: bring back the objects the last ERASE removed, without undoing what came
/// after it. One undo group of its own.
struct OopsCommand {
    std::uint64_t group = 0;
};

/// Erases all currently-selected entities as one undo group (Delete key).
struct EraseSelectionCommand {
    std::uint64_t group = 0;
};

/// Translate all selected entities by `delta` (one undo group).
struct MoveSelectionCommand {
    Vec2 delta;
    std::uint64_t group = 0;
    bool say = false; ///< MOVE: say what was done ("Moved."), or that fixed objects stayed
};

/// DIMCONTINUE / DIMBASELINE (issue #28). Placement helpers over the EXISTING
/// Linear/Aligned types rather than new DimTypes: they only decide where the next
/// dimension's def points and dimension line go, relative to the previous dimension.
/// `baseline` false = continue the chain from the previous second extension line;
/// true = stack from the previous FIRST extension line, offset by the baseline spacing.
struct ChainDimensionCommand {
    Vec2 at;              ///< the new second extension-line origin (Select: the pick)
    bool baseline = false;
    std::uint64_t group = 0;
    /// Add the next dimension; Select the dimension at `at` to go on from (its extension
    /// line -- or ray -- nearer `at` is the one gone on from); Start a run (from the last
    /// dimension drawn); Back to the dimension gone on from before the last Add (Undo).
    enum class Op : std::uint8_t { Add, Select, Start, Back };
    Op op = Op::Add;
    double spacing = 0.0;     ///< DIMBASELINE Offset (0 = the style's, 1.5 text heights)
    double pick_radius = 0.0; ///< Select
};

/// DIM's aliGn and Distribute, on the selected dimensions: Align puts each on the base
/// dimension's line (parallel ones), arc (concentric angular ones) or leader end (ordinate
/// ones of the same datum); DistributeEqual spaces parallel dimensions evenly between the
/// two outermost; DistributeOffset stacks them `offset` apart outward from the base. The
/// base is the dimension at `base_pick` (not needed for DistributeEqual). One undo step.
struct DimArrangeCommand {
    enum class Op : std::uint8_t { Align, DistributeEqual, DistributeOffset };
    Op op = Op::Align;
    Vec2 base_pick{};
    double radius = 0.0;
    double offset = 0.0;
    std::uint64_t group = 0;
};
/// DIMLAYER: the layer new dimensions go on -- by name, or the layer of the object at
/// `pick`; an empty name (or ".") is the current layer.
struct SetDimLayerCommand {
    std::string name;
    std::optional<Vec2> pick{};
    double radius = 0.0;
};
/// DIMEDIT and DIMTEDIT, on the dimension at `pick` (unset: the selected dimensions).
/// Home puts the text back where it is laid out, at its own angle; New replaces the text
/// (`text`, "<>" the measurement, empty the measurement alone); Rotate sets the text's
/// angle (`angle`); Oblique sets a linear or aligned dimension's extension lines at
/// `angle` (0 square); Move puts the text at `to`, as dragging its grip does; Left, Right
/// and Center slide a linear or aligned dimension's text along its line to the first
/// extension line, the second, or the middle. One undo step.
struct DimEditCommand {
    enum class Op : std::uint8_t { Home, New, Rotate, Oblique, Move, Left, Right, Center };
    Op op = Op::Home;
    std::string text;
    double angle = 0.0;
    std::optional<Vec2> pick{};
    double radius = 0.0;
    Vec2 to{};
    std::uint64_t group = 0;
};
/// QDIM: dimensions for the selected geometry, their lines through `at`. The points are
/// the ends of lines, arcs and polyline segments, points, and the centres of circles;
/// `at` above or below them makes horizontal dimensions, beside them vertical ones.
/// Continuous chains the points in turn; Staggered nests pairs from the outside in;
/// Baseline measures each from the first; Ordinate gives each point's X (or Y), its
/// leader ending at `at`; Radius and Diameter dimension each circle and arc, the text
/// toward `at`. Staggered and Baseline stack `spacing` apart (0: the style's baseline
/// spacing, 1.5 text heights). One undo group.
struct QuickDimCommand {
    enum class Mode : std::uint8_t { Continuous, Staggered, Baseline, Ordinate, Radius, Diameter };
    Mode mode = Mode::Continuous;
    Vec2 at{};
    double spacing = 0.0;
    std::uint64_t group = 0;
    /// datumPoint: where Baseline dimensions start and Ordinate ones measure from (unset:
    /// the first point, and 0,0).
    std::optional<Vec2> datum{};
    /// Edit: the dimension points taken out (each the one within `pick_radius` of a pick) and
    /// the points put in.
    std::vector<Vec2> removed{};
    std::vector<Vec2> added{};
    double pick_radius = 0.0;
    /// seTtings: the objects' intersections come first where they and an end are at one
    /// place along the dimensions (Intersection), or the ends do (Endpoint).
    bool intersection_priority = false;
};
/// DIMOVERRIDE: the selected dimensions take these dimension variables as their own
/// (apply_dim_override), or with `clear` drop all of theirs. One undo step.
struct SetDimOverrideCommand {
    std::vector<std::pair<std::string, double>> vars;
    bool clear = false;
    std::uint64_t group = 0;
};
/// DIMCENTER: a centre mark on the circle or arc at `pick` -- a cross of lines `size`
/// out from the centre each way (0: half the current style's arrow size, the mark a
/// radius dimension draws); with `lines` also centre lines from a gap past the mark to
/// `size` beyond the circle. One undo step.
struct AddCenterMarkCommand {
    Vec2 pick{};
    double radius = 0.0;
    double size = 0.0;
    bool lines = false;
    std::uint64_t group = 0;
    bool center_linetype = false; ///< CENTERMARK: the centre lines in the Center linetype
    bool associative = false;     ///< CENTERMARK: one object that follows the circle or arc
};

/// Inquiry (issue #30). Read-only queries resolved on the geometry thread and reported
/// through the existing status channel -- the UI never touches the store, and no data
/// model changes. `AREA` reports area + perimeter of the entity under `at`; `LIST` dumps
/// its type, layer and defining parameters.
struct AreaQueryCommand {
    Vec2 at;
    double pick_radius = 0.0;
    /// AREA's running total (issue #63): 0 reports the one value, 1 adds it to the total,
    /// -1 subtracts it; `reset` starts the total at zero first. `from_points` reports the
    /// polygon the command measured itself (`points_area`, `points_perimeter`) instead of
    /// picking an object. `height` > 0 reports a volume too (MEASUREGEOM Volume).
    std::int8_t mode = 0;
    bool reset = false;
    bool from_points = false;
    double points_area = 0.0;
    double points_perimeter = 0.0;
    double height = 0.0;
};
struct ListQueryCommand {
    Vec2 at;
    double pick_radius = 0.0;
    /// LIST every selected object (the "Select objects:" form) instead of the one under `at`.
    bool selection = false;
    /// DBLIST: every object in the drawing.
    bool everything = false;
};
/// MEASUREGEOM (issue #63): `what` 0 Radius (an arc or circle under `at`), 1 Angle (two
/// lines under `at` and `at2`, one arc, or a circle under `at` with a second point `at2`),
/// 2 Quick (the object's own measurements), 3 Angle at a vertex `at` between the points
/// `at2` and `at3`.
struct MeasureQueryCommand {
    Vec2 at;
    Vec2 at2{};
    Vec2 at3{};
    double pick_radius = 0.0;
    std::uint8_t what = 0;
};
/// MASSPROP: the area properties of the selection's closed shapes.
struct MassPropQueryCommand {};
/// REGION makes the closed shapes and joined ends of the selection regions; UNION and INTERSECT
/// make the selected regions one. SUBTRACT: SubtractFrom keeps the selection as what is
/// subtracted from, and Subtract takes the regions selected next away from it.
struct RegionCommand {
    enum class Op : std::uint8_t { Create, Union, Intersect, SubtractFrom, Subtract };
    Op op = Op::Create;
    std::uint64_t group = 0;
};
/// TIME: 0 display, 1 timer on, 2 timer off, 3 reset the timer.
struct TimeCommand {
    std::uint8_t op = 0;
    int next_save_seconds = -1; ///< until the next automatic save (-1: there is none)
};
/// STATUS: the drawing's counts, extents and current settings; `modes` is the line the
/// command layer knows (snap, grid, ortho, polar).
struct StatusQueryCommand {
    std::string modes;
};
/// DWGPROPS: set the drawing's summary information. (Named `summary`, not `props`: the
/// add-command visitors treat a `props` member as an entity's optional properties.)
struct SetDrawingPropsCommand {
    DrawingProps summary;
};

/// STRETCH (AutoCAD): move the selection by `delta` under AutoCAD's rule --
///
///   * an object CROSSED by a crossing window has only the vertices and endpoints that
///     lie inside that window moved (partly enclosed => stretched);
///   * an object completely enclosed by the window, or selected individually (a pick or
///     an ordinary window), is MOVED whole.
///
/// The crossing windows are the ones that built the current selection; the engine
/// remembers them as the selection is made (see GeometryEngine::stretch_windows_), so
/// the command only supplies the displacement. That is also what lets objects selected
/// BEFORE the command (noun-verb) stretch correctly: the window that picked them is
/// still on record.
struct StretchSelectionCommand {
    Vec2 delta;
    std::uint64_t group = 0;
};

/// The live STRETCH rubber-band. While `active`, every publish previews the selection
/// stretched by `delta` -- on a scratch store, exactly as a grip drag does, so the real
/// store and the op-log are untouched until the command commits. The preview is built by
/// the SAME function as the commit, so what is shown is what will land.
struct StretchPreviewCommand {
    Vec2 delta;
    bool active = true;
};

/// The live rubber-band of ROTATE and SCALE. While `active`, every publish previews the
/// whole selection under the transform -- on the same scratch store and through the same
/// channel as a grip drag -- so the ghost is re-tessellated at the current zoom and every
/// entity kind (text, hatches, dimensions, blocks) appears where the commit will put it.
/// Built by the same transform helpers the commit runs, so the band cannot differ from
/// the result. Move and Mirror are accepted for completeness (a client may prefer this
/// band to the render-side ghost).
struct TransformPreviewCommand {
    enum class Kind : std::uint8_t { Move, Rotate, Scale, Mirror };
    Kind kind = Kind::Move;
    Vec2 base;          ///< the base point (Move: from; Mirror: the axis' first point)
    Vec2 to;            ///< Move: the destination; Mirror: the axis' second point
    double param = 0.0; ///< Rotate: the angle in radians; Scale: the factor
    bool active = true; ///< false ends the band (the commit ends it on its own)
};

/// Copy all selected entities by `delta`, leaving the originals.
struct CopySelectionCommand {
    Vec2 delta;
    std::uint64_t group = 0;
};

/// Mirror the selection across the line a..b; optionally erase the originals.
struct MirrorSelectionCommand {
    Vec2 a;
    Vec2 b;
    bool erase_source = false;
    std::uint64_t group = 0;
};

/// DIMASSOC, DIMDISASSOCIATE and DIMREASSOCIATE (#59). A dimension is associative when the
/// points it measures follow the objects they are on: MOVE, ROTATE, SCALE, MIRROR (erasing the
/// source) and grip edits of those objects take the dimension's points along.
struct DimAssocCommand {
    enum class Op : std::uint8_t {
        Variable,     ///< DIMASSOC: whether new dimensions are (2) or not (0, 1)
        Disassociate, ///< the selected dimensions no longer follow
        Reassociate,  ///< the selected dimensions follow again
        HatchVariable, ///< HPASSOC: whether new hatches follow their boundaries (1) or not (0)
        MeasureInit,   ///< MEASUREINIT: the MEASUREMENT new drawings start with (and their linetypes)
        MeasureInitNow, ///< the same at start-up, for the empty drawing open then too
        /// DIMREASSOCIATE point by point: `dim`'s definition points become `points` (as
        /// RenderSnapshot::SelectedDim lists them), or, `pick` set, a radial one measures the
        /// circle or arc picked there; it follows the objects they are on.
        Points,
    };
    Op op = Op::Variable;
    std::uint8_t value = 2;
    std::uint64_t group = 0;
    EntityHandle dim{};
    std::vector<Vec2> points{};
    std::optional<Vec2> pick{};
    double pick_radius = 0.0;
};

/// MIRRTEXT: whether MIRROR reflects text (1) or keeps it readable (0, the default).
struct SetMirrtextCommand {
    bool mirror_text = false;
};

/// The current entity properties (AutoCAD's CECOLOR / CELTYPE / CELWEIGHT): what a fresh
/// object is drawn with -- ByLayer by default, or an override -- on top of the current
/// layer. The layer and space fields of `props` are ignored (the store's current ones
/// apply). A setting, not an edit: neither undoable nor a modification of the drawing.
/// (Named `current`, not `props`: the property visitors treat a `props` member as an add
/// command's optional properties.)
struct SetCurrentPropsCommand {
    EntityProps current;
};

/// Offset the entity nearest `pick` by `distance` toward `side`.
struct OffsetPickCommand {
    Vec2 pick;
    double radius = 0.0;
    double distance = 0.0;
    Vec2 side;
    std::uint64_t group = 0;
    bool through = false;          ///< [Through]: `side` is the point the offset passes through
    bool erase_source = false;     ///< [Erase]: the source goes once the offset exists
    bool to_current_layer = false; ///< [Layer] Current: the offset lands on the current layer
    bool from_last = false;        ///< [Multiple]: offset the last offset made, not the pick
    std::uint8_t gap_type = 0;     ///< OFFSETGAPTYPE: 0 extend, 1 fillet, 2 chamfer
};

/// OFFSET's side prompt: the offset a click at the cursor would make, shown while the
/// cursor moves (the engine follows its own cursor; this names the object and the
/// distance). `active` false ends it. A rubber band: no edit, nothing to undo.
struct OffsetPreviewCommand {
    Vec2 pick;
    double radius = 0.0;
    double distance = 0.0;
    bool through = false;
    bool from_last = false;
    std::uint8_t gap_type = 0;
    bool active = true;
};

/// Trim the (line) entity nearest `pick` to its nearest intersections.
struct TrimPickCommand {
    Vec2 pick;
    double radius = 0.0;
    std::uint64_t group = 0;
    /// Quick mode (AutoCAD's default): an object with nothing to trim it to is deleted.
    bool quick = true;
};
/// TRIM / EXTEND by a path: every object a freehand path or a fence crosses is trimmed
/// (or extended) as if picked where it is crossed -- one undo step for the whole path.
/// `window` (Crossing): `path` holds a window's two corners; each object crossing its edge
/// is taken once, where the edge first meets it going clockwise from the first corner,
/// and an object wholly inside it at its middle.
struct TrimPathCommand {
    std::vector<Vec2> path;
    bool extend = false;
    double radius = 0.0;
    std::uint64_t group = 0;
    bool window = false;
    /// Quick mode: an object with nothing to trim it to is deleted.
    bool quick = true;
};
/// TRIM / EXTEND's hover preview: the part a pick at `at` would trim away (or, with
/// `extend`, the extension it would add) drawn as a rubber band; Quick mode shows an object
/// with nothing to trim it to as going whole. `active` false ends it.
struct TrimPreviewCommand {
    Vec2 at{};
    double radius = 0.0;
    bool extend = false;
    bool quick = true;
    bool active = false;
};
/// HATCH's pick (#41): the area a pick at `at` would fill, outlined while the cursor rests
/// there. `active` false ends it.
struct HatchPreviewCommand {
    Vec2 at{};
    bool active = false;
};
/// FILLET / CHAMFER's hover preview: what a second pick at `at` would make with the first
/// object (picked at `first`) -- the objects as they would be and the arc or bevel -- made by
/// the same code on copies. `active` false ends it.
struct FilletPreviewCommand {
    Vec2 first{};
    Vec2 at{};
    double radius = 0.0;
    double pick_radius = 0.0;
    bool trim = true;
    bool chamfer = false;
    double d1 = 0.0;
    double d2 = 0.0;
    bool active = false;
    double chamfer_angle = -1.0; ///< CHAMFER's Angle method (radians): d2 from the corner
};
/// TRIM / EXTEND's cutting (boundary) edges: every object (Quick mode, or Enter at
/// `Select objects or <select all>:`), or the current selection (Standard mode's chosen
/// edges; it stays selected, so it shows, until the edges go back to All). `edge_extend`
/// is Edge=Extend: a line edge counts along its whole infinite line and an arc edge round
/// its whole circle. EdgeMode changes only that.
struct SetTrimEdgesCommand {
    enum class Op : std::uint8_t { All, FromSelection, EdgeMode };
    Op op = Op::All;
    bool edge_extend = false;
};

/// Join the picked lines/arcs/open polylines into a single polyline. `picks[0]` is the
/// source (its layer/props are inherited); the rest are candidates. Endpoints must meet
/// within `radius` (the snap tolerance); candidates that don't connect are skipped (and
/// counted). A chain whose ends meet -> a closed polyline. One undo group.
struct JoinPickCommand {
    std::vector<Vec2> picks;
    double radius = 0.0;
    std::uint64_t group = 0;
    /// JOIN cLose: the arc (elliptical arc) at the first pick made whole -- a circle (ellipse).
    bool close = false;
    /// PEDIT's Join: always a polyline of what touches (within `radius`), never JOIN's one
    /// line or arc of the same kind with the gaps bridged.
    bool polyline = false;
};

/// Join every currently-selected line/arc/open polyline that shares endpoints (within
/// `radius`, the snap tolerance) -- each connected chain becomes one polyline; a chain
/// whose ends meet becomes closed. AutoCAD noun-verb JOIN (select objects, then JOIN).
/// One undo group. Entities that connect to nothing else selected are left untouched.
struct JoinSelectionCommand {
    double radius = 0.0;
    std::uint64_t group = 0;
    bool polyline = false; ///< PEDIT Multiple's Join: see JoinPickCommand::polyline
    /// PEDIT Multiple's Jointype, for ends apart by up to `radius`: 0 Extend (the straight
    /// segments either side extended or trimmed to meet), 1 Add (a straight segment across the
    /// gap), 2 Both (extended where they can be, else one added).
    std::uint8_t jointype = 0;
};

/// Rotate the selection by `angle` (radians) about `base`.
struct RotateSelectionCommand {
    Vec2 base;
    double angle = 0.0;
    std::uint64_t group = 0;
    bool copy = false; ///< ROTATE [Copy]: leave the originals, rotate copies
};

/// Scale the selection by `factor` about `base`.
struct ScaleSelectionCommand {
    Vec2 base;
    double factor = 1.0;
    std::uint64_t group = 0;
    bool copy = false; ///< SCALE [Copy]
};

/// Rectangular array of the selection: rows x cols, spaced by (dx, dy).
struct ArrayRectCommand {
    int rows = 1;
    int cols = 1;
    double dx = 0.0;
    double dy = 0.0;
    /// AutoCAD's "Axis angle": rotates the row/column AXES about the base point while
    /// each copy keeps its own orientation. 0 = world-aligned, the usual case.
    double angle = 0.0;
    std::uint64_t group = 0;
    /// dx and dy one and a half times the selection's width and height (ARRAYRECT's default).
    bool auto_spacing = false;
    bool associative = false; ///< one object, an associative array (BlockArray), in place of copies
    Vec2 base{};              ///< its base point; the centre of the selection's extents without one
    bool has_base = false;
};

/// Polar array of the selection: `count` copies around `center` spanning
/// `total_angle` (radians); `rotate_items` rotates each copy to match. `rows` rings of
/// them, each `row_spacing` farther out from the centre than the one before (ROWs).
///
/// The base point is the point of the selection that goes round the centre when the
/// items are not rotated, and that the rows move out from: `base` when `has_base`;
/// otherwise the centre of the selection's extents (ARRAY's <centroid>), or each object's
/// own reference point when `own_anchors` (-ARRAY and the Array window, AutoCAD's classic
/// array, without a base point).
struct ArrayPolarCommand {
    Vec2 center;
    int count = 1;
    double total_angle = 0.0;
    bool rotate_items = true;
    std::uint64_t group = 0;
    int rows = 1;
    double row_spacing = 0.0;
    Vec2 base{};
    bool has_base = false;
    bool own_anchors = false;
    bool associative = false; ///< as ArrayRectCommand's
};

/// Path array of the selection (AutoCAD ARRAYPATH): distribute `count` items along the
/// entity under `pick`, which may be any tessellable curve (line, arc, circle, polyline,
/// spline). The path itself is NOT consumed -- it stays in the drawing, as AutoCAD does.
///
/// `spacing` selects the two AutoCAD methods, mirroring DIVIDE vs MEASURE:
///   0  -- Divide:  `count` items spread over the whole path.
///   >0 -- Measure: items every `spacing` along the path; `count` caps how many (0 = as
///         many as fit).
/// `align` rotates each copy to the path tangent; otherwise copies keep their original
/// orientation and only translate.
struct ArrayPathCommand {
    Vec2 pick;                 ///< picks the path curve
    double pick_radius = 0.0;
    int count = 0;
    double spacing = 0.0;
    bool align = true;
    Vec2 base;                 ///< the point on the selection that rides the path
    bool has_base = false;     ///< false = use the selection's own anchor
    std::uint64_t group = 0;
    /// Measure's spacing one and a half times the selection's width (ARRAYPATH's default).
    bool auto_spacing = false;
    /// Rows (#51): the items repeated `rows` times, each row `row_spacing` from the last
    /// across the path -- to its left, to the right when negative -- as the path's offsets.
    int rows = 1;
    double row_spacing = 0.0;
    /// Tangent direction (#51): the direction (radians) in the selection that is set along the
    /// path at the first item, every item turned with it. None: the selection as drawn.
    std::optional<double> tangent;
    bool associative = false; ///< as ArrayRectCommand's
};

/// -HATCHEDIT on the selected hatches: Disassociate (they no longer follow their
/// boundaries), separate Hatches (each outer loop, with the islands inside it, a hatch of
/// its own), hatch COlor (ByLayer when `by_layer`), LAyer (`layer`; empty: the current one).
/// One undo step.
struct HatchEditCommand {
    /// Origin: `origin`, or with `origin_corner` (1 bottom left, 2 bottom right, 3 top left, 4 top
    /// right, 5 centre) that point of the boundary's extents. AddAreas: the areas around
    /// `points` (as HATCH picks them) added; RemoveBoundaries: the boundary of the hatch nearest
    /// each of `points`, within `radius`, taken out (one is always left).
    /// Associate: associative again. Transparency: `transparency` (0..90, or EntityProps'
    /// ByLayer / ByBlock). Style: the islands kept by `mode` -- 0 Normal (all), 1 Outer (the
    /// outermost ones), 2 Ignore (none). DrawOrder by `mode`: 1 to the back, 2 to the front,
    /// 3 behind the objects the boundary lies on, 4 in front of them.
    enum class Op : std::uint8_t {
        Disassociate,
        Separate,
        Color,
        Layer,
        Origin,
        AddAreas,
        RemoveBoundaries,
        Associate,
        Transparency,
        Style,
        DrawOrder,
    };
    Op op = Op::Disassociate;
    Rgb color{};
    bool by_layer = true;
    std::string layer{};
    std::uint64_t group = 0;
    Vec2 origin{};
    std::uint8_t origin_corner = 0;
    std::vector<Vec2> points{};
    double radius = 0.0;
    std::uint8_t mode = 0;
    std::uint8_t transparency = EntityProps::kTransparencyByLayer;
};

/// BLOCKREPLACE: every reference of block `from` (nested ones in other blocks too) made a
/// reference of block `to`, where it was, at its scale and rotation, its attribute values
/// kept by tag. One undo step; `from`'s definition stays until PURGE (a purge is not undone,
/// and the undo step still names it).
struct ReplaceBlockCommand {
    std::string from;
    std::string to;
    std::uint64_t group = 0;
};

/// DRAWORDER and its relatives: the selection drawn over everything (Front) or under it
/// (Back); Keep notes the selection as the objects to move, and Above / Under then put them
/// just over / under the objects selected now (the reference objects). TEXTTOFRONT brings the
/// drawing's text (`kinds` 1), dimensions (2) and leaders (4) to the front; HATCHTOBACK sends
/// its hatches (wipeouts too) to the back. Each one undo step.
struct DrawOrderCommand {
    enum class Op : std::uint8_t { Front, Back, Keep, Above, Under, TextToFront, HatchToBack };
    Op op = Op::Front;
    std::uint8_t kinds = 7;
    std::uint64_t group = 0;
};

/// ATTSYNC: every reference of `block` (a name; `*` or a wild card for several; empty, the
/// block of the reference under `pick`) given its block's attributes as they are now -- the
/// values it has kept, a default for an attribute it lacks, none past the last.
struct AttSyncCommand {
    std::string block;
    Vec2 pick{};
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};

/// The Layer Properties Manager's group filters, as they now are (New Group Filter, Delete).
struct SetLayerFiltersCommand {
    std::vector<LayerGroupFilter> filters;
};

/// A hatch pattern found in a .pat file, brought into the drawing so its hatches draw with
/// it and keep it (as AutoCAD keeps the pattern with the hatch).
struct AddPatternCommand {
    hatch::Pattern pattern;
};

/// The array being set up, drawn at once and again at each change (ARRAYRECT, ARRAYPOLAR,
/// ARRAYPATH): `type` 1 rectangular, 2 polar, 3 path, with that one's settings; 0 ends it.
struct ArrayPreviewCommand {
    std::uint8_t type = 0;
    ArrayRectCommand rect{};
    ArrayPolarCommand polar{};
    ArrayPathCommand path{};
};

/// Extend the (line) entity nearest `pick` to the nearest boundary edge.
struct ExtendPickCommand {
    Vec2 pick;
    double radius = 0.0;
    std::uint64_t group = 0;
};

/// Fillet two picked lines with a tangent arc of `radius` (0 = clean corner).
struct FilletPickCommand {
    Vec2 pick1;
    Vec2 pick2;
    double radius = 0.0;
    double pick_radius = 0.0;
    std::uint64_t group = 0;
    bool trim = true; ///< FILLET's Trim mode: false keeps the objects and only adds the arc
};

/// FILLET [Polyline]: every corner of the polyline under the pick rounded at `radius`
/// (corners the radius does not fit are left, and counted in the report).
struct FilletPolylineCommand {
    Vec2 pick;
    double radius = 0.0;
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};

/// Chamfer two picked lines, beveling `dist1`/`dist2` from the corner.
struct ChamferPickCommand {
    Vec2 pick1;
    Vec2 pick2;
    double dist1 = 0.0;
    double dist2 = 0.0;
    double pick_radius = 0.0;
    std::uint64_t group = 0;
    bool trim = true; ///< CHAMFER's Trim mode: false keeps the lines and only adds the bevel
    /// The Angle method (radians, < 0: the Distance method): the bevel leaves the first
    /// line `dist1` from the corner at this angle to it, and `dist2` is worked out from
    /// the corner's own angle.
    double angle = -1.0;
};

/// CHAMFER [Polyline]: every corner of the polyline under the pick bevelled by the two
/// distances (the first along the segment into the corner).
struct ChamferPolylineCommand {
    Vec2 pick;
    double dist1 = 0.0;
    double dist2 = 0.0;
    double pick_radius = 0.0;
    std::uint64_t group = 0;
    double angle = -1.0; ///< the Angle method, as ChamferPickCommand's
};

/// Persistence (geometry-thread). `dxf` selects the DXF codec over the native
/// format. Save reads the store to disk; Open/New replace the drawing as ONE
/// store operation (store left unchanged if a load fails).
struct SaveDocumentCommand {
    std::string path;
    bool dxf = false;
    int dxf_version = 2000; ///< io::DxfVersion: 12 for R12, 2000 ... 2018
};
struct OpenDocumentCommand {
    std::string path;
    bool dxf = false;
    /// Multi-document: true (the UI default) loads into a NEW tab and activates it,
    /// leaving other documents untouched; false replaces the active document in place
    /// (legacy / tests). `name` is the tab display name (empty -> derived from the path).
    bool new_tab = false;
    std::string name;
    /// The file is an automatic save of the drawing `original` ("" = it was never saved): the
    /// tab opens unsaved and with no path of its own, so saving asks where to. Needs new_tab.
    bool recovered = false;
    /// Also the DWG that a DXF was converted from: images and references are found beside it.
    std::string original{};
    bool read_only = false; ///< saved only under another name (somebody else has it open)
};
/// SAVETIME: writes a copy of every drawing with unsaved changes to `folder`, with a note of
/// what it is a copy of (io::AutosavedDrawing). The drawings stay unsaved. Saving or closing a
/// drawing removes its copy.
struct AutosaveCommand {
    std::string folder;
};
/// Resets the ACTIVE document to an empty drawing in place (internal/test reset). For a
/// new TAB use CreateDocumentCommand.
struct NewDocumentCommand {};

// --- Multi-document (Phase A) ----------------------------------------------
/// Create a new empty untitled document in a new tab and make it active.
struct CreateDocumentCommand {
    std::string name; ///< display name; empty -> the engine assigns "DrawingN"
};
/// Make the document with this id active. The previous active document is parked
/// (its store/undo/selection/dirty preserved in memory); the next snapshot is built
/// from the new active document.
struct SwitchDocumentCommand {
    std::uint64_t id = 0;
};
/// Close the document with this id. Closing the last remaining document resets it to a
/// fresh empty drawing (the app always has one active document). Dirty prompting is the
/// UI's responsibility before this is sent.
struct CloseDocumentCommand {
    std::uint64_t id = 0;
};

// --- Cross-document clipboard (Phase B) ------------------------------------
/// Copy the current selection into the engine's in-process clipboard (snapshots the
/// entities + the source document's layer/dimstyle/block tables, so paste works even
/// after switching or closing the source). Read-only; does not modify any document.
struct CopyClipboardCommand {
    /// COPYBASE: the point the clip is placed by when pasted (else its lower-left corner).
    std::optional<Vec2> base{};
};
/// Cut = copy the selection to the clipboard, then erase it (one undo group).
struct CutClipboardCommand {
    std::uint64_t group = 0;
    std::optional<Vec2> base{}; ///< CUTBASE
};
/// Musa CAD objects copied in another window (the system clipboard's native drawing text):
/// pasted as PasteClipboardCommand pastes the engine's own clip.
struct PasteDocumentCommand {
    std::string native_text;
    Vec2 at{};
    std::uint64_t group = 0;
    bool at_cursor = true;
    /// Only take it as the clip (PASTECLIP's preview follows it; the paste comes after).
    bool load_only = false;
    /// The base point it was copied with (COPYBASE); none = its lower-left corner.
    std::optional<Vec2> base{};
    /// What a module drew, not a paste: the clipboard and the selection stay as they are, and
    /// objects on layer 0 go on the current layer.
    bool place = false;
};
/// All that one run of a module changes, sent when the run has ended well: every part of it is
/// done, as one undo step, or none is.
struct ModuleEditCommand {
    /// A dimension's text and tolerance anew; what is not given stays.
    struct Dimension {
        EntityHandle handle{};
        std::optional<std::string> text;
        std::optional<DimTolerance> tolerance;
    };
    /// A block reference's place, size, block and attribute values anew; what is not given stays,
    /// and so do its layer, colour, space, draw order and groups.
    struct Reference {
        EntityHandle handle{};
        std::optional<Vec2> position;
        std::optional<double> rotation;
        std::optional<double> scale_x;
        std::optional<double> scale_y;
        std::optional<std::string> block;                              ///< by name, in the drawing once the run's objects are in it
        std::vector<std::pair<std::string, std::string>> attributes; ///< tag and value
    };
    std::vector<PasteDocumentCommand> place;
    std::vector<EntityHandle> erase;
    std::uint64_t document = 0; ///< the drawing `erase` is about; 0: whichever is in front
    std::uint64_t group = 0;
    std::vector<Dimension> dimensions;
    std::vector<Reference> references;
};
/// PASTECLIP's placement: the clip's objects drawn at `at` (by its base) until the paste,
/// or no longer (`active` false). A rubber band only; the drawing is not touched.
struct PastePreviewCommand {
    Vec2 at{};
    bool active = false;
};
/// Paste the clipboard into the ACTIVE document at `at` (the clip's reference point lands
/// there), remapping layer/dimstyle/block references by NAME into the active document's
/// tables (creating any that are missing). The pasted entities become the selection. One
/// undo group. Enables cross-document copy/paste + tab-to-tab drag.
struct PasteClipboardCommand {
    Vec2 at;
    std::uint64_t group = 0;
    /// true: place the clip's reference point at `at` (paste-at-cursor, Ctrl+V). false:
    /// keep the entities' original world coordinates (offset 0) -- used by tab-to-tab drag.
    bool at_cursor = true;
};

// --- Annotation (Phase 13): text + dimensions -------------------------------

/// Single-line text. `justify`: 0 left, 1 centre, 2 right. `font` is the font name
/// ("" = the built-in stroke font); resolved to the store's font-table index on apply.
struct AddTextCommand {
    Vec2 pos;
    double height = 2.5;
    double rotation = 0.0;
    std::uint8_t justify = 0;
    std::string content;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::string font{}; ///< font name ("" = stroke "Standard")
    /// Text style NAME ("" = Standard). Resolved to the style table on add; a style
    /// with a font supplies the font when `font` is empty.
    std::string style{};
    /// Aligned and Fit (justify 3 and 5): the second end of the baseline.
    Vec2 align{};
    /// The text's own width factor, on top of its style's.
    double width_factor = 1.0;
    /// The text's own generation flags (DXF 71): kTextBackward (2), kTextUpsideDown (4).
    std::uint8_t gen = 0;
};

/// JUSTIFYTEXT: every selected text takes `justify` and stays where it is (its
/// insertion point moves to the new justification's place on the text). An MTEXT keeps
/// its box, the lines justified inside it.
struct JustifyTextCommand {
    std::uint8_t justify = 0;
    std::uint64_t group = 0;
};
/// SCALETEXT: every selected text is scaled about a point of its own -- `base` 0 its
/// insertion point as it stands, else a justification + 1 (the point that justification
/// names on the text). `mode` 0 sets the height to `value`, 1 multiplies it by `value`,
/// 2 takes the height of the text under `match_pick`.
struct ScaleTextCommand {
    std::uint8_t base = 0;
    std::uint8_t mode = 0;
    double value = 1.0;
    Vec2 match_pick{};
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};
/// TXT2MTXT: the selected single-line texts become one multiline text, top line first.
struct TextToMTextCommand {
    std::uint64_t group = 0;
};

/// A dimension defined by `a`/`b` (def points) placed through `line_pt`, drawn
/// with style `style`. `type` matches core::DimType.
struct AddDimensionCommand {
    std::uint8_t type = 0;
    Vec2 a;
    Vec2 b;
    Vec2 line_pt;
    std::uint16_t style = 0;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    DimOverrides overrides = {}; ///< per-dimension style overrides (authoritative)
    DimStyle dim_style = {};      ///< resolved style snapshot for PR display only;
                                  ///< filled by capture_entity, ignored on recreate
    /// Authorable text decoration around the MEASURED value (never replacing it):
    /// raw prefix/suffix (control codes unexpanded) and the tolerance mode + deviations.
    /// Carried here so undo, move, copy, grip-edit and the clipboard preserve it -- they
    /// all round-trip through capture_entity / add_command_to_store.
    std::string prefix = {};
    std::string suffix = {};
    DimTolerance tol = {};
    /// The AutoCAD-style text override (issue #20; raw, `<>` = the measurement) and the
    /// author's displacement of the label from its derived position (issue #21). Both
    /// travel the same capture/recreate path as the decoration above.
    std::string text_override = {};
    Vec2 text_offset = {};
    /// The extra datum of the newer types (see DimData::aux). Zero otherwise.
    double aux = 0.0;
    /// The label's angle and an arc-length dimension's leader (DimData::text_angle,
    /// DimData::arc_leader).
    double text_angle = 0.0;
    bool arc_leader = false;
    double oblique = 0.0; ///< DimData::oblique
    double jog = -1.0;    ///< DimData::jog
    std::uint8_t inspect = 0;     ///< DimData::inspect
    std::string inspect_label{};  ///< DIMINSPECT's label (raw)
    std::string inspect_rate{};   ///< and its inspection rate
    std::vector<Vec2> breaks{};   ///< DIMBREAK's breaks (pairs; DimTextParts::breaks)
    bool unassoc = false;         ///< DimData::unassoc
    std::uint8_t flip = 0;        ///< DimData::flip
    Vec2 origin{};                ///< DimData::origin (an ordinate dimension's)
};

/// Object-aware dimensioning: the geometry thread resolves the entity under
/// `pick1` (and `pick2` for angular) via the spatial index + selectable() gate,
/// reads its intrinsic geometry, and creates the matching dimension -- so the user
/// dimensions by SELECTING the object, not by picking raw construction points.
/// `pick2` is the dimension-line placement for Radius/Diameter/Linear/Aligned, or
/// the second-line pick for Angular. The resulting dimension captures DEF POINTS
/// only (no entity reference), so deleting the source entity never dangles it.
/// `type` matches core::DimType.
struct AddObjectDimensionCommand {
    std::uint8_t type = 0;
    Vec2 pick1;
    Vec2 pick2;
    double pick_radius = 0.0;
    std::uint16_t style = 0;
    std::uint64_t group = 0;
    /// DIMJOGGED only: the centre location override and the jog location.
    Vec2 pick3{};
    Vec2 pick4{};
    /// DIMLINEAR: the dimension line's angle when the author fixed it (Horizontal,
    /// Vertical, Rotated); unset, it follows from where `pick2` is (orient_linear_dim).
    /// (Not `rotation`: the Properties visitors read any member of that name as an
    /// entity's rotation.)
    std::optional<double> line_angle{};
    double axis = 0.0; ///< what counts as horizontal when `line_angle` is unset (the UCS)
    /// The text typed at the Text / Mtext option (raw; `<>` = the measurement).
    std::string text_override{};
    /// DIMANGULAR: where the dimension arc goes, and the Quadrant point when one was given
    /// (place_angular_dim). Unset: a dimension from before, the smaller angle.
    std::optional<Vec2> arc_at{};
    std::optional<Vec2> quadrant{};
    /// The Angle option: the label's angle (radians; 0 = as laid out).
    double text_angle = 0.0;
    /// DIMARC: Leader, and Partial's two points on the arc (the part to dimension).
    bool arc_leader = false;
    std::optional<Vec2> partial_from{};
    std::optional<Vec2> partial_to{};
};

/// Non-mutating query: resolve the def points of an object-based dimension under
/// the pick(s) and publish them in the snapshot (`pending_dim_*`) so the UI can
/// rubber-band the full dimension during placement -- WITHOUT creating anything or
/// touching the op-log. Shares the exact resolution path with
/// AddObjectDimensionCommand (no duplicate logic). Issued once when the object is
/// selected; the per-cursor preview is then computed UI-side.
struct ResolveDimObjectCommand {
    std::uint8_t type = 0;
    Vec2 pick1;
    Vec2 pick2;
    double pick_radius = 0.0;
};

/// Direct-manipulation grip editing. One command drives the whole lifecycle:
/// `Begin` arms a drag on grip `grip` of entity `handle`; `Move` updates the live
/// (snapped/ortho-resolved) target `pos`, recomputing a transient preview on a
/// temporary store -- NO store mutation, NO op-log entry; `Commit` applies the edit
/// as exactly one undo `group`; `Cancel` (Esc) drops the drag, entity unchanged.
struct GripDragCommand {
    enum class Phase : std::uint8_t { Begin, Move, Commit, Cancel };
    Phase phase = Phase::Begin;
    EntityHandle handle;     ///< Begin: the entity being edited
    std::uint32_t grip = 0;  ///< Begin: which grip index
    Vec2 pos;                ///< Move/Commit: resolved drag target
    std::uint64_t group = 0; ///< Commit: undo group id
    bool copy = false;       ///< Commit: STRETCH's Copy -- the original stays, the stretched one is new
    /// Begin: a dimension's text grip dragged as the grip menu's Move with Dim Line (0),
    /// Move Text Only (2) or Move with Leader (1); -1, as the dimension moves its text.
    std::int8_t text_move = -1;
    /// Begin: the grip menus' Lengthen (1) or Radius (2) instead of Stretch (0); see
    /// edit_for_grip_drag.
    std::uint8_t variant = 0;
    /// Begin: the other grips made hot with Shift, moved by the same delta.
    std::vector<std::pair<EntityHandle, std::uint32_t>> also{};
};

/// The dimension grip menu's one-step choices on dimension `dim`, its grip at `at`: Flip
/// Arrow (the arrowhead nearer `at`), Above Dim Line, Center Vertically, Reset Text Position.
struct DimGripMenuCommand {
    enum class Op : std::uint8_t { FlipArrow, AboveLine, CenterVertically, ResetText };
    Op op = Op::FlipArrow;
    EntityHandle dim{};
    Vec2 at{};
    std::uint64_t group = 0;
};

/// View scale (world units per pixel) for zoom-adaptive curve tessellation. Sent
/// only when the camera scale actually changes (zoom/resize, never pan). The
/// geometry thread buckets it and re-tessellates curves on a bucket change so
/// arcs/circles stay smooth at any zoom; panning never re-tessellates.
struct SetViewScaleCommand {
    double world_per_px = 1.0;
};

/// Changes nothing: once a snapshot carries `id` (RenderSnapshot::sync_id), everything
/// submitted before it has been done. A script waits for it between commands.
struct SyncCommand {
    std::uint64_t id = 0;
};

/// Builds a FINE-tolerance snapshot into a dedicated plot buffer (smooth arcs at any
/// paper scale), independent of the live view's tessellation. Read-only -- it never
/// mutates the store. The UI reads it via plot_snapshot() once plot_snapshot_version()
/// bumps. Used by PLOT/print so the output geometry is crisp regardless of zoom.
struct BuildPlotSnapshotCommand {
    double tolerance = 0.01;
    /// PUBLISH and SMARTPLOT: a copy of the drawing instead (GeometryEngine::plot_copy()), to
    /// plot any of its sheets from.
    bool copy = false;
    /// With `copy`: also note which objects are selected (GeometryEngine::take_plot_selection()).
    bool selection = false;
};

/// Saves a named PLOT page setup into the document (replacing one of the same name).
/// Marks the document dirty and republishes so the PLOT dialog sees it.
struct AddPageSetupCommand {
    PageSetup setup;
    std::uint64_t group = 0; ///< zero creates a separate undo step
};
/// DIMEX: the dimension styles matching `names` (* and ? wild cards; empty: all) written
/// to the file at `path`, in Musa CAD's text format.
struct ExportDimStylesCommand {
    std::string path;
    std::string names;
};
/// DIMIM: the dimension styles in the file at `path` added to the drawing; one whose name
/// the drawing has already is kept, or replaced with `overwrite`.
struct ImportDimStylesCommand {
    std::string path;
    bool overwrite = false;
};
/// NCOPY: the object inside the block reference at `pick` (one level down: a nested
/// reference comes out whole) copied out into the drawing, moved by `offset`; the
/// reference stays as it is. One undo step.
struct NestedCopyCommand {
    Vec2 pick{};
    double radius = 0.0;
    Vec2 offset{};
    std::uint64_t group = 0;
    bool list = false; ///< XLIST: the nested object's kind, block, layer, colour and linetype said, nothing copied
};
/// DATAEXTRACTION: the rows `what` asks for (extract_data) of the selected objects, or every
/// one with `all`, written as CSV to `path` (when set) and placed as a table at `table_at`
/// (when set). One undo step for the table. With a `preview` id the rows are only published,
/// as RenderSnapshot::extract_rows with that id.
struct DataExtractCommand {
    bool all = true;
    std::string path{};
    std::optional<Vec2> table_at{};
    std::uint64_t group = 0;
    ExtractOptions what{};
    std::uint64_t preview = 0;
};
/// RENAME: the named object `from` of `kind` called `to` (a block, a dimension style, a
/// layer -- not 0 --, a text style or table style -- not Standard --, or a named view).
struct RenameObjectCommand {
    enum class Kind : std::uint8_t { Block, DimStyle, Layer, TextStyle, TableStyle, View };
    Kind kind = Kind::Layer;
    std::string from;
    std::string to;
    std::uint64_t group = 0; ///< the undo step (0: none)
};
struct PurgedTables; // geometry_store.hpp
/// The undo step of a change to the tables, as the engine finds them: the layers (and the
/// current one), a RENAME, a PURGE, or the groups. Never submitted.
struct TableChangeCommand {
    enum class Kind : std::uint8_t { Layers, Rename, Purge, Groups };
    Kind kind = Kind::Layers;
    std::vector<Layer> layers_before;
    std::vector<Layer> layers_after;
    std::uint16_t current_before = 0;
    std::uint16_t current_after = 0;
    RenameObjectCommand rename{};
    std::shared_ptr<const PurgedTables> purged;
    std::shared_ptr<const std::vector<EntityGroup>> groups_before;
    std::shared_ptr<const std::vector<EntityGroup>> groups_after;
};
/// UPDATEFIELD: the fields in the selected texts, multiline texts, attributes and table
/// cells counted and worked out again (each is, every time the drawing is drawn).
struct UpdateFieldsCommand {};
/// TFRAMES: the frames of wipeouts and images turned off together, or on together when
/// the wipeout frames are off.
struct ToggleFramesCommand {};
/// The Page Setup Manager's Delete: the named page setup goes.
struct RemovePageSetupCommand {
    std::string name;
    std::uint64_t group = 0;
};

/// A quick leader: arrowhead at `tip`, line to `knee`, text label at `knee`.
struct AddLeaderCommand {
    Vec2 tip;
    Vec2 knee;
    double text_height = 2.5;
    std::uint16_t style = 0;
    std::string content;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::string font{};          ///< font name ("" = stroke "Standard")
    DimOverrides overrides = {};  ///< per-leader arrow override (ByStyle unless set)
    DimStyle dim_style = {};      ///< resolved style snapshot for PR display only
};

/// Multi-line paragraph text (MTEXT). `block.str_offset/str_len` are ignored;
/// `content` is the raw paragraph string. Layout is computed at render time. `font`
/// is the font name (resolved to block.font, the store's font-table index, on apply).
struct AddMTextCommand {
    MTextBlock block;
    std::string content;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::string font{}; ///< font name ("" = stroke "Standard")
};

/// Editable leader (QLEADER): leader `vertices` (vertex 0 = arrow tip), a dimstyle
/// arrow `style`, and an owned paragraph label (`block` + `content`).
struct AddMLeaderCommand {
    std::vector<Vec2> vertices;
    std::uint16_t style = 0;
    MTextBlock block;
    std::string content;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::string font{}; ///< label font NAME ("" = stroke "Standard"); resolved to block.font
    DimOverrides overrides = {}; ///< per-leader arrow override (ByStyle unless set)
    DimStyle dim_style = {};      ///< resolved style snapshot for PR display only
    std::uint8_t leader_flags = 0; ///< MLeaderData::leader_flags
    std::vector<Vec2> extra_tips = {}; ///< MLEADEREDIT's added leaders, by their arrowheads
    std::uint16_t mlstyle = 0;         ///< MLeaderData::mlstyle
    std::uint8_t content_type = 0;     ///< MLeaderData::content: 1, block `block_index` (content: its values)
    std::uint16_t block_index = 0;
    std::uint8_t collect = 0;          ///< MLeaderData::collect
};
/// MLEADER with block content (#61): a multileader along `vertices` (the landing last)
/// showing `block` -- by name; one of AutoCAD's standard tag blocks is added to the drawing
/// when it has none of that name -- with its attribute `values`, `scale` its size (the text
/// height), placed against the end of the landing as AutoCAD attaches it (the block's extents
/// touch it).
struct AddBlockMLeaderCommand {
    std::vector<Vec2> vertices;
    std::string block;
    std::vector<std::string> values;
    double scale = 2.5;
    std::uint16_t style = 0;
    std::uint8_t leader_flags = 0;
    DimOverrides overrides = {};
    std::uint16_t mlstyle = 0;
    std::uint64_t group = 0;
};
/// MLEADERCOLLECT (#61): the selected multileaders with block content made one, the first's
/// leader to all their blocks, laid out from `at` by `collect` (MLeaderData::collect). One undo
/// step.
struct CollectMLeadersCommand {
    Vec2 at{};
    std::uint8_t collect = 0;
    std::uint64_t group = 0;
};

/// Place a block reference (INSERT) in model space. `block` indexes the block-
/// definition table; the transform is insertion point + X/Y scale + rotation. The
/// referenced geometry is resolved (definition x transform) at snapshot, not copied.
struct AddInsertCommand {
    std::uint16_t block = 0;
    Vec2 pos;
    double scale_x = 1.0;
    double scale_y = 1.0;
    double rotation = 0.0; ///< radians, CCW
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::vector<std::string> attribs; ///< attribute values in the block's attdef order
    std::shared_ptr<const InsertClip> clip = {}; ///< XCLIP: the part that shows; null = all
};

/// XCLIP (#174) on the selected block references: a new boundary (`boundary`, or the vertices
/// of the polyline at `pick`), clipping on or off, the boundary deleted, or drawn as a polyline.
struct XclipCommand {
    enum class Op : std::uint8_t { New, FromPolyline, On, Off, Delete, Polyline };
    Op op = Op::New;
    std::vector<Vec2> boundary; ///< where it is in the drawing
    Vec2 pick{};
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};

/// Create a HATCH from closed boundary loops (loop 0 = outer, the rest islands), a
/// pattern name ("SOLID" = filled), and pattern scale / angle(radians) / origin. The
/// fill or pattern geometry is computed at snapshot time (derived-not-baked).
struct AddHatchCommand {
    std::vector<std::vector<Vec2>> loops;
    std::string pattern_name = "SOLID";
    double pattern_scale = 1.0;
    double pattern_angle = 0.0; ///< radians, CCW
    Vec2 pattern_origin{};
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    Rgb color2{}; ///< GRADIENT: the second colour
    bool unassoc = false; ///< HatchData::unassoc
    bool iso = false;     ///< HatchData::iso: a standard pattern at acadiso.pat's size
};

/// ATTDEF: an attribute definition. `text` gives the placement, props, font and style
/// with the TAG as its content (what model space shows); `prompt` and `def` are what
/// INSERT asks and offers once the definition is inside a block.
struct AddAttDefCommand {
    AddTextCommand text;
    std::string prompt;
    std::string def;
    std::uint8_t flags = 0; ///< kAttInvisible | kAttConstant | kAttVerify | kAttPreset
    std::uint64_t group = 0;
};
/// REFEDIT: open the block reference under `pick` for in-place editing. Its members
/// become ordinary model-space objects (the working set) at the reference's place;
/// REFCLOSE saves them back into the definition or discards the changes.
struct RefEditCommand {
    Vec2 pick{};
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};
/// REFSET: add the selection to the working set (they join the block on save) or take
/// it out (they stay ordinary objects).
struct RefSetCommand {
    bool add = true;
    std::uint64_t group = 0;
};
/// REFCLOSE: end the in-place edit. `save` rewrites the block definition from the
/// working set (in the reference's own frame); otherwise the working set is dropped
/// and the reference comes back untouched.
struct RefCloseCommand {
    bool save = true;
    std::uint64_t group = 0;
};
/// BEDIT / BCLOSE / BSAVE: the Block Editor. Open: the block `name`'s objects laid out at
/// its own coordinates for editing, everything else hidden. Close: `save` makes what is
/// shown the block's content (else it is dropped), and the drawing comes back. Save: the
/// same, and the Block Editor stays open.
struct BlockEditCommand {
    enum class Op : std::uint8_t { Open, Close, Save, Test, CloseTest };
    Op op = Op::Open;
    std::string name;
    bool save = true;
    std::uint64_t group = 0;
};
/// The Block Editor's parameters, actions and visibility states (BPARAMETER, BACTION, BVSTATE,
/// BVHIDE, BVSHOW). Actions, Hide and Show take the selected objects.
struct BlockParameterCommand {
    enum class Op : std::uint8_t {
        AddParameter,
        DeleteParameter, ///< `name`, and its actions
        AddAction,       ///< `action`, for the parameter `name`
        DeleteActions,   ///< those of the parameter `name`
        NewState,        ///< `name`, starting as `start` says; it becomes the current one
        SetState,
        RenameState, ///< to `new_name`
        DeleteState,
        MoveState, ///< one place up or down the list
        Hide,      ///< in the current state, or in every one
        Show,
        ShowHidden, ///< everything shown until the next change of state
    };
    enum class Start : std::uint8_t { AsCurrent, HideAll, ShowAll };
    Op op = Op::AddParameter;
    BlockParameter parameter{};
    BlockAction action{};
    std::string name{};
    std::string new_name{};
    Start start = Start::AsCurrent;
    bool all_states = false;
    bool up = false;
};
/// A dynamic block reference's parameter set to `value` (or, `toggle`, a flip turned over); of
/// `handle`, or of the selected ones. `reset` (RESETBLOCK): every parameter to the block's own.
struct DynamicValueCommand {
    EntityHandle handle{};
    std::uint32_t parameter = 0;
    Vec2 value{};
    bool toggle = false;
    bool reset = false;
    std::uint64_t group = 0;
};
/// A polyline grip's menu (AutoCAD's multi-functional grips): at grip `index` of the
/// polyline `handle`, add a vertex, remove the vertex, or turn the segment into an arc
/// or a line. `pos` is where the new vertex goes for AddVertex (the grip when unset).
struct PolylineVertexCommand {
    enum class Op : std::uint8_t { AddVertex, RemoveVertex, ToArc, ToLine };
    EntityHandle handle;
    std::uint32_t index = 0; ///< a vertex index, or kSegmentGripBase + segment
    Op op = Op::AddVertex;
    std::uint64_t group = 0;
};
/// IMAGEATTACH: place the raster file at `path`. `embed` keeps the encoded bytes in the
/// drawing (up to kMaxEmbeddedImageBytes); otherwise the path is stored relative to the
/// drawing's folder (an image outside it, or an unsaved drawing, is embedded instead).
/// At `scale` 1 one pixel is one drawing unit, as AutoCAD does without resolution data.
struct AttachImageCommand {
    std::string path;
    bool embed = false;
    Vec2 pos{};
    double scale = 1.0;
    double rotation = 0.0; ///< radians, CCW
    std::uint64_t group = 0;
};
/// IMAGECLIP on the image under `pick`: a new rectangular boundary from `a` to `b`
/// (world corners), or Delete (unclipped), ON / OFF (keep the boundary, apply it or not).
struct SetImageClipCommand {
    enum class Mode : std::uint8_t { NewRect, Delete, On, Off };
    Vec2 pick{};
    double pick_radius = 0.0;
    Mode mode = Mode::NewRect;
    Vec2 a{};
    Vec2 b{};
    std::uint64_t group = 0;
};
/// IMAGEFRAME: 0 frames hidden, 1 shown and plotted, 2 shown on screen only.
struct SetImageFrameCommand {
    std::uint8_t mode = 1;
};
/// MODEL / LAYOUT Set / the layout tabs: make model space (0) or a layout (its id) the
/// space that is drawn, picked and edited.
struct SetActiveSpaceCommand {
    std::uint8_t space = 0;  ///< 0 model, a layout id, or 0xFF for "the first layout"
    std::string name;        ///< when set, the layout is found by this name instead
};
/// LAYOUT: New (a fresh sheet named `name`), Copy (a copy of the layout `name` as
/// `new_name`, objects included), Delete (an empty layout), Rename (`name` -> `new_name`).
/// Merge (LAYOUTMERGE, #77): layout `name`'s objects go to layout `new_name` (empty: the
/// layout shown), where they were on the sheet, and the layout is deleted.
struct LayoutCommand {
    enum class Op : std::uint8_t { New, Copy, Delete, Rename, Merge };
    Op op = Op::New;
    std::string name;
    std::string new_name;
    std::uint64_t group = 0;
};
/// A paper-space viewport (the record form; see ViewportData).
struct AddViewportCommand {
    Vec2 center;
    double width = 100.0;
    double height = 60.0;
    Vec2 view_center;
    double scale = 1.0; ///< paper millimetres per model unit
    bool on = true;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::vector<std::uint16_t> frozen_layers{}; ///< VPLAYER: layers frozen in this viewport only
    bool locked = false;
    ViewportShape shape{}; ///< its boundary; empty: the rectangle
};
/// MVIEW Polygonal and Object, and VPCLIP (#175): a boundary for a new viewport, or for the
/// one at `viewport` -- a closed polyline, or the closed object at `object`, which it takes
/// the place of. `remove` puts the rectangle back.
struct ViewportBoundaryCommand {
    std::optional<Vec2> viewport;
    std::vector<Vec2> points;
    std::vector<double> bulges;
    std::optional<Vec2> object;
    bool remove = false;
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};
/// MVIEW: a viewport from two sheet corners (or, with `fit_sheet`, filling the sheet
/// inside a 10 mm margin) that shows the whole model, fitted.
struct CreateViewportCommand {
    Vec2 a{};
    Vec2 b{};
    bool fit_sheet = false;
    std::uint64_t group = 0;
};
/// MVIEW ON / OFF / Scale / Center on the viewport under `pick`: fields left at their
/// "keep" values (on = -1, scale = 0, no centre) are unchanged.
/// VPSYNC (Express Tools): the selected layout viewports take the scale of the one at
/// `master` and are panned so the model lines up across them. One undo step.
/// ALIGNSPACE (#77): the viewport holding `model1` (a point picked on the drawing seen
/// through it, in paper space) panned so that point of the model falls on `paper1`, and
/// scaled -- with the second points -- so the distance from `model1` to `model2` is the one
/// from `paper1` to `paper2` on the sheet. One undo step.
struct AlignSpaceCommand {
    Vec2 model1{};
    std::optional<Vec2> model2;
    Vec2 paper1{};
    std::optional<Vec2> paper2;
    std::uint64_t group = 0;
};
/// ARCTEXT (Express Tools, #77): `content` along the arc under `pick` -- each character a
/// text of its own, turned to the arc, `height` high and `offset` off it: outside the arc
/// reading clockwise, or `inward` inside it reading the other way; spread over the arc (`align`
/// 0, Fit) or set from its start (1), its end (2) or its middle (3). The characters are made a
/// group. One undo step.
struct ArcTextCommand {
    Vec2 pick{};
    double pick_radius = 0.0;
    std::string content;
    double height = 2.5;
    double offset = 0.0;
    bool inward = false;
    std::uint8_t align = 0;
    std::uint64_t group = 0;
};
/// SUPERHATCH (Express Tools, #77): the area round `at` (as HATCH's pick finds it) filled with
/// copies of a block -- `block` at `scale`, turned by `rotation` -- side by side, each whole
/// copy a block reference and each copy the boundary cuts its lines cut there; or with copies of
/// the image or the block reference under `tile_pick` (an image's copies the boundary cuts
/// clipped to it); or, `wipeout`, a wipeout of the area. One group; one undo step.
struct SuperHatchCommand {
    Vec2 at{};
    std::string block;
    double scale = 1.0;
    double rotation = 0.0;
    std::optional<Vec2> tile_pick;
    double pick_radius = 0.0;
    bool wipeout = false;
    std::uint64_t group = 0;
};
struct VpSyncCommand {
    Vec2 master{};
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};
struct SetViewportViewCommand {
    Vec2 pick{};
    double pick_radius = 0.0;
    int on = -1;
    double scale = 0.0;
    std::optional<Vec2> view_center;
    std::uint64_t group = 0;
    int lock = -1; ///< MVIEW Lock: 1 on, 0 off
};
/// VPLAYER: layer visibility per viewport. Freeze / Thaw the named layers (or the layers
/// of the current selection) in the current viewport (MSPACE), in every viewport, or in
/// the one under `pick`; Reset puts a viewport back to the layers' defaults; Newfrz makes
/// a new layer frozen in every viewport; VisDefault sets a layer's default for viewports
/// created later; List reports what each viewport freezes. Like the layer table's own
/// flags, this edits in place (not an undo step).
struct SetViewportLayerFreezeCommand {
    enum class Op : std::uint8_t { Freeze, Thaw, Reset, Newfrz, VisDefault, List };
    enum class Target : std::uint8_t { Current, All, Pick };
    Op op = Op::Freeze;
    Target target = Target::Current;
    Vec2 pick{};
    double pick_radius = 0.0;
    std::vector<std::string> layer_names; ///< by name (case-insensitive); Newfrz: the new names
    bool from_selection = false;          ///< also the layers of the current selection
    bool value = true;                    ///< VisDefault: frozen (true) or thawed in new viewports
};
/// MSPACE: edit model space through the viewport under `pick` (a point inside it, or on
/// its frame). `paper_px_per_mm` is the sheet's on-screen scale at that moment, kept so
/// the model view left on PSPACE maps back into the viewport's scale.
struct EnterMspaceCommand {
    Vec2 pick{};
    double pick_radius = 0.0;
    double paper_px_per_mm = 1.0;
};
/// PSPACE from MSPACE: the model view being left (its centre and screen pixels per model
/// unit) becomes the viewport's view, and the sheet comes back.
struct LeaveMspaceCommand {
    Vec2 view_center{};
    double px_per_unit = 0.0;
};
/// COMPARE: a new drawing that shows this one and `other` (an open drawing's name, or a file)
/// together: what only this one has, what only the other has and what both have in three
/// colors, with a cloud around each change and a view of it.
struct CompareCommand {
    std::string other;
    CompareOptions options{};
};
/// XREF Attach: the drawing at `path` becomes a block named after the file (its own
/// blocks come along as "name|block") and one reference is placed.
struct XrefAttachCommand {
    std::string path;
    Vec2 pos{};
    double scale = 1.0;
    double rotation = 0.0;
    std::uint64_t group = 0;
    bool overlay = false; ///< XREF Overlay; a drawing attached before keeps the type it has
};
/// XREF Reload: re-read `name` from its file, also when it is unloaded; "" = every xref that
/// is not unloaded.
struct XrefReloadCommand {
    std::string name;
    std::uint64_t group = 0;
};
/// XREF Unload, Type and pAthtype: `name` ("*" = every xref) stops being read; becomes an
/// attachment or an overlay; or has its path written in full, from the drawing's folder, or
/// left out so that only the file name stays.
struct XrefModeCommand {
    enum class Mode : std::uint8_t { Unload, Attachment, Overlay, FullPath, RelativePath, NoPath };
    std::string name;
    Mode mode = Mode::Unload;
    std::uint64_t group = 0;
};
/// XREF Detach: erase every reference to `name` and drop its definition (and the
/// nested "name|..." definitions nothing else uses).
struct XrefDetachCommand {
    std::string name;
    std::uint64_t group = 0;
};
/// XREF Bind: `name` ("*" = every xref) becomes an ordinary block of the drawing. Its own
/// blocks, "name|block", are renamed "name$0$block"; or "block" with `insert`, when the
/// drawing has none of that name.
struct XrefBindCommand {
    std::string name;
    bool insert = false;
    std::uint64_t group = 0;
};
/// XREF Path: `name` is read from another file from now on.
struct XrefPathCommand {
    std::string name;
    std::string path;
    std::uint64_t group = 0;
};
/// What Bind, Path, Unload and the types changed, for undo and redo: names, source files and
/// BlockDef::xref_flags of blocks.
struct XrefChangeCommand {
    struct Change {
        std::string from;
        std::string to;
        std::string from_path{};
        std::string to_path{};
        std::uint8_t from_flags = 0;
        std::uint8_t to_flags = 0;
    };
    std::vector<Change> changes;
};
/// XREF ?: report the attached drawings and where they come from.
struct XrefListCommand {};
/// ATTDISP: 0 Normal (each attribute's own Invisible mode), 1 all ON, 2 all OFF.
struct SetAttDispCommand {
    std::uint8_t mode = 0;
};
/// -ATTEDIT: give the attribute `tag` ("" = every attribute) of the block reference
/// under `pick` a new value.
struct SetInsertAttribCommand {
    Vec2 pick{};
    double pick_radius = 0.0;
    std::string tag;
    std::string value;
    std::uint64_t group = 0;
};

/// EATTEDIT: every attribute value of the block reference `handle`, in attdef order
/// (shorter lists keep the remaining defaults). An edit is an erase + create of the
/// reference, so it undoes as one step.
struct SetInsertAttribsCommand {
    EntityHandle handle;
    std::vector<std::string> values;
    std::uint64_t group = 0;
};
/// BATTMAN: replace the attribute definitions of block `name` -- tag, prompt, default,
/// modes and text height, in this order. An entry whose tag matches an existing
/// definition keeps that definition's position and styling; a new tag is placed below
/// the last one. With `sync`, every reference's values are carried over by tag (a new
/// attribute takes its default, a removed one drops); without it the references keep
/// their values positionally, as AutoCAD does until ATTSYNC.
struct SetBlockAttDefsCommand {
    std::string name;
    std::vector<BlockAttDefInfo> attdefs;
    bool sync = true;
    std::uint64_t group = 0;
};
/// Create a GD&T feature control frame. `cells` are the ordered cell strings (cell 0 is
/// the characteristic symbol); they are RAW, so `\U+2316` and `%%c` expand at layout
/// time like any other text. `overrides`/`dim_style` mirror AddDimensionCommand exactly:
/// the overrides are authoritative and the style snapshot is for PR display only.
struct AddFcfCommand {
    std::vector<std::string> cells;
    Vec2 pos;
    double rotation = 0.0;
    std::uint16_t style = 0;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    DimOverrides overrides = {};
    DimStyle dim_style = {};
};

/// Create a GD&T datum feature symbol: the boxed `letter`, a leader from `pos` to
/// `tip`, and the filled triangle at the tip.
struct AddDatumCommand {
    std::string letter = "A";
    Vec2 tip;
    Vec2 pos;
    double rotation = 0.0;
    std::uint16_t style = 0;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    DimOverrides overrides = {};
    DimStyle dim_style = {};
};

/// Place a raster image. `def` indexes the image-definition table, which the engine
/// gets-or-adds from `def_source`/`def_bytes` so the UI never has to know the index.
struct AddImageCommand {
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
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::vector<Vec2> clip_polygon; ///< a polygonal clip (image fractions), or empty
};
/// IMAGECLIP New boundary > Polygonal: the boundary as world points on the image.
struct SetImagePolyClipCommand {
    Vec2 pick{};
    double pick_radius = 0.0;
    std::vector<Vec2> points;
    std::uint64_t group = 0;
};

/// Create a TABLE. `cells` are the raw cell strings in ROW-MAJOR order (rows*cols of
/// them) with their spans/alignment; `col_widths` and `row_heights` size the grid.
struct AddTableCommand {
    std::uint16_t rows = 0;
    std::uint16_t cols = 0;
    std::vector<TableCell> cells;    ///< str_offset/len are ignored; `texts` carries content
    std::vector<std::string> texts;  ///< parallel to `cells`
    std::vector<double> col_widths;
    std::vector<double> row_heights;
    Vec2 pos;
    double rotation = 0.0;
    std::uint16_t style = 0;
    bool has_title = false;
    bool has_header = false;
    std::uint64_t group = 0;
    std::optional<ObjectProps> props = {};
    std::uint16_t link = 0xFFFF; ///< its data link (DATALINK), 0xFFFF: none
};

/// DATALINK: a data link `name` to the CSV file `path` made or changed; `remove` takes
/// it away (the tables linked to it keep their contents, unlinked).
struct SetDataLinkCommand {
    std::string name;
    std::string path;
    bool remove = false;
    std::string sheet = {}; ///< DataLink::sheet
    std::string range = {}; ///< DataLink::range
};
/// A table from the data link `link`: the file's rows and columns, its top-left corner at
/// `pos`, in the current table style; linked, so DATALINKUPDATE can read it again.
struct InsertLinkedTableCommand {
    std::string link;
    Vec2 pos{};
    std::uint64_t group = 0;
    std::uint16_t style = 0xFFFF; ///< the table style; 0xFFFF: the current one
};
/// DATALINKUPDATE: the linked tables read again from their files (`write`: the tables
/// written back to them). Which tables: the selection (`selection`), those linked to
/// `link`, or every linked table (neither).
/// -LINETYPE Load / Create, the Linetype Manager's Load: the linetypes loaded into the
/// drawing (one already loaded by a name is replaced -- reloaded).
struct LoadLinetypesCommand {
    std::vector<LinetypeDef> defs;
};
/// MLEADEREDIT: Begin takes the multileader under `pick`; Add gives it a leader with its
/// arrowhead at `pick`; Remove takes away its leader under `pick`; End lets it go.
struct MLeaderEditCommand {
    enum class Op : std::uint8_t { Begin, Add, Remove, End };
    Op op = Op::Begin;
    Vec2 pick{};
    double radius = 0.0;
    std::uint64_t group = 0;
};
/// TABLEEXPORT: the cells of the table under `pick`, written to `path` as CSV.
struct TableExportCommand {
    Vec2 pick;
    double radius = 0.0;
    std::string path;
};
struct DataLinkUpdateCommand {
    bool write = false;
    bool selection = false;
    std::string link;
    std::uint64_t group = 0;
};

/// HATCH "Select objects" mode: the engine reads the current selection, extracts the
/// closed boundary of each selected closed polyline (UI never touches the store), and
/// creates one hatch with the given pattern. Resolved geometry-side, like JOIN.
/// -HATCH's Origin, LAyer and hatch COlor for the hatches made: the pattern origin (a point,
/// or a corner of the boundary's extents: 1 bottom-left, 2 bottom-right, 3 top-left, 4
/// top-right, 5 centre), the layer by name (empty: the current one) and a colour.
struct HatchExtras {
    std::optional<Vec2> origin{};
    std::uint8_t origin_corner = 0;
    std::string layer{};
    std::optional<Rgb> color{};
    /// Advanced: the island style of a picked area -- 0 Normal (islands in islands alternate),
    /// 1 Outer (only the outermost islands are left out), 2 Ignore (no islands) -- and whether
    /// the boundary is kept as a polyline (Retain boundary).
    std::uint8_t island_style = 0;
    bool retain = false;
    /// Gap tolerance (HPGAPTOL): ends of the boundary objects this far apart or closer are
    /// taken as meeting.
    double gap_tolerance = 0.0;
    /// Boundary set: 0 every object, 1 the set taken before, 2 the objects selected now
    /// (taken as the set for this pick and the ones after it).
    std::uint8_t boundary_set = 0;
    /// Not separate hatches (HPSEPARATE 0): this pick's area joins the hatch the pick
    /// before it made, as one hatch.
    bool merge = false;
    /// Separate hatches (HPSEPARATE 1): the areas of objects selected each make a hatch of
    /// their own (an outer boundary with the islands in it).
    bool separate = false;
};
struct HatchFromSelectionCommand {
    std::string pattern_name = "SOLID";
    double pattern_scale = 1.0;
    double pattern_angle = 0.0; ///< radians, CCW
    std::uint64_t group = 0;
    Rgb color2{}; ///< GRADIENT: the second colour
    HatchExtras extras{};
};

/// HATCH "Pick internal point" mode: the engine traces the closed boundary enclosing
/// `point` from the surrounding geometry (+ islands), then creates the hatch.
/// -HATCH remove Boundaries: the island the object under `pick` makes taken out of the
/// hatch the last picked area made.
struct HatchRemoveBoundaryCommand {
    Vec2 pick{};
    double radius = 0.0;
    std::uint64_t group = 0;
};
/// -HATCH draW boundary: a hatch inside boundaries drawn point by point (the first the
/// outer one, any inside it an island), the boundaries kept as polylines with `retain`.
struct HatchDrawnCommand {
    std::vector<std::vector<Vec2>> loops;
    std::string pattern_name = "SOLID";
    double pattern_scale = 1.0;
    double pattern_angle = 0.0; ///< radians, CCW
    std::uint64_t group = 0;
    Rgb color2{};
    HatchExtras extras{};
    bool retain = false;
};
struct HatchPickPointCommand {
    Vec2 point;
    std::string pattern_name = "SOLID";
    double pattern_scale = 1.0;
    double pattern_angle = 0.0; ///< radians, CCW
    std::uint64_t group = 0;
    Rgb color2{}; ///< GRADIENT: the second colour
    HatchExtras extras{};
};

/// WIPEOUT [Frames]: show or hide wipeout boundaries (WIPEOUTFRAME); `plot` false with
/// `on`: shown but not plotted (Display but not plot, WIPEOUTFRAME 2).
struct SetWipeoutFramesCommand {
    bool on = true;
    bool plot = true;
};
/// WIPEOUT [Polyline]: a wipeout from the closed polyline under `pick` (arc segments
/// tessellated), optionally erasing the polyline.
struct WipeoutFromPolylineCommand {
    Vec2 pick{};
    double pick_radius = 0.0;
    bool erase = false;
    std::uint64_t group = 0;
};

/// Set one property (universal or type-specific) on every selected entity, as
/// one undo group. The Properties palette's single write path: the descriptor
/// registry (properties_registry.hpp) maps `id` to the field it mutates on each
/// captured Add*Command. Entities the property doesn't apply to are skipped.
struct SetPropertyCommand {
    PropertyId id{};
    PropertyValue value{};
    std::uint64_t group = 0;
};

/// Edit the content of the text-bearing entity (TEXT / MTEXT / QLEADER label)
/// nearest `at`. A content change on the existing entity -- layer/properties/
/// position are preserved -- committed as one undo group. Used by both the
/// double-click editor and the TEXTEDIT/DDEDIT command.
struct EditTextContentCommand {
    Vec2 at;
    double pick_radius = 0.0;
    std::string content;
    std::uint64_t group = 0;
    std::optional<std::uint8_t> attach = {}; ///< MTEXT: its new attachment (0..8), the box staying put
};

/// Toggle lineweight display (AutoCAD LWDISPLAY). Off => thin default everywhere.
struct SetLineweightDisplayCommand {
    bool on = true;
};

/// Set the global linetype scale (AutoCAD LTSCALE). Re-dashes all non-continuous
/// entities at the next snapshot (derived, not stored as geometry). Ignored if <= 0.
struct SetLtscaleCommand {
    double scale = 1.0;
};

/// Add a dimension style (or return the existing index for a known name).
struct AddDimStyleCommand {
    DimStyle style;
};
/// Replace the dimension style at `index` (index 0 stays "Standard").
struct SetDimStyleCommand {
    std::uint16_t index = 0;
    DimStyle style;
};
/// DIMSTYLE Set Current / -DIMSTYLE Restore: the style new dimensions are drawn in.
/// `save` (-DIMSTYLE Save) first copies the current style under `name` -- a new style,
/// or the one of that name redefined.
struct SetCurrentDimStyleCommand {
    std::string name;
    bool save = false;
};
/// The Dimension Style Manager's Rename and Delete. Standard keeps its name and stays;
/// a style in use or the current one is not deleted (said in the status line).
struct RenameDimStyleCommand {
    std::string from;
    std::string to;
};
struct DeleteDimStyleCommand {
    std::string name;
};
/// A dimension variable typed at the command line (DIMTXT 3.5, DIMDEC 1, DIMCLRD 1 ...):
/// sets that value of the current dimension style (apply_dim_var).
struct SetDimVarCommand {
    std::string dimvar;
    double setting = 0.0;
};

// --- Layers & properties (geometry-thread) ---------------------------------

/// Add a layer (or ensure one with this name exists).
struct AddLayerCommand {
    Layer layer;
};
/// Replace the properties of the layer at `index` (name/color/linetype/lineweight
/// and the on/frozen/locked flags). Layer 0 cannot be renamed.
struct SetLayerCommand {
    std::uint16_t index = 0;
    Layer layer;
};
/// Remove the layer at `index` (fails for layer 0 / current / non-empty).
struct RemoveLayerCommand {
    std::uint16_t index = 0;
};
/// Make `index` the current layer (new entities land here).
struct SetCurrentLayerCommand {
    std::uint16_t index = 0;
};
/// SPLINEDIT: Begin takes the spline at `pick` (the later steps work on it, whatever they
/// do to its curve); AddVertex puts a control point at `p1` into the nearest leg of the
/// control polygon; DeleteVertex removes the one nearest `p1` (a spline keeps degree + 1);
/// MoveVertex moves the one nearest `p1` to `p2`; Reverse turns it round; ToPolyline makes
/// it a polyline of `precision` segments a span. Each edit one undo step; End stops.
struct SplineEditCommand {
    enum class Op : std::uint8_t { Begin, AddVertex, DeleteVertex, MoveVertex, Reverse, ToPolyline, End };
    Op op = Op::Begin;
    Vec2 pick{};
    double radius = 0.0;
    Vec2 p1{};
    Vec2 p2{};
    int precision = 10;
    std::uint64_t group = 0;
};
/// DIMJOGLINE: a jog in the line of the linear or aligned dimension at `pick`, where `at`
/// falls along it (unset: a quarter of the way along); `remove` takes it away. One undo step.
struct DimJogCommand {
    Vec2 pick{};
    double radius = 0.0;
    std::optional<Vec2> at{};
    bool remove = false;
    std::uint64_t group = 0;
};
/// TEXTMASK: a wipeout behind each selected text, multiline text and attribute, `offset`
/// text heights clear of it all round. One undo step.
struct TextMaskCommand {
    double offset = 0.35;
    std::uint64_t group = 0;
};
/// DIMINSPECT on the selected dimensions: `shape` (DimData::inspect: 1 Round, 2 Angular,
/// 3 None) with `label` and `rate` (either may be empty), or `remove` the inspection.
/// One undo step.
struct DimInspectCommand {
    bool remove = false;
    std::uint8_t shape = 1;
    std::string label{};
    std::string rate{};
    std::uint64_t group = 0;
};
/// TABLESTYLE: Add `style` (a name not in use), Modify the style named `name` to `style`
/// (Standard keeps its name), make the style named `name` Current, or Delete it (not
/// Standard, the current one or one a table uses). The engine says what it did.
struct TableStyleCommand {
    enum class Op : std::uint8_t { Add, Modify, SetCurrent, Delete };
    Op op = Op::SetCurrent;
    std::string name;
    TableStyle style{};
};
/// PAGESETUP's Set Current in a layout: the named page setup becomes the layout's own --
/// its paper, orientation and plot settings, what the sheet shows and plots on.
struct SetLayoutPageCommand {
    std::string setup;
};
/// MLEADERSTYLE: Add `style` (a name not in use), Modify the style named `name` to `style`
/// (Standard keeps its name), make the style named `name` Current, or Delete it (not
/// Standard or the current one). New multileaders take the current style.
struct MLeaderStyleCommand {
    enum class Op : std::uint8_t { Add, Modify, SetCurrent, Delete };
    Op op = Op::SetCurrent;
    std::string name;
    MLeaderStyle style{};
    std::uint64_t group = 0; ///< Modify: the multileaders drawn with the style, redrawn as one undo step
};
/// TCOUNT: numbers the selected texts and multiline texts in `sort` order -- by X left to
/// right, by Y top to bottom, or as they were selected -- from `start` by `step`: the number
/// replaces the text (Overwrite), goes before or after it with a space (Prefix, Suffix), or
/// replaces each `find` in it (Replace). One undo step.
struct TextCountCommand {
    enum class Sort : std::uint8_t { X, Y, Selected };
    enum class Place : std::uint8_t { Overwrite, Prefix, Suffix, Replace };
    Sort sort = Sort::Selected;
    std::int64_t start = 1;
    std::int64_t step = 1;
    Place place = Place::Prefix;
    std::string find{};
    std::uint64_t group = 0;
};
/// TEXTFIT: the single-line text at `pick` takes the width factor that makes it end at `end`
/// (along its baseline), starting where it starts or at `start`. One undo step.
struct TextFitCommand {
    Vec2 pick{};
    double radius = 0.0;
    Vec2 end{};
    std::optional<Vec2> start{};
    std::uint64_t group = 0;
};
/// GATTE: the attribute tagged `tag` set to `value` on every reference of a block -- the
/// block of the reference at `pick`, else the one named `block` -- or, without `all`, on
/// the picked reference only. One undo step.
struct GlobalAttEditCommand {
    std::optional<Vec2> pick{};
    double radius = 0.0;
    std::string block{};
    std::string tag{};
    std::string value{};
    bool all = true;
    std::uint64_t group = 0;
};
/// VPSCALE: says the scale of the layout viewport at `pick`.
struct VpScaleQueryCommand {
    Vec2 pick{};
    double radius = 0.0;
};
/// TXTEXP: the selected texts, multiline texts and attribute definitions turned into the
/// geometry they are drawn with -- polylines along the stroke font's strokes, closed
/// polylines round an outline font's glyphs -- on their layer, with their colour. One undo
/// step.
struct TextExplodeCommand {
    std::uint64_t group = 0;
};
/// FLATTEN: the selected polylines' elevation and thickness set to 0 (a drawing from
/// elsewhere can carry them). One undo step.
struct FlattenCommand {
    std::uint64_t group = 0;
};
/// CHANGE, on the selection: `point` moves each line's nearer end to it and makes each
/// circle pass through it; the text settings go to every single-line text, the block ones
/// to every block reference (unset: unchanged). One undo step.
struct ChangeCommand {
    std::optional<Vec2> point{};
    std::optional<Vec2> text_pos{};
    std::optional<std::string> text_style{};
    std::optional<double> text_height{};
    std::optional<double> text_rotation{}; ///< radians
    std::optional<std::string> text_content{};
    std::optional<Vec2> block_pos{};
    std::optional<double> block_rotation{}; ///< radians
    std::uint64_t group = 0;
};
/// HATCHEDIT recreate Boundary: a closed polyline round each loop of the selected hatches, or
/// a region for each hatch.
struct HatchBoundaryCommand {
    std::uint64_t group = 0;
    bool region = false;
};
/// MLEADERALIGN: the selected multileaders' text (with its landing) moved onto the line
/// through the text of the multileader at `base_pick`, toward `toward`; each keeps its place
/// along the line, and the arrowheads stay where they are. One undo step.
/// The Options: Spacing puts the content `spacing` apart along the line (between the
/// extents of their text), Distribute spaces the content evenly between `from` and `to`
/// (no multileader to align to), Parallel makes each last leader segment parallel to the
/// one at `base_pick` (no direction).
struct MLeaderAlignCommand {
    enum class Mode : std::uint8_t { UseCurrent, Spacing, Distribute, Parallel };
    Vec2 base_pick{};
    double radius = 0.0;
    Vec2 toward{};
    std::uint64_t group = 0;
    Mode mode = Mode::UseCurrent;
    double spacing = 0.0;
    Vec2 from{};
    Vec2 to{};
};
/// -DWGUNITS: every model-space object (on any layer, locked or not) and the limits scaled
/// by `factor` about the origin, one undo step -- the drawing taken to another unit.
struct ScaleDrawingCommand {
    double factor = 1.0;
    std::uint64_t group = 0;
};
/// ADDSELECTED: the current layer and properties (colour, linetype, lineweight, linetype
/// scale) taken from the object at `pick` for what is drawn next; `restore` puts back
/// what they were before.
struct PropsFromPickCommand {
    Vec2 pick{};
    double radius = 0.0;
    bool restore = false;
};
/// FIND: `find` in the text of TEXT, MTEXT, leaders, multileaders, table cells, block
/// attributes and dimension text overrides -- in the selection, or everywhere -- as typed
/// or in any case, and as part of a word or only a whole one. Find selects the objects
/// found; Replace puts `replace` in place of every match, one undo step.
struct FindTextCommand {
    std::string find;
    std::string replace;
    bool do_replace = false;
    bool match_case = false;
    bool whole_word = false;
    bool selection_only = false;
    std::uint64_t group = 0;
};
/// FIELD: the object at `pick`, given a number for fields to name it by, is published with
/// its properties as RenderSnapshot::field_object.
struct FieldObjectCommand {
    Vec2 pick{};
    double radius = 0.0;
};
/// SPELL: every piece of text FIND looks in, published as RenderSnapshot::spell_texts with
/// spell_id = `id`. With `change`, first puts `replace` in place of the `nth` whole word
/// `find` of the text (`order`, `part`), one undo step.
struct SpellTextsCommand {
    std::uint64_t id = 0;
    bool selection_only = false;
    bool change = false;
    std::uint32_t order = 0; ///< SpellText's
    std::uint32_t part = 0;
    int nth = 1;
    std::string find{};
    std::string replace{};
    std::uint64_t group = 0;
};
/// TCASE: the selected text objects' text in Sentence, lower, UPPER, Title or tOGGLE case.
struct TextCaseCommand {
    enum class Mode : std::uint8_t { Sentence, Lower, Upper, Title, Toggle };
    Mode mode = Mode::Upper;
    std::uint64_t group = 0;
};
/// LAYERP: the layer settings as they were before the last change to them (on, frozen,
/// locked, colour, linetype, lineweight, plot, and the current layer). New, renamed and
/// removed layers stay as they are.
struct LayerPreviousCommand {};
/// LAYERPMODE: whether LAYERP keeps track of layer changes (unset: say which).
struct SetLayerpModeCommand {
    std::optional<bool> on{};
};
/// LAYERSTATE: the named layer states kept with the drawing -- List them, Save the layers'
/// settings as `name` (replacing one of that name), Restore them, Delete one, or Rename
/// `name` to `to`. Names are matched in any case.
struct LayerStateCommand {
    /// Export: the state `name` written to the .las file `to`; Import: the .las file `to`
    /// read in as a layer state (one of the same name is replaced).
    enum class Op : std::uint8_t { List, Save, Restore, Delete, Rename, Import, Export };
    Op op = Op::List;
    std::string name;
    std::string to;
    std::uint64_t group = 0; ///< the undo step (0: none)
};
/// The layer tools: `op` on the layer of the object at `pick` (LAYOFF, LAYFRZ, LAYLCK,
/// LAYULK, LAYMCUR), on the selection (LAYCUR moves it to the current layer, LAYISO turns
/// every other layer off), or on every layer (LAYON, LAYTHW). Unisolate turns back on what
/// the last Isolate turned off; UndoLast takes back the last Off / Freeze. The engine
/// names the layer in its report.
struct LayerToolCommand {
    enum class Op : std::uint8_t {
        Off, Freeze, Lock, Unlock, MakeCurrent, ToCurrent, Isolate, Unisolate, AllOn, AllThaw, UndoLast,
        Match ///< LAYMCH: the selection to the layer of the object at `pick`
    };
    Op op = Op::Off;
    Vec2 pick{};
    double radius = 0.0;
    std::uint64_t group = 0;
};
/// LAYMRG / LAYDEL: every object on the source layers -- named in `sources`, or the layers
/// of the objects at `source_picks` -- moved to the target layer (`target`, or the layer of
/// the object at `target_pick`), or erased when there is no target (LAYDEL). One undo step.
/// The emptied layers stay for PURGE: taking a layer out would cost UNDO the objects' layers.
struct LayerMergeCommand {
    std::vector<std::string> sources;
    std::vector<Vec2> source_picks;
    std::string target;
    std::optional<Vec2> target_pick;
    bool erase = false; ///< LAYDEL
    double pick_radius = 0.0;
    std::uint64_t group = 0;
};
/// -LAYER: one option on the layers `names` lists (comma separated, `*` and `?` wild
/// cards, any case; empty: the current layer). List reports them; New adds each one not
/// there; Make adds the one layer if need be and makes it current; Set makes it current;
/// Rename gives the one layer the name `to` (not layer 0, not to a name in use); On, Off,
/// Freeze, Thaw, Lock and Unlock switch them (the current layer is not frozen); Color,
/// Ltype and LWeight give them `color`, `linetype` or `lineweight` (1/100 mm).
/// Plot sets whether they are plotted (`plot`); Description gives them `description`.
struct LayerEditCommand {
    enum class Op : std::uint8_t {
        List, New, Make, Set, Rename, On, Off, Freeze, Thaw, Lock, Unlock, Color, Ltype, LWeight, Plot, Description,
        Transparency
    };
    Op op = Op::List;
    std::string names;
    std::string to;
    Rgb color{};
    Linetype linetype = Linetype::Continuous;
    std::uint8_t lineweight = 25;
    bool plot = true;
    std::string description;
    std::uint8_t transparency = 0; ///< TRansparency: percent, 0..90
    std::uint64_t group = 0;       ///< the undo step (0: none)
};
/// Move every selected entity to layer `index` (one undo group).
struct SetEntityLayerCommand {
    std::uint16_t index = 0;
    std::uint64_t group = 0;
};
/// Set (or clear) the colour override on every selected entity. `by_layer == true`
/// reverts to ByLayer; otherwise `color` is the explicit override.
struct SetEntityColorCommand {
    bool by_layer = true;
    Rgb color{};
    std::uint64_t group = 0;
};

/// MATCHPROP step 1: capture the entity nearest `point` (within `radius`) as the match
/// source. Snapshots its property values on the geometry thread (UI never reads the
/// store). No undo entry -- it only records the source for subsequent applies.
struct MatchPropPickSourceCommand {
    Vec2 point;
    double radius = 0.0;
};
/// MATCHPROP noun-verb: use the FIRST selected entity as the match source (when MA is run
/// with a selection already active). Reduces the selection to that source. No undo entry.
struct MatchPropSourceFromSelectionCommand {};
/// MATCHPROP step 2: apply the captured source's properties (filtered by `filter`) onto
/// the entity nearest `point`. Each target is its own undo group, so individual matches
/// undo in reverse (AutoCAD behaviour). No-op if there is no captured source / no target.
struct MatchPropApplyCommand {
    Vec2 point;
    double radius = 0.0;
    MatchPropFilter filter{};
    std::uint64_t group = 0;
};
/// MATCHPROP onto the whole current selection (a window or crossing of destinations),
/// one undo group; the selection is cleared afterwards.
struct MatchPropApplySelectionCommand {
    MatchPropFilter filter{};
    std::uint64_t group = 0;
};

using CommandVariant =
    std::variant<AddLineCommand, AddPolylineCommand, AddCircleCommand, AddArcCommand, EraseCommand,
                 ErasePickCommand, UndoLastGroupCommand, RedoLastGroupCommand, UndoLastOpCommand,
                 SetCursorCommand, SelectPickCommand, SelectWindowCommand, SelectAllCommand,
                 ClearSelectionCommand, EraseSelectionCommand, MoveSelectionCommand,
                 CopySelectionCommand, MirrorSelectionCommand, OffsetPickCommand, TrimPickCommand,
                 RotateSelectionCommand, ScaleSelectionCommand, ArrayRectCommand, ArrayPolarCommand,
                 ExtendPickCommand, FilletPickCommand, ChamferPickCommand, SaveDocumentCommand,
                 OpenDocumentCommand, AutosaveCommand, NewDocumentCommand, AddLayerCommand, SetLayerCommand,
                 RemoveLayerCommand, SetCurrentLayerCommand, SetEntityLayerCommand,
                 SetEntityColorCommand, AddTextCommand, AddDimensionCommand, AddDimStyleCommand,
                 SetDimStyleCommand, SetCurrentDimStyleCommand, SetDimVarCommand, RenameDimStyleCommand,
                 DeleteDimStyleCommand, SetLineweightDisplayCommand,
                 AddLeaderCommand,
                 AddObjectDimensionCommand, ResolveDimObjectCommand, SetViewScaleCommand,
                 GripDragCommand, AddMTextCommand, AddMLeaderCommand, EditTextContentCommand,
                 ArrayPathCommand, AddPointCommand, AddXlineCommand, AddEllipseCommand,
                 AddSplineCommand, SaveNamedViewCommand, DeleteNamedViewCommand,
                 CreateGroupCommand, UngroupCommand, SetPickStyleCommand, SetUnitsCommand,
                 AuditCommand, SetTextStyleCommand, SetCurrentTextStyleCommand, DefineBlockCommand,
                 InsertBlockCommand, WriteBlockCommand, RegenCommand, PeditCommand,
                 SetWipeoutFramesCommand, WipeoutFromPolylineCommand, AddAttDefCommand,
                 LayerPreviousCommand, SetLayerpModeCommand, LayerStateCommand, FindTextCommand, SpellTextsCommand, FieldObjectCommand,
                 BlockParameterCommand, DynamicValueCommand,
                 TextCaseCommand, PropsFromPickCommand, ScaleDrawingCommand, MLeaderAlignCommand,
                 FlattenCommand, ChangeCommand, HatchBoundaryCommand, DimJogCommand, DimInspectCommand, TextExplodeCommand, TableStyleCommand,
                 TextCountCommand, TextFitCommand, GlobalAttEditCommand, VpScaleQueryCommand, SplineEditCommand,
                 TextMaskCommand,
                 SetAttDispCommand, SetInsertAttribCommand, RefEditCommand, RefSetCommand,
                 RefCloseCommand, PolylineVertexCommand, AttachImageCommand, SetImageClipCommand,
                 SetImageFrameCommand, SetActiveSpaceCommand, LayoutCommand, AddViewportCommand,
                 CreateViewportCommand, ViewportBoundaryCommand, SetViewportViewCommand, EnterMspaceCommand, LeaveMspaceCommand,
                 XrefAttachCommand, XrefReloadCommand, XrefDetachCommand, XrefListCommand,
                 CompareCommand, XrefBindCommand, XrefPathCommand, XrefModeCommand, XrefChangeCommand,
                 SetImagePolyClipCommand, XclipCommand, SetViewportLayerFreezeCommand,
                 SetInsertAttribsCommand, SetBlockAttDefsCommand, VportsCommand,
                 DividePathCommand, BreakCommand,
                 AlignSelectionCommand, LengthenCommand, PurgeCommand, StretchPreviewCommand,
                 TransformPreviewCommand, AddCircleTangentCommand, FilletPolylineCommand, HatchPreviewCommand,
                 AddBlockMLeaderCommand, CollectMLeadersCommand, AlignSpaceCommand, ArcTextCommand, SuperHatchCommand,
                 XlineOffsetCommand, XlineReferenceCommand, SetMirrtextCommand, DimAssocCommand, DimGripMenuCommand, ArrayPreviewCommand, AddPatternCommand, HatchEditCommand, ReplaceBlockCommand, AttSyncCommand, DrawOrderCommand, SetLayerFiltersCommand,
                 SetCurrentPropsCommand,
                 ChamferPolylineCommand,
                 RevcloudObjectCommand, RevcloudReverseCommand, ExplodeSelectionCommand,
                 SetPropertyCommand, SetLtscaleCommand, AddInsertCommand,
                 SyncCommand, BuildPlotSnapshotCommand, AddPageSetupCommand, RemovePageSetupCommand, ToggleFramesCommand, UpdateFieldsCommand, RenameObjectCommand, DataExtractCommand, NestedCopyCommand,
                 ExportDimStylesCommand, ImportDimStylesCommand, JoinPickCommand,
                 JoinSelectionCommand, CreateDocumentCommand, SwitchDocumentCommand,
                 CloseDocumentCommand, CopyClipboardCommand, CutClipboardCommand, PasteDocumentCommand, ModuleEditCommand,
                 PastePreviewCommand, TrimPathCommand, SetTrimEdgesCommand, TrimPreviewCommand, FilletPreviewCommand, DimArrangeCommand, SetDimLayerCommand, LayerToolCommand,
                 DimEditCommand, SetDimOverrideCommand, AddCenterMarkCommand,
                 ReverseSelectionCommand, CopyToLayerCommand, ChangePropsCommand, OverkillCommand,
                 BlendCommand, BoundaryCommand, CenterlineCommand, CenterObjectCommand, LayerEditCommand, QuickDimCommand,
                 SetPointDisplayCommand, SetLimitsCommand, SetInsBaseCommand, UcsCommand, LoadBlockFileCommand,
                 SetDataLinkCommand, InsertLinkedTableCommand, DataLinkUpdateCommand, TableExportCommand, MLeaderEditCommand, LoadLinetypesCommand, HatchDrawnCommand, HatchRemoveBoundaryCommand, DimBreakCommand, MLeaderStyleCommand, SetLayoutPageCommand, BlockEditCommand, LayerMergeCommand,
                 SetUnitsDefaultsCommand, AttOutCommand, AttInCommand, VpSyncCommand, ExtrimCommand,
                 PasteClipboardCommand, MatchPropPickSourceCommand,
                 MatchPropSourceFromSelectionCommand, MatchPropApplyCommand, AddHatchCommand,
                 HatchFromSelectionCommand, HatchPickPointCommand, AddFcfCommand,
                 AddDatumCommand, AddImageCommand, AddTableCommand, AddMLineCommand,
                 MLineStyleCommand, MLineEditCommand,
                 StretchSelectionCommand, AreaQueryCommand, ListQueryCommand,
                 SelectFenceCommand, SelectPolygonCommand, SelectLastCommand,
                 SelectPreviousCommand, SelectGroupCommand, SelectUndoCommand,
                 SelectHandleCommand, SelectPreviewCommand, SelectSimilarCommand,
                 SelectFilterCommand, IsolateObjectsCommand, OopsCommand, GroupEditCommand,
                 ListGroupsCommand, SetLtscaleModesCommand, MatchPropApplySelectionCommand,
                 SetCeltscaleCommand, SetAnnotationScaleCommand, SetFillModeCommand, OffsetPreviewCommand, JustifyTextCommand,
                 ScaleTextCommand, TextToMTextCommand, MeasureQueryCommand, MassPropQueryCommand, RegionCommand, TimeCommand,
                 StatusQueryCommand, SetDrawingPropsCommand,
                 AddConstraintCommand, ConstraintToolCommand, SetParameterCommand, ChangeConstraintsCommand, TableChangeCommand,
                 ChainDimensionCommand>;

template <class T, class Variant> struct IsAlternative : std::false_type {};
template <class T, class... Ts>
struct IsAlternative<T, std::variant<Ts...>> : std::bool_constant<(std::is_same_v<T, Ts> || ...)> {};

/// One edit for the engine: any of the above. Used as the variant it is (std::visit, std::get_if).
///
/// A class of its own so that the code that copies, moves and destroys any of some 270 kinds
/// exists once, in command.cpp. As a plain variant it was repeated wherever a command is held,
/// which MSVC ran out of memory on.
class Command : public CommandVariant {
public:
    Command();
    Command(const Command&);
    Command(Command&&) noexcept;
    Command& operator=(const Command&);
    Command& operator=(Command&&) noexcept;
    ~Command();

    template <class T>
        requires IsAlternative<std::remove_cvref_t<T>, CommandVariant>::value
    Command(T&& edit) : CommandVariant(std::in_place_type<std::remove_cvref_t<T>>, std::forward<T>(edit)) {}
};

} // namespace musacad::core
