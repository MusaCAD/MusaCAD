// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "musacad/core/data_extract.hpp"
#include "musacad/core/grid_settings.hpp"
#include "musacad/command/form.hpp"
#include "musacad/command/tracking.hpp"
#include "musacad/core/block_attdef_info.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/named_view.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/core/tiled_viewport.hpp"
#include "musacad/core/snap.hpp"
#include "musacad/core/text_style.hpp"
#include "musacad/core/units.hpp"
#include "musacad/core/entity_handle.hpp"
#include "musacad/core/math/math.hpp"

namespace musacad::command {

/// What the active command wants previewed as the cursor moves. The renderer
/// composes the actual overlay from this plus the live (constrained) cursor;
/// nothing here touches the GeometryStore.
enum class PreviewKind {
    None,
    Segment,    ///< rubber-band from points[0] to the cursor (LINE next segment)
    Polyline,   ///< chain through points + rubber-band to the cursor
    Rectangle,  ///< rectangle from points[0] to the cursor
    Circle,     ///< circle centred at points[0], radius = |cursor - center|
    Arc,        ///< 3-point arc through points (1 or 2) + the cursor
    Move,       ///< ghost of the selection translated by (cursor - points[0])
    Mirror,     ///< ghost of the selection reflected across points[0]..cursor
    Rotate,     ///< ghost of the selection rotated about points[0] by angle to cursor
    Scale,      ///< ghost of the selection scaled about points[0] by |cursor - base|
    Dimension,  ///< full dimension rubber-band following the cursor to its placement
    Polygon,    ///< regular n-gon about points[0], sized by the cursor (POLYGON)
    Ellipse,    ///< ELLIPSE rubber band: see PreviewSpec's ellipse fields
    Spline,     ///< SPLINE: the curve through/over points + cursor (see spline fields)
    Xline,      ///< XLINE / RAY: the construction line the click would make (xline_mode)
    Text,       ///< TEXT: the line being typed, where it will stand (see the text fields)
    Outline,    ///< segment pairs in `points`, as offsets from the cursor (TABLE's grid)
};

/// The end of the last line or arc drawn and the heading there: what LINE and ARC
/// continue from when Enter answers their first prompt.
struct LastSegment {
    core::Vec2 end{};
    double tangent = 0.0; ///< radians, the direction of travel at `end`
    bool arc = false;     ///< from an arc: LINE continues tangent, asking only a length
};

struct PreviewSpec {
    PreviewKind kind = PreviewKind::None;
    std::vector<core::Vec2> points; ///< committed anchors so far

    // Rectangle preview parameters (RECTANGLE Dimensions/Area/Rotation options). When
    // fixed_w/fixed_h are > 0 the previewed rectangle is that fixed size and only its
    // QUADRANT follows the cursor (relative to points[0]); otherwise it is the normal
    // corner-to-corner rubber band. `rect_rotation` (radians) rotates it about points[0].
    // These parameterise the existing PreviewKind::Rectangle path -- not a new pipeline.
    double fixed_w = 0.0;
    double fixed_h = 0.0;
    double rect_rotation = 0.0;
    /// RECTANG's corner treatment (Fillet radius, or the two Chamfer distances), drawn on
    /// the band exactly as the commit will cut the corners.
    double rect_fillet = 0.0;
    double rect_chamfer_d1 = 0.0;
    double rect_chamfer_d2 = 0.0;
    /// MTEXT's box (PreviewKind::Rectangle): the justification it hangs from (0..8: top,
    /// middle, bottom rows of left, centre, right), shown as the way the text will flow;
    /// -1: not a text box.
    int mtext_attach = -1;
    /// Polygon preview: how many sides, and whether the cursor distance is the
    /// circumradius (inscribed) or the apothem (circumscribed). Parameterises the
    /// PreviewKind::Polygon path the same way fixed_w/fixed_h parameterise Rectangle.
    int sides = 4;
    bool inscribed = true;
    /// POLYGON [Edge]: points[0] is the first edge end and the cursor the second; the
    /// polygon stands on that edge, to its left.
    bool polygon_edge = false;
    /// XLINE / RAY (PreviewKind::Xline): 0 through points[0] and the cursor (a ray from
    /// points[0] when `xline_ray`); 1 horizontal through the cursor; 2 vertical; 3 at
    /// `xline_angle` through the cursor; 4 the bisector of points[0] -> points[1] and
    /// points[0] -> cursor.
    int xline_mode = 0;
    bool xline_ray = false;
    double xline_angle = 0.0;
    /// STRETCH's second-point step: besides the Segment rubber line from points[0], the
    /// viewport streams the cursor delta to the engine, which previews the whole
    /// selection stretched by it (StretchPreviewCommand). A flag on the existing Segment
    /// kind rather than a new kind, so Dynamic Input's length/angle fields and ortho
    /// behave exactly as they do for LINE with no second code path.
    bool live_stretch = false;
    /// A hot grip's STRETCH (GripModeCommand): the viewport streams the resolved cursor to
    /// the engine's grip drag (GripDragCommand Move), which previews the object edited.
    bool grip_hot = false;
    /// A hot grip's STRETCH measured from the object, as AutoCAD's grip dimensions are: a
    /// line's other end, the polyline vertex before, a circle's or an arc's centre (with
    /// `grip_radius`). Dynamic Input's fields are then the length change, the resulting
    /// length (or radius) and the angles DYNDIGRIP asks for; `points[0]` stays the grip.
    std::optional<core::Vec2> grip_anchor{};
    bool grip_radius = false;
    /// MLINE (PreviewKind::Polyline): the path drawn as the multiline -- its elements at these
    /// offsets from it (justified and scaled), the ends at these angles (degrees). Empty: the
    /// path alone.
    std::vector<double> mline_offsets{};
    double mline_start_angle = 90.0;
    double mline_end_angle = 90.0;
    /// ROTATE / SCALE (PreviewKind::Rotate / Scale): points[0] is the base point. The
    /// live angle is the cursor's bearing from it minus `ref_angle` (radians; ROTATE
    /// Reference), the live factor the cursor's distance from it divided by
    /// `ref_length` (SCALE Reference; 1 = the plain factor). The viewport streams the
    /// selection under that transform to the engine (TransformPreviewCommand) and shows
    /// the value at the cursor.
    double ref_angle = 0.0;
    double ref_length = 1.0;
    /// PreviewKind::Outline anchored at a point and sized by the cursor -- IMAGEATTACH's and
    /// INSERT's scale: `points` are segment pairs at scale 1 about the anchor, scaled by the
    /// cursor's distance from it (AutoCAD's factor, over `ref_length`), or, `outline_corner`,
    /// by the cursor's X and Y offsets from it (INSERT's opposite corner), or, `outline_rotate`,
    /// turned by the cursor's bearing from it (the rotation angle). Unset: the outline is
    /// carried at the cursor.
    std::optional<core::Vec2> outline_anchor{};
    bool outline_corner = false;
    bool outline_rotate = false;
    /// CIRCLE (PreviewKind::Circle): 0 centre + radius to the cursor, 1 centre + diameter
    /// to the cursor, 2 the cursor is the other end of the diameter from points[0], 3 the
    /// circle through points[0], points[1] and the cursor.
    int circle_mode = 0;
    /// ARC (PreviewKind::Arc), the arc through the cursor for the step in hand: 1 three
    /// points (points = start, second); 2 start + centre awaiting the end; 3 ... the
    /// included angle; 4 ... the chord length; 5 start + end awaiting the centre; 6 ...
    /// the included angle; 7 ... the tangent direction; 8 ... the radius; 9 continuing
    /// tangent (`arc_tangent`) from points[0]. Ctrl at the viewport flips the direction
    /// where AutoCAD's prompt says so.
    int arc_mode = 0;
    double arc_tangent = 0.0;
    /// PLINE (PreviewKind::Polyline): the bulge of each committed segment (points[i] to
    /// points[i + 1]; empty = all straight), and the arc step in hand for the rubber
    /// band: 0 a line to the cursor; 1 an arc tangent to the last segment (`pline_tangent`)
    /// to the cursor; 2 a fixed included angle (`pline_angle`) to the cursor; 3 a fixed
    /// centre (`pline_center`) to the ray through the cursor; 4 a fixed start direction
    /// (`pline_tangent`) to the cursor; 5 a fixed radius (`pline_radius`) to the cursor; 6
    /// through a fixed second point (`pline_second`) to the cursor.
    std::vector<double> bulges = {};
    /// TEXT (PreviewKind::Text): points[0] is the text's point and points[1] its second
    /// (Aligned, Fit); the viewport draws what has been typed so far in this frame.
    std::uint8_t text_justify = 0;
    double text_height = 2.5;
    double text_rotation = 0.0;
    double text_width_factor = 1.0;
    /// ... the widths of the committed segments (two per segment: start, end; empty =
    /// none), the widths the next segment will take, and whether the step in hand is a
    /// plain next-point pick (Dynamic Input then offers its length and angle fields,
    /// measured from the last vertex).
    std::vector<double> widths = {};
    double pline_w0 = 0.0;
    double pline_w1 = 0.0;
    bool pline_dyn = false;
    int pline_arc_mode = 0;
    double pline_tangent = 0.0;
    double pline_angle = 0.0;
    double pline_radius = 0.0;
    core::Vec2 pline_center{};
    core::Vec2 pline_second{};
    /// ELLIPSE preview (PreviewKind::Ellipse): points[0] is the centre and `major` the
    /// major half-axis. Stage 0: the other half-axis follows the cursor, axes swapping
    /// when it grows past the major -- the same rule the command commits with. Stage 1:
    /// the ellipse is fixed (`ratio`) and a rubber line from the centre shows the start
    /// angle being picked. Stage 2: the elliptical arc from `ellipse_start` to the
    /// cursor's parameter.
    core::Vec2 major{};
    double ratio = 1.0;
    int ellipse_stage = 0;
    double ellipse_start = 0.0;
    /// SPLINE preview (PreviewKind::Spline): `points` are the fit points (spline_fit)
    /// or the control vertices so far; the cursor is appended as the next one and the
    /// curve is fitted/evaluated exactly as the command will commit it.
    bool spline_fit = true;
    int spline_degree = 3;
    int spline_knots = 0; ///< 0 chord, 1 square root, 2 uniform
    std::optional<core::Vec2> spline_start_tangent{}; ///< start Tangency given
    /// 1: the cursor gives the start tangent (from the first point), 2: the end tangent
    /// (from the last); the cursor is then not a fit point.
    int spline_tangent_cursor = 0;
    double spline_tolerance = 0.0; ///< toLerance: the curve within this of its fit points
    // True while the command is awaiting a single scalar/keyword at a value sub-prompt
    // (RECTANGLE Dimensions length/width, Area, Rotation) rather than the two-field
    // corner drag. With Dynamic Input on this routes the step to the at-cursor
    // sub-prompt cell instead of the on-geometry Length/Width fields.
    bool scalar_prompt = false;

    // Dimension preview only: the subtype (core::DimType) and style index. `points`
    // holds the def points (a, b) for two-point dims; for object-based dims it is
    // empty and the def points come from the snapshot's pending_dim_* (resolved once
    // at the object pick). The cursor supplies the dimension-line placement.
    int dim_type = -1; ///< -1 = not a dimension preview
    std::uint16_t dim_style = 0;
    /// A linear dimension's line angle when the author fixed it (Horizontal, Vertical,
    /// Rotated); otherwise it turns with the cursor (core::orient_linear_dim).
    bool dim_angle_fixed = false;
    double dim_angle = 0.0;
    double dim_axis = 0.0; ///< else, what counts as horizontal (the UCS's X axis)
    /// DIMANGULAR's Quadrant point: the angle it stands in is dimensioned, wherever the
    /// arc is then placed. (Three points: `points` holds the vertex and both endpoints.)
    bool dim_has_quadrant = false;
    core::Vec2 dim_quadrant{};
    /// PASTECLIP: the clip's objects follow the cursor (the engine draws them).
    /// FILLET / CHAMFER at the second object: the viewport streams the cursor as the second
    /// pick and the engine draws what it would make (Shift: a sharp corner).
    bool fillet_hover = false;
    core::Vec2 fillet_first{};
    double fillet_radius = 0.0;
    bool fillet_trim = true;
    bool fillet_chamfer = false;
    double chamfer_d1 = 0.0;
    double chamfer_d2 = 0.0;
    double chamfer_angle = -1.0; ///< CHAMFER's Angle method (radians), else < 0
    /// TRIM / EXTEND at the object prompt: the viewport streams the cursor and the engine
    /// draws the part a pick there would trim away (or add, `trim_extend`; Shift swaps).
    bool trim_hover = false;
    bool trim_extend = false;
    bool trim_quick = true;
    /// HATCH at its pick prompt: once the cursor rests, the viewport asks the engine for the
    /// area a pick there would fill, and it is outlined (#41).
    bool hatch_hover = false;
    bool paste_band = false;
};

/// Sink for command-line text output (scrollback + the active prompt).
/// Implemented by the command-line widget.
class CommandOutput {
public:
    virtual ~CommandOutput() = default;
    virtual void append_line(const std::string& line) = 0;
    virtual void set_prompt(const std::string& prompt) = 0;
    /// A line an AutoLISP routine wrote (princ, prompt): shown as any other, but a script does
    /// not read it as a command turning down what was typed.
    virtual void append_text(const std::string& line) { append_line(line); }
};

/// What a running script needs of the program (SCRIPT, -PLOT): the file commands take their
/// path from it and open no window. Each call returns "" when it worked, else the reason.
class ScriptHost {
public:
    virtual ~ScriptHost() = default;
    /// A script is typing now.
    [[nodiscard]] virtual bool scripted() const = 0;
    /// A path typed in the script: it starts at the script's folder.
    [[nodiscard]] virtual std::string script_path(const std::string& path) const { return path; }
    [[nodiscard]] virtual bool drawing_changed() const = 0; ///< it has unsaved changes
    /// How many of the open drawings have unsaved changes (CLOSEALL asks about them all).
    [[nodiscard]] virtual int changed_drawings() const { return drawing_changed() ? 1 : 0; }
    virtual std::string script_action(const std::string& action, const std::string& path) = 0;
    virtual std::string start_script(const std::string& path) = 0;
    virtual std::string delay_script(int milliseconds) = 0;
    /// -PLOT: `layout` ("" the one in front), `setup` a page setup's name ("" none), `path`
    /// ("" the drawing's name). The file's extension picks the format.
    virtual std::string plot_to_file(const std::string& layout, const std::string& setup, const std::string& path) = 0;
    /// What is wrong with the layout name or the page setup name typed at -PLOT ("" when
    /// either is empty or both exist), so it is said at that prompt and not after the last.
    [[nodiscard]] virtual std::string plot_name_problem(const std::string& /*layout*/, const std::string& /*setup*/) {
        return {};
    }
    /// -SMARTPLOT: the sheets found by their frames -- `kind` 0 any shaped like paper, 1 the
    /// title blocks `names`, 2 the frames on the layers `names` -- to the PDF `path` ("" the
    /// drawing's name), or a PDF each when it is a folder.
    virtual std::string smart_plot_to_file(int /*kind*/, const std::string& /*names*/, const std::string& /*path*/) {
        return "it needs the drawing window.";
    }
};

/// What the Data Extraction window is set to.
struct DataExtractionSettings {
    core::ExtractOptions what{};
    bool all = true;     ///< the whole drawing, not only the selected objects
    bool table = true;   ///< a table in the drawing (its place is asked for afterwards)
    std::string path{};  ///< a CSV file; "" for none
};

/// The Insert Table window's settings (TABLE): the table style, the columns and their
/// width, the data rows and their height in lines, and whether a title and a header row
/// come above the data rows.
struct InsertTableSettings {
    std::uint16_t style = 0;
    int cols = 5;
    double col_width = 63.5;
    int rows = 1;
    int row_lines = 1;
    bool title = true;
    bool header = true;
    std::string link{}; ///< From a data link: its name (the table takes the file's rows and columns)
    bool window = false; ///< Insertion behavior Specify window: the columns' width and the rows from it
};

/// QLEADER's Leader Settings: the annotation (MText, or None), whether the text width is
/// asked and the text always left-justified, how many leader points before the text (0: no
/// limit, Enter ends), the arrowhead (core::ArrowType; 255: the dimension style's), and the
/// angle constraints of the first and second segments (0 any, 1 horizontal, 2 90, 3 45,
/// 4 30, 5 15 degrees).
struct QLeaderSettings {
    bool mtext = true;
    bool prompt_width = true;
    bool left_justify = false;
    int max_points = 3;
    std::uint8_t arrow = 255;
    std::uint8_t first_angle = 0;
    std::uint8_t second_angle = 0;
};

/// View operations a command may request (ZOOM). Implemented by the viewport;
/// kept on the render/UI side so it never involves the geometry thread.
class ViewControl {
public:
    virtual ~ViewControl() = default;
    virtual void zoom_extents() = 0;
    virtual void zoom_scale(double factor) = 0;
    /// Enable left-button dragging for the interactive PAN command.
    virtual void set_pan_mode(bool on) { (void)on; }
    /// Finite drawing / selection extents in world coordinates.
    virtual bool content_bounds(core::Vec2& min, core::Vec2& max) const {
        (void)min;
        (void)max;
        return false;
    }
    virtual bool selection_bounds(core::Vec2& min, core::Vec2& max) {
        (void)min;
        (void)max;
        return false;
    }

    /// VIEW: the current camera (world centre, pixels per drawing unit) and the
    /// viewport size in pixels. Defaults say "unavailable" for headless hosts.
    [[nodiscard]] virtual bool current_view(core::Vec2& center, double& scale) {
        (void)center;
        (void)scale;
        return false;
    }
    virtual void set_view(core::Vec2 center, double scale) {
        (void)center;
        (void)scale;
    }
    [[nodiscard]] virtual bool viewport_size(int& w, int& h) const {
        (void)w;
        (void)h;
        return false;
    }
    /// Running object snaps: the mask (bits of SnapType), a setter (-OSNAP), and the
    /// settings dialog (OSNAP / DDOSNAP).
    [[nodiscard]] virtual std::uint32_t snap_mask() const { return 0; }
    virtual void set_snap_mask(std::uint32_t mask) { (void)mask; }
    /// A one-time object snap was typed (or given up): the snap under the cursor is to be
    /// found again with the mask now in force.
    virtual void snap_override_changed() {}
    /// POLAR (F10) and OTRACK (F11) as the status bar has them, for the commands that
    /// switch them.
    virtual void set_polar_mode(bool on) { (void)on; }
    virtual void set_otrack_mode(bool on) { (void)on; }
    /// ORTHO (F8), SNAP (F9) and GRID (F7) likewise, and whether the grid is shown.
    virtual void set_ortho_mode(bool on) { (void)on; }
    virtual void set_snap_mode(bool on) { (void)on; }
    virtual void set_grid_mode(bool on) { (void)on; }
    [[nodiscard]] virtual bool grid_mode() const { return false; }
    /// GRID's spacing and display (the view draws the grid by them).
    virtual void set_grid_settings(const core::GridSettings& g) { (void)g; }
    /// LAYER: the Layer Properties Manager. False when there is none (no window, a test):
    /// the command then works at the command line, as -LAYER.
    [[nodiscard]] virtual bool layer_dialog() { return false; }
    virtual void osnap_settings_dialog() {}
    /// FIND: the Find and Replace window; false where there is none (the command line asks).
    virtual bool find_dialog() { return false; }
    /// LAYWALK: the window that shows only the layers chosen in it; false where there is none.
    virtual bool layer_walk_dialog() { return false; }
    /// STYLE: the Text Style window; false where there is none (the command line asks).
    virtual bool text_style_dialog() { return false; }
    /// PREVIEW: the plot as it will come out, with the last plot's settings.
    virtual bool plot_preview() { return false; }
    /// EXPORTPDF: the sheet in front to a PDF file; PUBLISH: the sheets chosen, one PDF page
    /// each (false where there is no window to ask in).
    virtual bool export_pdf() { return false; }
    virtual bool publish() { return false; }
    /// PAGESETUP: the Page Setup Manager.
    virtual bool page_setup_manager() { return false; }
    /// STYLESMANAGER: the Plot Style Manager.
    virtual bool plot_style_manager() { return false; }
    /// PARAMETERS: the Parameters Manager.
    virtual bool parameters_manager() { return false; }
    /// The file commands the window carries out: NEW, OPEN, QSAVE, SAVEAS, CLOSE, CLOSEALL,
    /// QUIT, IMPORT (DXFIN) and EXPORT (DXFOUT). False where there is no window.
    [[nodiscard]] virtual ScriptHost* script_host() { return nullptr; }
    virtual bool window_action(const std::string& action) {
        (void)action;
        return false;
    }
    /// FIELD: the Field window sets `code` (a field expression, `%<\AcVar Date \f "M/d/yyyy">%`).
    /// 1 OK, 0 cancelled, -1 no window (the command asks at the command line).
    virtual int field_dialog(std::string& code) {
        (void)code;
        return -1;
    }
    /// TOLERANCE: the Geometric Tolerance window fills `cells` (the characteristic first,
    /// then the tolerances and the datums, as raw cell text). 1 OK, 0 cancelled, -1 no
    /// window (the command asks at the command line).
    virtual int tolerance_dialog(std::vector<std::string>& cells) {
        (void)cells;
        return -1;
    }
    /// A copy of the drawing in front as it is now, with everything sent before it done, and
    /// its document's id. nullptr when there is none to give.
    virtual std::shared_ptr<const core::GeometryStore> drawing_copy(std::uint64_t& document) {
        (void)document;
        return nullptr;
    }
    /// A module's form: 1 with the values taken, 0 cancelled, -1 no window (the values are asked
    /// for at the command line).
    virtual int form_dialog(Form& form) {
        (void)form;
        return -1;
    }
    /// A list to pick one name from (BLOCKREPLACE's blocks): 1 picked into `chosen`, 0
    /// cancelled, -1 no window.
    virtual int choose_dialog(const std::string& title, const std::vector<std::string>& items, std::string& chosen) {
        (void)title;
        (void)items;
        (void)chosen;
        return -1;
    }
    /// Workspaces (WORKSPACE, WSCURRENT, WSSAVE): the names, the built-in one first, and the
    /// current one; empty where there is no window.
    [[nodiscard]] virtual std::vector<std::string> workspaces() const { return {}; }
    [[nodiscard]] virtual std::string current_workspace() const { return {}; }
    /// A workspace made current ("current"), saved from the window as it is ("saveas"),
    /// renamed ("rename", to `to`) or deleted ("delete"); "dialog" opens WSSAVE's Save
    /// Workspace. False when it is not done.
    virtual bool workspace_op(const std::string& op, const std::string& name, const std::string& to) {
        (void)op;
        (void)name;
        (void)to;
        return false;
    }
    /// NAVBAR: the navigation bar shown or hidden; false where there is no window.
    virtual bool set_navbar(bool on) {
        (void)on;
        return false;
    }
    /// COLOR: the Select Color window over `io` (ByLayer, an index colour or a true colour;
    /// `by_layer` and `color`). 1 = OK, 0 = cancelled, -1 = no window here.
    virtual int select_color_dialog(bool& by_layer, core::Rgb& color) {
        (void)by_layer;
        (void)color;
        return -1;
    }
    /// LWEIGHT: the Lineweight Settings window over the current lineweight (`by_layer`,
    /// `lineweight` in 1/100 mm). 1 = OK, 0 = cancelled, -1 = no window here.
    virtual int lineweight_dialog(bool& by_layer, std::uint8_t& lineweight) {
        (void)by_layer;
        (void)lineweight;
        return -1;
    }
    /// LINETYPE: the Linetype Manager. False where there is no window.
    virtual bool linetype_manager() { return false; }
    /// QLEADER Settings: the Leader Settings window over `io`. 1 = OK, 0 = cancelled, -1 =
    /// no window here.
    virtual int qleader_settings_dialog(QLeaderSettings& io) {
        (void)io;
        return -1;
    }
    /// TABLE: the Insert Table window over `io`, the choice left in it. 1 = OK, 0 =
    /// cancelled, -1 = no window here (the command line asks).
    virtual int insert_table_dialog(InsertTableSettings& io) {
        (void)io;
        return -1;
    }
    /// DATAEXTRACTION: the Data Extraction window over `io`. 1 = OK, 0 = cancelled, -1 = no
    /// window here (the command line asks).
    virtual int data_extraction_dialog(DataExtractionSettings& io) {
        (void)io;
        return -1;
    }
    /// MTEXT's floating editor: 1 accepted, 0 cancelled, -1 command-line host. `attach` is the
    /// justification (0..8) it opens with, and the one chosen there.
    virtual int mtext_editor(core::Vec2 at, std::string& content, double height, const std::string& font, int& attach) {
        (void)at; (void)content; (void)height; (void)font; (void)attach;
        return -1;
    }
    /// TABLEEDIT: the text editor on the table cell (or text) at `at`, as a double-click
    /// opens it; false where there is none there or no window.
    virtual bool edit_text_at(core::Vec2 at) {
        (void)at;
        return false;
    }
    /// The same, as soon as something editable stands at `at` (a table just placed: the
    /// engine adds it a moment later); false where there is no window.
    virtual bool edit_text_soon(core::Vec2 at) {
        (void)at;
        return false;
    }
    /// VIEW: the View Manager; LAYERSTATE: the Layer States Manager (false where there is
    /// no window: the command line asks).
    virtual bool view_manager() { return false; }
    virtual bool layer_states_manager() { return false; }
    /// TABLESTYLE: the Table Style window (false where there is none: the command line asks).
    virtual bool table_style_dialog() { return false; }
    /// DIMINSPECT: the Inspection Dimension window, starting from `io` (shape, label, rate)
    /// and leaving the choice in it (`remove` for Remove Inspection). 1 = OK, 0 = cancelled,
    /// -1 = no window here (the command line asks).
    virtual int dim_inspect_dialog(core::DimInspectCommand& io) {
        (void)io;
        return -1;
    }
    /// HELP / F1: the command reference in the browser; false where there is none.
    virtual bool open_help() { return false; }
    /// EATTEDIT: open the attribute editor for the block reference under `pick` (the UI
    /// hit-tests the published attribute targets; nothing there = a message).
    virtual void attribute_editor_at(core::Vec2 pick, double pick_radius) {
        (void)pick;
        (void)pick_radius;
    }
    /// BATTMAN: open the Block Attribute Manager.
    virtual void block_attribute_manager() {}
    /// VPORTS: the model window's tiles with their LIVE views (one whole-window tile when
    /// not split), and which one is current.
    [[nodiscard]] virtual std::vector<core::TiledViewport> tiled_viewports() const { return {}; }
    [[nodiscard]] virtual int active_tile() const { return 0; }
    /// IMAGEATTACH's file picker; returns the chosen path, or "" (none / headless).
    [[nodiscard]] virtual std::string image_file_dialog() { return {}; }
    /// A generic open-file picker (XREF Attach); `filter` is a Qt-style filter string.
    [[nodiscard]] virtual std::string open_file_dialog(const std::string& /*filter*/) { return {}; }
    /// A file to write (DIMEX): the path chosen, or empty when cancelled or there is no window.
    [[nodiscard]] virtual std::string save_file_dialog(const std::string& /*filter*/, const std::string& /*suggested*/) {
        return {};
    }
    /// Toggle the Properties palette (PR). Default no-op (headless/tests).
    virtual void open_properties() {}
    /// DWG import/export via the external converter. Default no-op (headless/tests).
    virtual void import_dwg() {}
    virtual void export_dwg() {}
    /// Open the PLOT/print dialog (PDF + printer). Default no-op (headless/tests).
    virtual void plot_dialog() {}
    /// Open the OPTIONS dialog (application settings). Default no-op (headless/tests).
    virtual void options_dialog() {}
    /// DIMSTYLE: the Dimension Style Manager. False when there is none (no window, a
    /// test): the command then asks at the command line.
    [[nodiscard]] virtual bool dimstyle_dialog() { return false; }
    /// PASTECLIP: looks at the system clipboard and gets it ready to paste -- "objects"
    /// (Musa CAD objects, from this window or another), "image", "text", or "" (nothing a
    /// drawing can take; the engine's own clip is then pasted if it has one).
    [[nodiscard]] virtual std::string prepare_paste() { return {}; }
    /// ... and pastes it at `at` (objects by their base; PASTEORIG's `original` keeps their
    /// coordinates). False when there is no window to do it (a script, a test).
    [[nodiscard]] virtual bool paste_at(core::Vec2 at, bool original) {
        (void)at;
        (void)original;
        return false;
    }
    /// MATCHPROP: the current Settings filter (which categories copy). Default all-on.
    [[nodiscard]] virtual core::MatchPropFilter match_filter() const { return {}; }
    /// MATCHPROP: open the modal Settings dialog (persists the filter). No-op headless.
    virtual void match_settings_dialog() {}
    /// MATCHPROP: switch the viewport to the match (paintbrush) cursor while picking
    /// targets; restore the normal cursor when `on` is false. No-op headless.
    virtual void set_match_cursor(bool on) { (void)on; }
    /// The selection settings as system variables -- PICKBOX, PICKFIRST, PICKADD,
    /// PICKAUTO, PICKDRAG, HIGHLIGHT, SELECTIONPREVIEW, SELECTIONCYCLING -- read and
    /// written by name; a setter returns false for a value out of range.
    [[nodiscard]] virtual int selection_setting(const std::string& /*name*/) const { return 0; }
    virtual bool set_selection_setting(const std::string& /*name*/, int /*value*/) { return false; }
    /// Whether the named group is selectable (-GROUP Selectable); unset when there is no such group.
    [[nodiscard]] virtual std::optional<bool> group_selectable(const std::string& /*name*/) const { return std::nullopt; }
    /// Seconds until the next automatic save (SAVETIME); -1 when there is none.
    [[nodiscard]] virtual int autosave_seconds_left() const { return -1; }
    /// QSELECT / FILTER: the Quick Select dialog (`filter` adds FILTER's several
    /// conditions). False when there is no dialog (headless).
    virtual bool quick_select_dialog(bool /*filter*/) { return false; }
    /// PURGE and UNITS as dialogs; false when there is none (the -PURGE / -UNITS
    /// flows run instead).
    virtual bool purge_dialog() { return false; }
    virtual bool units_dialog() { return false; }
    /// QUICKCALC's calculator palette and DWGPROPS' Drawing Properties dialog; false
    /// when there is none (CAL's prompt / a printed summary run instead).
    virtual bool quickcalc_dialog() { return false; }
    virtual bool dwgprops_dialog() { return false; }
};

/// The services a running command uses to interact with the system. Commands
/// never touch the GeometryStore: the only way they affect geometry is by
/// emitting a core::Command via submit(), which the processor forwards to the
/// UI->geometry MPSC queue.
class ICommand; // a command made by name (make_command), defined in command.hpp

class CommandContext {
public:
    virtual ~CommandContext() = default;

    virtual void echo(const std::string& line) = 0;     ///< scrollback message
    /// What may be typed wherever a point is asked for, instead of the point: an object
    /// snap for that one pick (END, MID, CEN, GCEN, NOD, QUA, INT, EXT, INS, PER, TAN,
    /// NEA, APP, PAR, NON) or a point filter (FROM, M2P / MTP, TT, TK). True when `text`
    /// was one: the prompt has changed and the point is still to come.
    virtual bool point_modifier(const std::string& text) {
        (void)text;
        return false;
    }
    virtual void set_prompt(const std::string& prompt) = 0;

    virtual void submit(core::Command command) = 0;     ///< -> geometry queue
    [[nodiscard]] virtual std::uint64_t group_id() const = 0;
    /// Mint a FRESH undo group, so a command can make each step individually undoable
    /// (MATCHPROP: one undo entry per matched target). Default = the current group.
    [[nodiscard]] virtual std::uint64_t new_group() { return group_id(); }
    /// The group the running command started with: a command's own [Undo] passes it to
    /// UndoLastGroupCommand, so it never undoes what came before the command.
    [[nodiscard]] virtual std::uint64_t command_group() const { return group_id(); }
    /// While held, new_group() gives the group the command runs in and no other: an AutoLISP
    /// routine and every command it runs are one undo step. The hold ends with the command.
    virtual void hold_group(bool /*on*/) {}
    /// Whether what commands say and ask (their prompts, their messages) reaches the command
    /// line. A routine turns it off while it runs commands with CMDECHO 0; a message that
    /// refuses what was typed is shown all the same.
    virtual void set_echo(bool /*on*/) {}
    /// A command that goes on by itself (see ICommand::busy) asks to be pumped soon.
    virtual void wake() {}
    /// Asks the drawing engine to take in everything sent to it so far. engine_current() is
    /// true when nothing is outstanding (also where there is no engine to wait for).
    virtual void sync_engine() {}
    [[nodiscard]] virtual bool engine_current() const { return true; }
    /// The last point any command or routine accepted (LASTPOINT); it stays after the command.
    [[nodiscard]] virtual std::optional<core::Vec2> last_point_ever() const { return std::nullopt; }

    [[nodiscard]] virtual std::optional<core::Vec2> last_point() const = 0;
    virtual void set_last_point(core::Vec2 p) = 0;
    virtual void clear_last_point() = 0;

    /// What to draw as a cursor-tracking preview (transient, render-side).
    virtual void set_preview(PreviewSpec spec) = 0;
    virtual void clear_preview() = 0;

    /// Current selection state (published from the geometry side, cached UI-side).
    [[nodiscard]] virtual int selection_count() const = 0;
    /// The kinds among the selected objects, one bit per core::EntityKind (all bits: not
    /// known, ask as if any kind were there).
    [[nodiscard]] virtual std::uint32_t selection_kinds() const { return ~0u; }
    /// The selection's extents, width and height (0, 0: not known).
    [[nodiscard]] virtual core::Vec2 selection_size() const { return {}; }
    [[nodiscard]] bool has_selection() const { return selection_count() > 0; }

    /// World-space pick aperture (pixels / camera scale), for pick-based commands.
    [[nodiscard]] virtual double pick_radius() const = 0;

    /// The kind of entity under the cursor (from the published snapshot, cached
    /// UI-side), or nullopt over empty space. Used by the smart DIM preview.
    [[nodiscard]] virtual std::optional<core::EntityKind> hovered_kind() const { return std::nullopt; }
    /// The object under the cursor is a closed polyline (PEDIT offers Open, else Close).
    [[nodiscard]] virtual bool hovered_closed() const { return false; }
    /// The block of the reference under the cursor (ATTSYNC's Select), or nullopt.
    [[nodiscard]] virtual std::optional<std::string> hovered_block() const { return std::nullopt; }
    /// The selected dimensions' definition points (DIMREASSOCIATE asks for them one by one).
    [[nodiscard]] virtual std::vector<core::SelectedDim> selected_dims() const { return {}; }
    /// The associative array selected on its own (ARRAYEDIT).
    [[nodiscard]] virtual core::SelectedArray selected_array() const { return {}; }

    /// The next answer a ribbon button gave with the command, taken; nothing when there is none.
    [[nodiscard]] virtual std::optional<std::string> next_answer() { return std::nullopt; }
    [[nodiscard]] virtual ViewControl* view() = 0;
    /// The drawing's saved views (VIEW Restore / ?), as last published by the engine.
    [[nodiscard]] virtual std::vector<core::NamedView> named_views() const { return {}; }
    /// The drawing's own hatch patterns (from a DXF, or a .pat file), by name.
    [[nodiscard]] virtual std::vector<std::string> custom_patterns() const { return {}; }
    /// Where .pat files are looked for (AutoCAD's support file search path).
    [[nodiscard]] virtual std::vector<std::string> support_paths() const { return {}; }
    /// The drawing's display units (UNITS), as last published by the engine.
    [[nodiscard]] virtual core::DrawingUnits units() const { return {}; }
    /// The last line or arc drawn (LINE, ARC and PLINE record it): Continue's start.
    [[nodiscard]] virtual std::optional<LastSegment> last_segment() const { return std::nullopt; }
    virtual void set_last_segment(LastSegment /*segment*/) {}
    /// True while Ctrl is held at the pick being fed ("hold Ctrl to switch direction").
    [[nodiscard]] virtual bool ctrl_held() const { return false; }
    /// True while Shift is held at the pick being fed ("shift-select to apply corner").
    [[nodiscard]] virtual bool shift_held() const { return false; }
    /// The live cursor (ortho / polar / snap applied), for direct distance entry.
    [[nodiscard]] virtual std::optional<core::Vec2> cursor_world() const { return std::nullopt; }
    /// True while the input being handled is a click on the canvas, not typed.
    [[nodiscard]] virtual bool input_is_pick() const { return false; }
    /// The drawing's text styles (STYLE table) and the current one, as last published.
    [[nodiscard]] virtual std::vector<core::TextStyle> text_styles() const { return {}; }
    [[nodiscard]] virtual std::uint16_t current_text_style() const { return 0; }
    /// The drawing's dimension styles and the current one (DIMSTYLE), which every new
    /// dimension, leader and GD&T frame is drawn in.
    [[nodiscard]] virtual std::vector<core::DimStyle> dim_styles() const { return {}; }
    [[nodiscard]] virtual std::uint16_t current_dim_style() const { return 0; }
    /// The drawing's table styles and the current one (TABLESTYLE), which TABLE uses.
    [[nodiscard]] virtual std::vector<core::TableStyle> table_styles() const { return {}; }
    [[nodiscard]] virtual std::uint16_t current_table_style() const { return 0; }
    /// MLEADERSTYLE: the multileader styles and the current one (MLEADER draws with it).
    [[nodiscard]] virtual std::vector<core::MLeaderStyle> mleader_styles() const { return {core::MLeaderStyle{}}; }
    [[nodiscard]] virtual std::uint16_t current_mleader_style() const { return 0; }
    /// MLINE's settings: the drawing's multiline styles, CMLSTYLE, CMLJUST and CMLSCALE.
    [[nodiscard]] virtual core::MLineSettings mline_settings() const { return {}; }
    /// The colour, linetype and lineweight new objects take (CECOLOR, CELTYPE, CELWEIGHT),
    /// as last published; COLOR, LINETYPE and LWEIGHT change them.
    [[nodiscard]] virtual core::EntityProps current_props() const { return {}; }
    /// The drawing's block-definition names (INSERT ? and the prompt default).
    /// The Block Editor's block (BPARAMETER, BACTION, BVSTATE).
    [[nodiscard]] virtual core::EditedBlock edited_block() const { return {}; }
    [[nodiscard]] virtual std::vector<std::string> block_names() const { return {}; }       ///< may be null in tests
    /// A block's geometry as segment pairs about its base point, at the size INSERT puts it in
    /// at scale 1 (its units to the drawing's) -- INSERT's preview. Empty when not known.
    [[nodiscard]] virtual std::vector<core::Vec2> block_preview(const std::string& name) const {
        (void)name;
        return {};
    }
    /// The linetypes loaded beyond the built-in four (Linetype kFirstLoadedLinetype + i).
    [[nodiscard]] virtual std::vector<core::LinetypeDef> linetypes() const { return {}; }
    /// The layout names (LAYOUT ?, Set) and the active space (0 = model).
    [[nodiscard]] virtual std::vector<std::string> layout_names() const { return {}; }
    [[nodiscard]] virtual std::uint8_t active_space() const { return 0; }
    /// True while model space is being edited through a viewport (MSPACE).
    [[nodiscard]] virtual bool mspace_active() const { return false; }
    /// A block's attributes (ATTDEFs), in prompt order; INSERT asks for their values.
    [[nodiscard]] virtual std::vector<core::BlockAttDefInfo> block_attdefs(const std::string& /*block*/) const {
        return {};
    }
    /// What PURGE could remove, by name (-PURGE's Verify loop asks per name).
    [[nodiscard]] virtual core::RenderSnapshot::PurgeCandidates purge_candidates() const { return {}; }
    /// LTSCALE, CELTSCALE, PSLTSCALE / MSLTSCALE and PICKSTYLE, as last published.
    [[nodiscard]] virtual double ltscale() const { return 1.0; }
    /// Polar and object snap tracking: POLARANG, POLARADDANG, POLARMODE, POLARDIST.
    [[nodiscard]] virtual TrackingSettings tracking_settings() const { return {}; }
    virtual void set_tracking_settings(const TrackingSettings& settings) { (void)settings; }
    /// SNAPTYPE: 0 the snap grid, 1 PolarSnap (steps of POLARDIST along a polar path).
    [[nodiscard]] virtual int snap_type() const { return 0; }
    virtual void set_snap_type(int type) { (void)type; }
    /// AUTOSNAP's tracking bits: 8 polar tracking, 16 object snap tracking.
    [[nodiscard]] virtual bool polar_tracking() const { return false; }
    [[nodiscard]] virtual bool object_snap_tracking() const { return false; }
    virtual void set_polar_tracking(bool on) { (void)on; }
    virtual void set_object_snap_tracking(bool on) { (void)on; }
    /// ORTHO and SNAP as the command layer has them, and the snap spacing (SNAPUNIT).
    [[nodiscard]] virtual bool ortho_mode() const { return false; }
    virtual void set_ortho_mode(bool on) { (void)on; }
    [[nodiscard]] virtual bool snap_mode() const { return false; }
    virtual void set_snap_mode(bool on) { (void)on; }
    [[nodiscard]] virtual double snap_spacing() const { return 10.0; }
    virtual void set_snap_spacing(double spacing) { (void)spacing; }
    /// SNAP Aspect: the vertical spacing apart from the horizontal one.
    [[nodiscard]] virtual double snap_spacing_y() const { return snap_spacing(); }
    virtual void set_snap_spacing_xy(double x, double y) {
        (void)y;
        set_snap_spacing(x);
    }
    /// PDMODE / PDSIZE and LIMITS as the drawing has them (from its last snapshot).
    [[nodiscard]] virtual std::uint8_t pdmode() const { return 0; }
    [[nodiscard]] virtual double pdsize() const { return 0.0; }
    struct Limits {
        core::Vec2 min{0.0, 0.0};
        core::Vec2 max{420.0, 297.0};
        bool on = false;
    };
    [[nodiscard]] virtual Limits limits() const { return {}; }
    /// The current user coordinate system (UCS): what typed points and angles are in, and what
    /// horizontal is. The world's in a layout.
    [[nodiscard]] virtual core::Ucs ucs() const { return {}; }
    virtual void set_ucs(const core::Ucs& u) { (void)u; }
    [[nodiscard]] virtual std::vector<core::NamedUcs> named_ucs() const { return {}; }
    /// True while the input being handled is a point of the program's own, in world
    /// coordinates: a click, or what a point filter worked out.
    [[nodiscard]] virtual bool input_in_world() const { return input_is_pick(); }
    /// The parameters, the user's and those of dimensional constraints (PARAMETERS).
    [[nodiscard]] virtual std::vector<core::ParameterInfo> parameters() const { return {}; }
    /// The drawing's insertion base point (INSBASE, BASE).
    [[nodiscard]] virtual core::Vec2 insbase() const { return {}; }
    /// The names of the drawing's data links (DATALINK).
    [[nodiscard]] virtual std::vector<std::string> data_link_names() const { return {}; }
    /// GRID's settings (GRIDUNIT, GRIDMAJOR, GRIDDISPLAY), kept here and handed to the view.
    [[nodiscard]] virtual core::GridSettings grid_settings() const { return {}; }
    virtual void set_grid_settings(const core::GridSettings& g) { (void)g; }
    /// A fresh command for `alias` (MULTIPLE runs one again and again); nothing for an
    /// unknown name. (Defined where ICommand is complete.)
    [[nodiscard]] virtual std::unique_ptr<ICommand> make_command(const std::string& alias);
    /// TEMPOVERRIDES: whether the temporary override keys (Shift, Shift + A ...) are read.
    [[nodiscard]] virtual bool temp_overrides() const { return true; }
    virtual void set_temp_overrides(bool on) { (void)on; }
    /// FILLMODE of the drawing in hand.
    [[nodiscard]] virtual bool fillmode() const { return true; }
    /// IMAGEFRAME of the drawing in hand: 0 hidden, 1 shown and plotted, 2 shown only.
    [[nodiscard]] virtual int image_frame() const { return 1; }
    [[nodiscard]] virtual double current_celtscale() const { return 1.0; }
    /// CANNOSCALE and its factor (drawing units for one on paper).
    [[nodiscard]] virtual std::string annotation_scale() const { return "1:1"; }
    [[nodiscard]] virtual double annotation_factor() const { return 1.0; }
    /// What a height on paper is multiplied by here: the factor in model space, 1 on a layout.
    [[nodiscard]] double paper_factor() const { return active_space() == 0 ? annotation_factor() : 1.0; }
    [[nodiscard]] virtual bool psltscale() const { return true; }
    [[nodiscard]] virtual bool msltscale() const { return true; }
    [[nodiscard]] virtual std::uint8_t pickstyle() const { return 1; }
    /// STATUS: the drafting modes the command layer keeps (snap, grid, ortho, polar), as
    /// the lines AutoCAD prints for them.
    [[nodiscard]] virtual std::string status_modes() const { return {}; }
    /// The drawing's summary information, as last published (DWGPROPS without a dialog).
    [[nodiscard]] virtual core::DrawingProps drawing_props() const { return {}; }
};

} // namespace musacad::command
