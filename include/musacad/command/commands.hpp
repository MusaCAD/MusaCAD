// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <optional>
#include <vector>

#include "musacad/command/command.hpp"
#include "musacad/command/sysvars.hpp"
#include "musacad/core/math/arc_construct.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/properties.hpp"

namespace musacad::core {
struct EllipseData; // returned by value from EllipseCommand::shape (defined in the .cpp)
} // namespace musacad::core

namespace musacad::command {

/// The point `text` gives at a point prompt, as every command reads it: a pick, coordinates, a
/// distance along the cursor's direction. Nothing when it is not one, which has been said, or
/// when it was an object snap or a filter for the point that follows.
[[nodiscard]] std::optional<core::Vec2> read_point_input(CommandContext& ctx, const std::string& text);

// Each command is a small state machine. They share no control flow with the
// alias table or the processor.

class LineCommand final : public ICommand {
public:
    std::string name() const override { return "LINE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    std::vector<core::Vec2> points_;
    /// Continuing from an arc: the line leaves tangent to it, so only a length is asked.
    std::optional<double> fixed_dir_;
    bool done_ = false;
    void add_segment(CommandContext& ctx, core::Vec2 to);
    void prompt_next(CommandContext& ctx);
};

class CircleCommand final : public ICommand {
public:
    std::string name() const override { return "CIRCLE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// AutoCAD's methods: centre + radius / [Diameter]; 3P; 2P; Ttr (two objects and a
    /// radius); Tan, Tan, Tan (three objects). The last radius is the next default
    /// (CIRCLERAD).
    enum class State : std::uint8_t {
        Center, Radius, Diameter,
        TwoFirst, TwoSecond,
        ThreeFirst, ThreeSecond, ThreeThird,
        TanFirst, TanSecond, TanRadius,
        TttFirst, TttSecond, TttThird,
    };
    State state_ = State::Center;
    core::Vec2 center_{};
    std::vector<core::Vec2> pts_;
    bool done_ = false;
    void finish(CommandContext& ctx, core::Vec2 center, double radius);
    void prompt_radius(CommandContext& ctx);
};

class PolylineCommand final : public ICommand {
public:
    std::string name() const override { return "PLINE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    /// PLINEWID: the width a new polyline starts with (the last ending width given).
    inline static double s_width_ = 0.0;

private:
    /// Line mode (`[Arc/Close/Halfwidth/Length/Undo/Width]`) and Arc mode (`[Angle/CEnter/
    /// CLose/Direction/Halfwidth/Line/Radius/Second pt/Undo/Width]`) with AutoCAD's
    /// sub-steps; every arc segment is a bulge on the vertex it leaves, tangent to the
    /// previous segment unless a direction, centre, radius or second point says
    /// otherwise. Width / Halfwidth ask for a starting and an ending value: the next
    /// segment tapers between them and the ending one stays in force after it.
    enum class State : std::uint8_t {
        Start, Next, Length,
        ArcNext, ArcAngle, ArcAngleEnd, ArcAngleRadius, ArcAngleChordDir, ArcCenter, ArcCenterEnd,
        ArcCenterAngle, ArcCenterLength, ArcDirection, ArcDirectionEnd, ArcRadius, ArcRadiusEnd,
        ArcRadiusAngle, ArcRadiusChordDir, ArcSecond, ArcSecondEnd,
        WidthStart, WidthEnd,
    };
    State state_ = State::Start;
    State resume_ = State::Next;   ///< the mode the width prompts go back to
    std::vector<core::Vec2> points_;
    std::vector<double> bulges_;   ///< bulges_[i]: the segment points_[i] -> points_[i + 1]
    std::vector<double> tangents_; ///< the heading at the end of each segment
    std::vector<double> widths_;   ///< two per committed segment: its start and end width
    double start_w_ = 0.0;         ///< the width the next segment starts with
    double end_w_ = 0.0;           ///< ... and ends with
    bool half_ = false;            ///< the width prompt in hand asks for half-widths
    void begin_width(CommandContext& ctx, bool half);
    double angle_ = 0.0;
    double radius_ = 0.0;
    double direction_ = 0.0;
    core::Vec2 center_{};
    core::Vec2 second_{};
    bool done_ = false;
    [[nodiscard]] double start_tangent(CommandContext& ctx) const;
    void add_segment(CommandContext& ctx, core::Vec2 end, double bulge, double end_tangent);
    void add_arc(CommandContext& ctx, const std::optional<core::ConstructedArc>& arc);
    void prompt_next(CommandContext& ctx);
    [[nodiscard]] bool can_close() const;
    void refresh_preview(CommandContext& ctx, int arc_mode = 0);
    void finish(CommandContext& ctx, bool closed);
    void undo_segment(CommandContext& ctx);
};

class ArcCommand final : public ICommand {
public:
    std::string name() const override { return "ARC"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// AutoCAD's methods: three points; the Center branch (start, centre, then the end,
    /// an included Angle or a chord Length); the End branch (start, end, then the centre,
    /// an Angle, a tangent Direction or a Radius); the centre first; Continue (Enter at
    /// the first prompt: tangent from the last line or arc). Ctrl at a pick flips the
    /// direction where the prompt says so.
    enum class State : std::uint8_t {
        Start, Second, ThreeEnd,
        AwaitCenter, CenterEnd, CenterAngle, CenterLength,
        AwaitEnd, EndCenter, EndAngle, EndDirection, EndRadius,
        CenterFirst, CenterStart, ContinueEnd,
    };
    State state_ = State::Start;
    core::Vec2 s_{};
    core::Vec2 m_{};
    core::Vec2 c_{};
    core::Vec2 e_{};
    double tangent_ = 0.0;
    bool done_ = false;
    void preview(CommandContext& ctx, int mode);
    void commit(CommandContext& ctx, const std::optional<core::ConstructedArc>& arc);
};

class RectangleCommand final : public ICommand {
public:
    std::string name() const override { return "RECTANG"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    // AwaitCorner is the AutoCAD "Specify other corner or [Area/Dimensions/Rotation]"
    // hub: it accepts the placement pick OR the option keywords. The Dim*/Area*/Rot
    // states gather typed values, exactly like CIRCLE's [Diameter] sub-step.
    enum class State {
        First,
        AwaitCorner,
        DimLen,
        DimWid,
        AreaVal,
        AreaSide,
        AreaSideVal,
        RotVal,
        RotPick1,  ///< [Rotation] > [Pick points]: the first of two points
        RotPick2,
        ChamferD1, ///< [Chamfer] first distance (before the first corner, as in AutoCAD)
        ChamferD2, ///< [Chamfer] second distance
        FilletR,   ///< [Fillet] radius
        LineWidth, ///< [Width]: the polyline width of the rectangle
        Elevation, ///< [Elevation]
        Thickness, ///< [Thickness]
    } state_ = State::First;
    // The line width, elevation and thickness stay in force for later rectangles too.
    inline static double s_line_width_ = 0.0;
    inline static double s_elevation_ = 0.0;
    inline static double s_thickness_ = 0.0;
    double line_width_ = s_line_width_;
    double elevation_ = s_elevation_;
    double thickness_ = s_thickness_;
    [[nodiscard]] std::string first_prompt() const {
        return "Specify first corner point or [Chamfer/Elevation/Fillet/Thickness/Width]: ";
    }
    // Corner treatment. AutoCAD keeps the last chamfer distances / fillet radius as the
    // default for every later rectangle in the session, and setting one clears the
    // other -- both mirrored here through the session-wide statics.
    inline static double s_chamfer_d1_ = 0.0;
    inline static double s_chamfer_d2_ = 0.0;
    inline static double s_fillet_r_ = 0.0;
    // The last length, width, area and rotation: the defaults AutoCAD offers next time
    // (the rotation stays in force for later rectangles, as it does there).
    inline static double s_length_ = 10.0;
    inline static double s_width_ = 10.0;
    inline static double s_area_ = 100.0;
    inline static double s_rotation_ = 0.0;
    core::Vec2 rot_p1_{};
    double chamfer_d1_ = s_chamfer_d1_;
    double chamfer_d2_ = s_chamfer_d2_;
    double fillet_r_ = s_fillet_r_;
    core::Vec2 first_{};
    double length_ = 0.0;   ///< fixed width along X (0 => corner-to-corner, no fixed size)
    double width_ = 0.0;    ///< fixed width along Y
    double rotation_ = s_rotation_; ///< radians, applied about first_
    double area_ = 0.0;
    bool area_by_length_ = true; ///< Area option: user gave Length (else Width)
    bool has_dims_ = false;      ///< fixed (length_, width_) chosen -> quadrant-flip placement
    bool done_ = false;
};

/// AutoCAD's "Select objects:" prompt as a reusable step (issue #46). While it is
/// `active()` the viewport's picks, windows and lassos accumulate on their own; typed
/// answers come through `input()`: a point picks; Window, Crossing, BOX, ALL, Fence,
/// WPolygon, CPolygon, Group, Last, Previous, Add, Remove, Multiple, Undo, AUto and
/// SIngle do what they do in AutoCAD; Enter ends the step (`Done`). The owner then reads
/// `ctx.has_selection()`: nothing selected ends the command quietly, as AutoCAD does.
class SelectObjectsPhase {
public:
    enum class Result { Continue, Done };
    void begin(CommandContext& ctx, std::string prompt = "Select objects: ");
    Result input(CommandContext& ctx, const std::string& text);
    /// The viewport finished a gesture; in SIngle mode that ends the step.
    Result gesture(CommandContext& ctx);
    [[nodiscard]] bool removing() const noexcept { return remove_; }
    [[nodiscard]] bool active() const noexcept { return active_; }

private:
    enum class Sub { Objects, Corner1, Corner2, Fence, Polygon, GroupName };
    void reprompt(CommandContext& ctx);
    Sub sub_ = Sub::Objects;
    bool active_ = false;
    bool crossing_ = false;
    bool box_ = false;
    bool remove_ = false;
    bool single_ = false;
    std::string prompt_;
    core::Vec2 c1_{};
    std::vector<core::Vec2> pts_;
};

/// ERASE: `Select objects:` gathers picks, windows and keywords until Enter, then erases
/// the set (a pre-selection is erased at once); OOPS brings the set back.
class EraseCommand final : public ICommand {
public:
    std::string name() const override { return "ERASE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// REGION, UNION and INTERSECT: `Select objects:`, then the regions. SUBTRACT asks twice: what
/// to subtract from, and what to subtract.
class RegionUiCommand final : public ICommand {
public:
    enum class Tool { Region, Union, Subtract, Intersect };
    explicit RegionUiCommand(Tool tool) : tool_(tool) {}
    std::string name() const override {
        return tool_ == Tool::Region ? "REGION" : tool_ == Tool::Union ? "UNION" : tool_ == Tool::Subtract ? "SUBTRACT" : "INTERSECT";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    Tool tool_;
    bool second_ = false; ///< SUBTRACT: at what is subtracted
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// OOPS: the objects the last ERASE removed come back.
class OopsCommand final : public ICommand {
public:
    std::string name() const override { return "OOPS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

class UndoCommand final : public ICommand {
public:
    std::string name() const override { return "U"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// ZOOM: `Specify corner of window, enter a scale factor (nX or nXP), or [All/Center/Dynamic/
/// Extents/Previous/Scale/Window/Object] <real time>:` -- a window (a first corner typed at
/// once starts one), Center with a magnification or a height, Previous (the views ZOOM
/// and PAN left, newest first), Scale relative (nX) or to the limits (n), All and Extents.
class ZoomCommand final : public ICommand {
public:
    std::string name() const override { return "ZOOM"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    /// The view before a ZOOM or PAN changed it (ZOOM Previous goes back through these).
    static void remember_view(CommandContext& ctx);

private:
    enum class Step : std::uint8_t { Main, WindowFirst, WindowSecond, Center, CenterSize, Scale, Objects };
    void zoom_objects(CommandContext& ctx);
    bool frame_bounds(CommandContext& ctx, core::Vec2 min, core::Vec2 max);
    SelectObjectsPhase select_;

public:
    bool in_selection_phase() const override { return !done_ && step_ == Step::Objects; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    bool apply_scale(CommandContext& ctx, const std::string& u);
    Step step_ = Step::Main;
    core::Vec2 corner_{};
    bool done_ = false;
    static inline std::vector<std::pair<core::Vec2, double>> s_previous_;
};

/// PAN: the view follows a drag (Esc or Enter ends); -PAN: `Specify base point or
/// displacement:`, `Specify second point:` -- the drawing moves by the displacement.
class PanCommand final : public ICommand {
public:
    explicit PanCommand(bool typed) : typed_(typed) {}
    std::string name() const override { return typed_ ? "-PAN" : "PAN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool typed_;
    std::optional<core::Vec2> base_;
    bool done_ = false;
};

// --- Modify commands (operate on the current selection / a pick) ---

class MoveCommand final : public ICommand {
public:
    std::string name() const override { return "MOVE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// `Specify base point or [Displacement] <Displacement>:`, then `Specify second point
    /// or <use first point as displacement>:`; the last displacement is the next default.
    enum class State : std::uint8_t { Select, Base, Second, Displacement };
    State state_ = State::Base;
    inline static core::Vec2 s_displacement_{};
    std::optional<core::Vec2> base_;
    bool done_ = false;

public:
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void begin_base(CommandContext& ctx);
    SelectObjectsPhase select_;
};

class CopyCommand final : public ICommand {
public:
    std::string name() const override { return "COPY"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// `Specify base point or [Displacement/mOde] <Displacement>:`; the first placement
    /// `[Array] <use first point as displacement>`, later ones `[Array/Exit/Undo] <Exit>`
    /// in Multiple mode; Array lays `count` items along the vector (or Fit spreads them to
    /// the point). Every placement is its own undo step. The mode is kept for the session.
    enum class State : std::uint8_t { Select, Base, Displacement, Mode, Second, ArrayCount, ArrayEnd, ArrayFit };
    State state_ = State::Base;
    inline static core::Vec2 s_displacement_{};
    inline static bool s_single_ = false;
    std::optional<core::Vec2> base_;
    int placed_ = 0;
    int array_count_ = 0;
    bool done_ = false;
    void place(CommandContext& ctx, core::Vec2 delta);
    void prompt_second(CommandContext& ctx);
    void begin_base(CommandContext& ctx);
    SelectObjectsPhase select_;

public:
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
};

/// MIRRTEXT: `Enter new value for MIRRTEXT <0>:` -- 0 keeps mirrored text readable
/// (AutoCAD's default), 1 reflects it.
class MirrtextCommand final : public ICommand {
public:
    std::string name() const override { return "MIRRTEXT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    inline static bool s_value_ = false; ///< the session's MIRRTEXT

private:
    bool done_ = false;
};

class MirrorCommand final : public ICommand {
public:
    std::string name() const override { return "MIRROR"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Select, First, Second, Ask } state_ = State::First;
    core::Vec2 p1_{};
    core::Vec2 p2_{};
    bool done_ = false;
    SelectObjectsPhase select_;

public:
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
};

class OffsetCommand final : public ICommand {
public:
    std::string name() const override { return "OFFSET"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    /// OFFSETGAPTYPE: what joins a polyline's straight segments where the offset has
    /// parted them -- 0 carried on to their crossing, 1 an arc, 2 a bevel.
    inline static int s_gap_type_ = 0;
    /// OFFSETDIST: the distance OFFSET offers (0 here, a negative value for the variable:
    /// Through).
    static double& offsetdist() noexcept { return s_distance_; }

private:
    /// AutoCAD's flow: `Specify offset distance or [Through/Erase/Layer] <last>:` (a value,
    /// two points, or Through), `Select object to offset or [Exit/Undo] <Exit>:`, `Specify
    /// point on side to offset or [Exit/Multiple/Undo] <Exit>:`. The distance (or Through),
    /// Erase and Layer settings are kept for the session (OFFSETDIST).
    enum class State : std::uint8_t { Distance, Second, Erase, Layer, Object, Side, Multiple };
    State state_ = State::Distance;
    inline static double s_distance_ = 0.0; ///< 0 = Through
    inline static bool s_erase_ = false;
    inline static bool s_layer_current_ = false;
    core::Vec2 first_{};
    core::Vec2 object_pick_{};
    int placed_ = 0;
    bool from_last_multiple_ = false; ///< in [Multiple], the next offset steps from the last
    bool done_ = false;
    void prompt_distance(CommandContext& ctx);
    void prompt_object(CommandContext& ctx);
    void prompt_side(CommandContext& ctx);
    void place(CommandContext& ctx, core::Vec2 side, bool from_last);
    /// The offset a click would make follows the cursor at the side prompt.
    void show_preview(CommandContext& ctx, bool from_last);
    void end_preview(CommandContext& ctx);
    bool previewing_ = false;
};

/// OFFSETGAPTYPE: `Enter new value for OFFSETGAPTYPE <0>:` (0, 1 or 2).
class OffsetGapTypeCommand final : public ICommand {
public:
    std::string name() const override { return "OFFSETGAPTYPE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

// JOIN: pick a source object, then pick lines/arcs/open polylines that share endpoints
// with it; commits a single polyline (closed if the chain loops). Pick-based like OFFSET.
class JoinCommand final : public ICommand {
public:
    std::string name() const override { return "JOIN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    /// `Select source object or multiple objects to join at once:` (a pick: the source),
    /// then `Select objects to join:` with picks and windows -- for an arc or elliptical
    /// arc source `[cLose]` makes it whole.
    enum class State { Source, Targets } state_ = State::Source;
    core::Vec2 source_{};
    bool closable_ = false;
    SelectObjectsPhase select_;
    bool done_ = false;
};

// MATCHPROP / MA: pick a source object, then pick destination object(s) or [Settings].
// Each destination immediately adopts the source's matched properties (universal always;
// family-scoped only within a shared family). A paintbrush cursor is shown while picking
// targets, and each matched target is its own undo entry. Pick-based like JOIN.
class MatchPropCommand final : public ICommand {
public:
    std::string name() const override { return "MATCHPROP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Source, Targets } state_ = State::Source;
    bool done_ = false;
    void begin_targets(CommandContext& ctx);

public:
    /// Destinations are a "Select objects:" step: a pick, a window or a crossing applies
    /// the source's properties to what it catches, as one undo step each.
    bool in_selection_phase() const override { return !done_ && state_ == State::Targets; }
    void selection_gesture(CommandContext& ctx) override;
};

// HATCH / H: fill closed boundaries with a pattern, a solid fill or a gradient. Noun-verb:
// with closed objects selected, hatches them at once (hatches alone selected are let go);
// otherwise it asks for internal points. The engine finds the boundary loops (UI never
// touches the store).
/// HATCH: `Pick internal point or [Select objects/Undo/seTtings]:` -- picks fill regions,
/// Select objects fills closed boundaries, Undo takes the last pick back, seTtings asks the
/// pattern (`Enter a pattern name or [?/Solid/User defined/Gradient] <ANSI31>:`), its scale
/// and angle. -HATCH: `Specify internal point or [Properties/Select objects/...]:`. The
/// pattern, scale and angle are remembered (HPNAME, HPSCALE, HPANG).
class HatchCommand final : public ICommand {
public:
    explicit HatchCommand(bool typed = false, bool gradient = false) : typed_(typed), gradient_(gradient) {}
    std::string name() const override { return gradient_ ? "GRADIENT" : typed_ ? "-HATCH" : "HATCH"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override {
        return !done_ && (mode_ == Mode::Select || mode_ == Mode::AdvBoundarySelect) && select_.active();
    }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Mode { PickPoint, Pattern, Scale, Angle, GradientName, GradientColor, GradientAngle, Select, UserAngle, UserSpacing, UserDouble,
                      Origin, OriginPoint, OriginCorner, HatchColor, HatchLayer, Advanced, AdvBoundarySet,
                      AdvBoundarySelect, AdvRetain, AdvIsland, AdvRayCast, AdvRayAngle, AdvStyle, AdvAssoc, AdvGap,
                      AdvSeparate, DrawRetain, DrawStart, DrawNext, DrawLength, DrawNewBoundary, RemoveBoundaries };
    [[nodiscard]] core::HatchExtras extras() const; ///< -HATCH's Origin, LAyer, COlor and Advanced
    void main_prompt(CommandContext& ctx);
    void advanced_prompt(CommandContext& ctx);
    void advanced_input(CommandContext& ctx, const std::string& t, const std::string& up);
    /// draW boundary: the points of the boundary being drawn, then the next or <Accept>.
    void draw_input(CommandContext& ctx, const std::string& text, const std::string& t, const std::string& up);
    void draw_next_prompt(CommandContext& ctx);
    std::vector<core::Vec2> draw_pts_;
    std::vector<std::vector<core::Vec2>> drawn_;
    std::vector<std::uint64_t> removals_; ///< remove Boundaries: each removal's undo group
    static inline bool draw_retain_ = false; // Retain polyline boundary
    void fill_selection(CommandContext& ctx);
    bool typed_;
    bool gradient_; ///< GRADIENT: HATCH with the gradient fill
    bool done_ = false;
    int picks_ = 0;
    bool picked_area_ = false;      ///< an area picked in this command (the next one joins its hatch)
    std::uint8_t boundary_set_ = 0; ///< HatchExtras::boundary_set for the next pick
    Mode mode_ = Mode::PickPoint;
    SelectObjectsPhase select_;
    static inline std::string pattern_ = "ANSI31"; // HPNAME: SOLID, GRADIENT or a line pattern
    static inline double scale_ = 1.0;             // HPSCALE
    static inline double angle_ = 0.0;             // HPANG, radians (also the gradient's direction)
    static inline core::Rgb color2_{255, 255, 255}; // GRADIENT: the second colour
    static inline std::string gradient_shape_ = "GR_LINEAR"; // the gradient's shape (#41)
    /// The pick preview while the command waits at its pick prompt, none at the others.
    void hover_preview(CommandContext& ctx) const;
    static inline std::optional<core::Vec2> origin_;    // HPORIGIN when set
    static inline std::uint8_t origin_corner_ = 0;      // Default to boundary extents
    static inline std::string layer_;                   // HPLAYER ("": the current layer)
    static inline std::optional<core::Rgb> color_;      // HPCOLOR (unset: ByLayer)
    static inline std::uint8_t island_style_ = 0;       // HPISLANDDETECTION: 0 Normal, 1 Outer, 2 Ignore
    static inline bool island_detect_ = true;           // HPISLANDDETECTIONMODE
    static inline std::string ray_cast_ = "Nearest";    // Island detection No: the ray casting
    static inline bool retain_ = false;                 // Retain boundary
    static inline double gap_tol_ = 0.0;                // HPGAPTOL
    bool free_text() const override { return mode_ == Mode::HatchLayer; }
};

/// WIPEOUT: a mask polygon (a hatch with the WIPEOUT pattern) from picked points, or
/// [Polyline] from a closed polyline; [Frames] toggles WIPEOUTFRAME.
class WipeoutCommand final : public ICommand {
public:
    std::string name() const override { return "WIPEOUT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { First, Next, Frames, PolyPick, PolyErase } state_ = State::First;
    std::vector<core::Vec2> pts_;
    core::Vec2 poly_pick_{};
    bool done_ = false;
};

/// FIELD: place a text whose content is a field code (%<Date>%, %<Time>%, %<Filename>%,
/// %<Login>%), expanded at layout time and refreshed on every regen.
class FieldCommand final : public ICommand {
public:
    std::string name() const override { return "FIELD"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Name, Object, Point, Height, Rotation } state_ = State::Name;
    std::string code_;
    core::Vec2 pos_{};
    double height_ = 2.5;
    bool done_ = false;
};

/// TOLERANCE / TOL -- a GD&T feature control frame. Command-line Q&A: the cells are
/// typed one at a time (the characteristic first), Enter on an empty line finishes the
/// list, then a pick places the frame. The ribbon button opens the Ph11 ParameterDialog
/// instead, which is the case the "dialogs when a dialog genuinely fits" rule
/// contemplates -- an FCF is genuinely multi-parameter. Both end at AddFcfCommand.
class ToleranceCommand final : public ICommand {
public:
    std::string name() const override { return "TOLERANCE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Mode { Cells, Place };
    void prompt_cell(CommandContext& ctx);
    bool done_ = false;
    Mode mode_ = Mode::Cells;
    std::vector<std::string> cells_;
};

/// DATUM / DIMDATUM -- a datum feature symbol: the letter, the point on the feature,
/// then the box placement.
class DatumCommand final : public ICommand {
public:
    std::string name() const override { return "DATUM"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Mode { Letter, Tip, Place };
    bool done_ = false;
    Mode mode_ = Mode::Letter;
    std::string letter_ = "A";
    core::Vec2 tip_{};
};

/// TABLE / TB -- insert a table (issue #22). Command-line Q&A: rows, columns, column
/// width, row height, then a placement pick. Cells start empty; they are filled by
/// editing, which keeps the command a placement tool rather than a data-entry form.
/// STRETCH / S -- move the vertices inside a crossing window (issue #24). AutoCAD insists
/// on a crossing window for this command, so the command asks for one rather than
/// consuming the current selection: "which points move" is the window's job, and a
/// pre-existing selection cannot express it.
/// Inquiry commands (issue #30). DIST and ID answer from the picked points alone, so
/// they never reach the store; AREA and LIST submit a query the geometry thread resolves
/// and reports through the status channel.
/// DIMCONTINUE (DCO) / DIMBASELINE (DBA) -- issue #28. Each pick adds another dimension
/// chained from the previous one, so the command loops until Esc/Enter, which is how a
/// row of holes actually gets dimensioned.
/// DIMCONTINUE / DIMBASELINE (#57): `Specify a second extension line origin or
/// [Select/Undo] <Select>:` (DIMBASELINE adds Offset), one dimension after another from the
/// last one drawn -- linear, aligned, angular or ordinate; Enter (or Select) asks which
/// dimension to go on from, and Enter there ends.
class ChainDimCommand final : public ICommand {
public:
    explicit ChainDimCommand(bool baseline) : baseline_(baseline) {}
    std::string name() const override { return baseline_ ? "DIMBASELINE" : "DIMCONTINUE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State : std::uint8_t { Origin, Select, Offset };
    void prompt(CommandContext& ctx);
    bool baseline_ = false;
    State state_ = State::Origin;
    double spacing_ = 0.0; ///< Offset (0 = the style's, 1.5 text heights)
    bool done_ = false;
};

/// DIMLAYER: `Enter new value for DIMLAYER, or . for use current <...>:` -- the layer new
/// dimensions go on.
class DimLayerCommand final : public ICommand {
public:
    std::string name() const override { return "DIMLAYER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// DIMEDIT: Home, New, Rotate or Oblique, then `Select objects:` (a pre-selection is
/// edited at once).
class DimEditTextCommand final : public ICommand {
public:
    std::string name() const override { return "DIMEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Text; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State : std::uint8_t { Type, Text, Angle, Select };
    void to_select(CommandContext& ctx);
    void finish(CommandContext& ctx);
    State state_ = State::Type;
    core::DimEditCommand edit_{};
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// DIMTEDIT: a dimension, then where its text goes, or Left / Right / Center / Home /
/// Angle.
class DimTextEditCommand final : public ICommand {
public:
    std::string name() const override { return "DIMTEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State : std::uint8_t { Pick, Where, Angle };
    void submit(CommandContext& ctx, core::DimEditCommand::Op op);
    State state_ = State::Pick;
    core::Vec2 pick_{};
    double radius_ = 0.0;
    bool done_ = false;
};

/// DIMSPACE: a base dimension, the dimensions to space from it, then the spacing --
/// Auto (twice the text height), a distance, or 0 to line them up with the base.
class DimSpaceCommand final : public ICommand {
public:
    std::string name() const override { return "DIMSPACE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State : std::uint8_t { Base, Select, Value };
    State state_ = State::Base;
    core::Vec2 base_{};
    double radius_ = 0.0;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// QDIM: `Select geometry to dimension:`, then `Specify dimension line position, or
/// [Continuous/Staggered/Baseline/Ordinate/Radius/Diameter/datumPoint/Edit/seTtings]
/// <Continuous>:` -- datumPoint the point Baseline starts at and Ordinate measures from, Edit
/// the dimension points taken out or put in, seTtings Endpoint or Intersection first. The kind
/// and the priority are remembered for the session.
class QuickDimUiCommand final : public ICommand {
public:
    std::string name() const override { return "QDIM"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void position_prompt(CommandContext& ctx);
    static inline core::QuickDimCommand::Mode s_mode_ = core::QuickDimCommand::Mode::Continuous;
    static inline bool s_intersection_ = false; ///< seTtings: Intersection (or Endpoint) priority
    enum class Step : std::uint8_t { Position, Datum, EditRemove, EditAdd, Settings };
    Step step_ = Step::Position;
    std::optional<core::Vec2> datum_;
    std::vector<core::Vec2> removed_;
    std::vector<core::Vec2> added_;
    bool positioning_ = false;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// DIMCENTER: a centre mark on the arc or circle picked; Lines adds centre lines.
class DimCenterCommand final : public ICommand {
public:
    std::string name() const override { return "DIMCENTER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    static inline bool s_lines_ = false;
    bool done_ = false;
};

/// DIMOVERRIDE: dimension variables and their values (or Clear overrides), then
/// `Select objects:` -- the dimensions take them as their own.
class DimOverrideCommand final : public ICommand {
public:
    std::string name() const override { return "DIMOVERRIDE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State : std::uint8_t { Name, Value, Select };
    void prompt(CommandContext& ctx);
    void to_select(CommandContext& ctx);
    void finish(CommandContext& ctx);
    State state_ = State::Name;
    std::string var_;
    core::SetDimOverrideCommand set_{};
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// REVERSE: `Select objects:`, then the lines, polylines and splines run the other way.
/// OVERKILL: `Select objects:`, then its settings, then duplicates go and overlapping
/// collinear lines become one.
class SelectThenCommand final : public ICommand {
public:
    enum class Tool : std::uint8_t { Reverse, Overkill };
    explicit SelectThenCommand(Tool t) : tool_(t) {}
    std::string name() const override { return tool_ == Tool::Reverse ? "REVERSE" : "OVERKILL"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State : std::uint8_t { Select, Option, Tolerance };
    void selected(CommandContext& ctx);
    void option_prompt(CommandContext& ctx);
    Tool tool_;
    State state_ = State::Select;
    static inline core::OverkillCommand s_overkill_{};
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// COPYTOLAYER: the objects, the destination layer (an object on it, or Name), then a
/// base point and second point (or Displacement) the copies move by.
/// LAYMCH: the objects, then an object on the destination layer (or Name).
class LayerCopyCommand final : public ICommand {
public:
    explicit LayerCopyCommand(bool copy) : copy_(copy) {}
    std::string name() const override { return copy_ ? "COPYTOLAYER" : "LAYMCH"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State : std::uint8_t { Select, Layer, Name, Base, Second, Displacement };
    void to_layer(CommandContext& ctx);
    void to_base(CommandContext& ctx);
    void finish(CommandContext& ctx, core::Vec2 offset);
    bool copy_;
    State state_ = State::Select;
    core::CopyToLayerCommand c_{};
    core::Vec2 base_{};
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// CHPROP: the objects, then `Enter property to change [Color/LAyer/LType/ltScale/LWeight]:`
/// as often as you like; Enter makes the changes, one undo step.
class ChPropCommand final : public ICommand {
public:
    std::string name() const override { return "CHPROP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State : std::uint8_t { Select, Property, Color, TrueColor, Layer, Linetype, Ltscale, Lineweight };
    void property_prompt(CommandContext& ctx);
    void finish(CommandContext& ctx);
    void set_by_block(std::uint8_t bit, bool on) {
        c_.by_block = static_cast<std::uint8_t>(on ? (c_.by_block | bit) : (c_.by_block & ~bit));
    }
    State state_ = State::Select;
    core::ChangePropsCommand c_{};
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// BLEND: `Select first object or [CONtinuity]:`, `Select second object:` -- a spline
/// between the two ends picked.
class BlendCurvesCommand final : public ICommand {
public:
    std::string name() const override { return "BLEND"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State : std::uint8_t { First, Continuity, Second };
    void first_prompt(CommandContext& ctx);
    static inline bool s_smooth_ = false;
    State state_ = State::First;
    core::Vec2 first_{};
    double radius_ = 0.0;
    bool done_ = false;
};

/// REDO (one undone step back) and MREDO (`Enter number of actions or [All/Last]:`).
class RedoStepsCommand final : public ICommand {
public:
    explicit RedoStepsCommand(bool many) : many_(many) {}
    std::string name() const override { return many_ ? "MREDO" : "REDO"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool many_;
    bool done_ = false;
};

/// TRACE: a width, then point after point -- a wide polyline of straight segments.
/// SOLID: points in threes and fours -- filled triangles and quadrilaterals, the third
/// and fourth points of one the first and second of the next.
class TraceSolidCommand final : public ICommand {
public:
    explicit TraceSolidCommand(bool solid) : solid_(solid) {}
    std::string name() const override { return solid_ ? "SOLID" : "TRACE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    void prompt(CommandContext& ctx);
    void finish_trace(CommandContext& ctx);
    static inline double s_width_ = 1.0; ///< TRACEWID
    bool solid_;
    bool width_asked_ = false;
    std::vector<core::Vec2> pts_;
    bool done_ = false;
};

/// CENTERMARK: a centre mark with centre lines on each circle or arc picked, until Enter.
/// CENTERLINE: two lines, then the centre line between them.
/// BOUNDARY: `Pick internal point:` until Enter -- closed polylines round each area.
class CenterBoundaryCommand final : public ICommand {
public:
    enum class Tool : std::uint8_t { CenterMark, CenterLine, Boundary };
    explicit CenterBoundaryCommand(Tool t) : tool_(t) {}
    std::string name() const override {
        return tool_ == Tool::CenterMark ? "CENTERMARK" : tool_ == Tool::CenterLine ? "CENTERLINE" : "BOUNDARY";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    Tool tool_;
    std::optional<core::Vec2> first_;
    double radius_ = 0.0;
    int made_ = 0;
    bool type_ = false;   ///< BOUNDARY asks for the type of object
    bool region_ = false; ///< BOUNDARY makes regions
    bool done_ = false;
};

/// CENTERDISASSOCIATE, CENTERREASSOCIATE and CENTERRESET.
class CenterObjectUiCommand final : public ICommand {
public:
    explicit CenterObjectUiCommand(core::CenterObjectCommand::Op op) : op_(op) {}
    std::string name() const override {
        using Op = core::CenterObjectCommand::Op;
        return op_ == Op::Disassociate ? "CENTERDISASSOCIATE" : op_ == Op::Reset ? "CENTERRESET" : "CENTERREASSOCIATE";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    core::CenterObjectCommand::Op op_;
    SelectObjectsPhase select_;
    std::vector<core::Vec2> picks_;
    bool done_ = false;
};

/// LAYER (LA): the Layer Properties Manager; -LAYER (and LAYER without a window):
/// `Enter an option [?/Make/Set/New/Rename/ON/OFF/Color/Ltype/LWeight/Plot/Freeze/Thaw/
/// LOck/Unlock/Description]:` again and again until Enter.
class LayerCommand final : public ICommand {
public:
    explicit LayerCommand(bool dialog) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "LAYER" : "-LAYER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    /// A description is typed with its spaces.
    bool free_text() const override {
        return state_ == State::Value && edit_.op == core::LayerEditCommand::Op::Description;
    }

private:
    enum class State : std::uint8_t { Option, Names, Value, RenameTo, SetPick };
    void option_prompt(CommandContext& ctx);
    void names_prompt(CommandContext& ctx);
    bool dialog_;
    State state_ = State::Option;
    core::LayerEditCommand edit_{};
    std::string value_text_;
    bool done_ = false;
};

/// ORTHO `Enter mode [ON/OFF]`, SNAP `Specify snap spacing or [ON/OFF]` and GRID
/// `[ON/OFF]`: the status-bar modes at the command line.
class DraftModeCommand final : public ICommand {
public:
    enum class Mode : std::uint8_t { Ortho, Snap, Grid };
    explicit DraftModeCommand(Mode m) : mode_(m) {}
    std::string name() const override {
        return mode_ == Mode::Ortho ? "ORTHO" : mode_ == Mode::Snap ? "SNAP" : "GRID";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t {
        Main, AspectX, AspectY, Type, Style, Legacy, Major, Adaptive, Subdivide, Limits, Follow, IsoSpacing
    };
    void main_prompt(CommandContext& ctx);
    /// GRID: the setting changed, and the grid on (a spacing or an option turns it on).
    void grid_set(CommandContext& ctx, const core::GridSettings& g);
    Mode mode_;
    Step step_ = Step::Main;
    double x_ = 0.0;
    bool done_ = false;
};

/// DIST: two points, or `[Multiple points]` with a running total; AutoCAD's full readout.
class DistCommand final : public ICommand {
public:
    std::string name() const override { return "DIST"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { First, Second, MultiFirst, MultiNext };
    void prompt_next(CommandContext& ctx);
    State state_ = State::First;
    bool done_ = false;
    core::Vec2 first_{};
    std::vector<core::Vec2> pts_;
    double total_ = 0.0;
};

class IdCommand final : public ICommand {
public:
    std::string name() const override { return "ID"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// AREA (issue #63): `Specify first corner point or [Object/Add area/Subtract area]
/// <Object>:`, points with `[Arc/Length/Undo]` then `[Arc/Length/Undo/Total] <Total>:`,
/// Add and Subtract modes with a running total (kept by the engine), and Object. The
/// arc sub-mode draws a tangent arc to the endpoint, or one through a Second pt.
/// MEASUREGEOM's ARea and Volume run the same flow (`set_volume` asks a height).
class AreaCommand final : public ICommand {
public:
    std::string name() const override { return "AREA"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    void set_volume(bool on) { volume_ = on; }

private:
    enum class State { First, Object, Next, ArcEnd, ArcSecond, ArcSecondEnd, Length, Height };
    void prompt_first(CommandContext& ctx);
    void prompt_next(CommandContext& ctx);
    void add_point(CommandContext& ctx, core::Vec2 p);
    void add_arc(CommandContext& ctx, const core::ConstructedArc& arc);
    void undo_segment(CommandContext& ctx);
    void finish_points(CommandContext& ctx);
    void submit(CommandContext& ctx, core::AreaQueryCommand q);
    void refresh_preview(CommandContext& ctx);
    State state_ = State::First;
    std::int8_t mode_ = 0;      ///< 0 one value, 1 Add, -1 Subtract
    bool first_total_ = true;   ///< the first Add / Subtract starts the total at zero
    std::vector<core::Vec2> pts_;
    std::vector<std::size_t> marks_; ///< pts_ size before each segment (Undo)
    core::Vec2 arc_second_{};
    double last_dir_ = 0.0;
    bool have_dir_ = false;
    bool volume_ = false;
    core::AreaQueryCommand pending_{}; ///< the query awaiting a height (Volume)
    bool done_ = false;
};

/// LIST: `Select objects:` then AutoCAD's block per object (kind, layer, space, handle,
/// colour, linetype, lineweight, the geometry, area and perimeter).
class ListCommand final : public ICommand {
public:
    std::string name() const override { return "LIST"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// MEASUREGEOM (MEA): `[Distance/Radius/Angle/ARea/Volume/Quick/Mode]`, repeating until
/// eXit. Quick mode measures the object clicked (length, radius and angle, area).
class MeasureGeomCommand final : public ICommand {
public:
    std::string name() const override { return "MEASUREGEOM"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Option, DistFirst, DistSecond, Radius, AngleFirst, AngleSecond, AngleCircleSecond, AngleVertex, AngleVertexFirst, AngleVertexSecond, Quick, Mode, Area };
    void prompt_option(CommandContext& ctx);
    State state_ = State::Option;
    bool measured_ = false; ///< after the first measurement the default is eXit
    bool quick_ = false;    ///< Mode: Quick (the default in AutoCAD 2020+) or Standard
    core::Vec2 first_{};
    core::Vec2 second_{};
    std::unique_ptr<AreaCommand> area_;
    bool done_ = false;
};

/// MASSPROP: the area properties (area, perimeter, bounding box, centroid, moments,
/// radii of gyration, principal moments) of the selected closed shapes.
class MassPropCommand final : public ICommand {
public:
    std::string name() const override { return "MASSPROP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// TIME: the drawing's times, then `[Display/ON/OFF/Reset]` for the elapsed timer.
class TimeCommand final : public ICommand {
public:
    std::string name() const override { return "TIME"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// STATUS: the drawing's counts, extents, modes and current settings.
class StatusCommand final : public ICommand {
public:
    std::string name() const override { return "STATUS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// CAL: one expression at the command line (see calc.hpp); QUICKCALC opens the
/// calculator palette, or falls back to the same prompt.
class CalCommand final : public ICommand {
public:
    explicit CalCommand(bool palette) : palette_(palette) {}
    std::string name() const override { return palette_ ? "QUICKCALC" : "CAL"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return true; } // the expression may have spaces

private:
    bool palette_;
    bool done_ = false;
};

/// DWGPROPS: the Drawing Properties dialog (General, Summary, Statistics, Custom), or
/// the summary printed where there is no dialog.
class DwgPropsCommand final : public ICommand {
public:
    std::string name() const override { return "DWGPROPS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// STRETCH (AutoCAD S), prompt for prompt:
///
///   Select objects to stretch by crossing-window or crossing-polygon...
///   Select objects:                                   -- Enter / right-click ends it
///   Specify base point or [Displacement] <Displacement>:
///   Specify second point or <use first point as displacement>:
///
/// Objects already selected when the command starts skip the first prompt (noun-verb).
/// During the second-point step the whole selection is previewed stretched under the
/// cursor, live, honouring ortho. Which vertices move is AutoCAD's rule, decided by the
/// engine from the crossing windows that built the selection.
class StretchCommand final : public ICommand {
public:
    std::string name() const override { return "STRETCH"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return mode_ == Mode::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Mode { Select, Base, Displacement, Second };
    void begin_base(CommandContext& ctx);
    void after_select(CommandContext& ctx);
    void finish(CommandContext& ctx, core::Vec2 delta);

    bool done_ = false;
    Mode mode_ = Mode::Select;
    SelectObjectsPhase select_; ///< Crossing and CPolygon among its answers
    core::Vec2 base_{};
    inline static core::Vec2 s_displacement_{}; ///< the last one, Enter's at Displacement
};

/// TABLE (TB) opens the Insert Table window where there is one, then asks `Specify
/// insertion point:`; -TABLE, and TABLE without a window, ask everything on the command line.
class TableCommand final : public ICommand {
public:
    explicit TableCommand(bool dialog = false) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "TABLE" : "-TABLE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Mode { Cols, Rows, Place, ColWidth, RowHeight, Style, DialogPlace, AutoFirst, AutoSecond };
    bool auto_cols_ = false; ///< [Auto] at the columns prompt (else at the data rows one)
    bool window_cols_ = false; ///< the Insert Table window's Specify window: the columns' width from it
    core::Vec2 auto_corner_{};
    void place_prompt(CommandContext& ctx);
    void outline(CommandContext& ctx) const; ///< the table's grid carried at the cursor
    bool dialog_;
    bool title_ = true;
    bool header_ = true;
    std::string link_; ///< the Insert Table window's data link, if one was chosen
    bool done_ = false;
    Mode mode_ = Mode::Cols;
    int rows_ = 1; ///< data rows; a title and a header row come with them
    int cols_ = 5;
    double col_w_ = 63.5;
    int row_lines_ = 1;
    std::uint16_t style_ = 0; ///< the table style: the current one unless Style chose another
    static constexpr double kLine = 9.0; ///< one line of the Standard table style's text, with its margins
};

/// TABLEEDIT: `Pick a table cell:` -- the cell's text editor, as a double-click opens it;
/// without a window, `Enter new text:`.
/// TABLEEXPORT: `Select a table:`, then the file -- the table's cells written as CSV.
class TableExportUiCommand final : public ICommand {
public:
    std::string name() const override { return "TABLEEXPORT"; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Select a table: "); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool free_text() const override { return pick_.has_value(); } // the file name

private:
    std::optional<core::Vec2> pick_;
    bool done_ = false;
};

class TableEditCommand final : public ICommand {
public:
    std::string name() const override { return "TABLEEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return picked_; } // the new text may have spaces

private:
    bool picked_ = false;
    core::Vec2 at_{};
    double radius_ = 0.0;
    bool done_ = false;
};

/// TABLESTYLE (TS): the Table Style window where there is one -- the styles, Set Current,
/// New, Modify and Delete; otherwise `Enter table style name to make current or [?]
/// <current>:`.
class TableStyleUiCommand final : public ICommand {
public:
    std::string name() const override { return "TABLESTYLE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// TRIM / EXTEND as AutoCAD has them. Quick mode (TRIMEXTENDMODE 1) takes every object as
/// a cutting edge: a pick trims the object there between its nearest crossings, a press
/// and drag on empty space draws a freehand path and two clicks a fence that trim all they
/// cross, and what has nothing to trim it to is deleted. Standard mode asks for the cutting
/// edges first (Enter: every object) and offers Fence, Crossing and Edge (an edge counted
/// along its extension, EDGEMODE). Shift-select swaps trim and extend; cuTting edges
/// (Boundary edges), Crossing, mOde, Project, eRase and Undo. Every pick, path or erase is
/// one undo step.
class TrimCommand final : public ICommand {
public:
    explicit TrimCommand(bool extend = false) : extend_(extend) {}
    std::string name() const override { return extend_ ? "EXTEND" : "TRIM"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool wants_freehand() const override { return !done_ && state_ == State::Objects; }
    void freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) override;
    bool in_selection_phase() const override {
        return !done_ && (state_ == State::Edges || state_ == State::Erase) && select_.active();
    }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

    inline static int s_mode_ = 1;     ///< TRIMEXTENDMODE: 1 Quick, 0 Standard
    inline static int s_edgemode_ = 0; ///< EDGEMODE: 1 an edge counts along its extension
    inline static int s_projmode_ = 1; ///< PROJMODE: 0 None, 1 UCS, 2 View (2D: kept, no effect)

private:
    enum class State : std::uint8_t { Edges, Objects, Fence, Corner, Mode, Project, Edge, Erase };
    void prompt(CommandContext& ctx);
    void begin_edges(CommandContext& ctx);
    void end_edges(CommandContext& ctx);
    void end_erase(CommandContext& ctx);
    void finish(CommandContext& ctx);
    void path(CommandContext& ctx, std::vector<core::Vec2> points, bool extend, bool window = false);
    void step(CommandContext& ctx); ///< a new undo step after the first
    State state_ = State::Objects;
    bool extend_ = false;
    bool done_ = false;
    int picks_ = 0;
    std::vector<core::Vec2> fence_; ///< a fence being drawn
    bool fence_open_ = false;       ///< typed Fence: points until Enter (else two picks)
    std::optional<core::Vec2> corner_; ///< Crossing's first corner
    SelectObjectsPhase select_;
};

/// BREAKLINE (Express Tools): `Specify first point for breakline or [Block/Size/Extension]:`,
/// the second point and `Specify location for break symbol <Midpoint>:` -- one polyline
/// along the two points, past each by the extension, with a zigzag break at the location.
class BreaklineCommand final : public ICommand {
public:
    std::string name() const override { return "BREAKLINE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { First, Second, Location, Size, Extension };
    void first_prompt(CommandContext& ctx);
    void make(CommandContext& ctx, core::Vec2 at);
    Step step_ = Step::First;
    core::Vec2 p1_{};
    core::Vec2 p2_{};
    bool done_ = false;
    static inline double s_size_ = 1.0;
    static inline double s_extension_ = 1.25;
};

/// FIND: the Find and Replace window; without one, `Enter the text to find:`, `Enter the
/// replacement text, or Enter to find only:`, `Match case [Yes/No] <No>:`, `Find whole words
/// only [Yes/No] <No>:` and, with objects selected, `Find where [Selection/Entire drawing]`.
class FindCommand final : public ICommand {
public:
    std::string name() const override { return "FIND"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return step_ == Step::What || step_ == Step::With; }

private:
    enum class Step : std::uint8_t { What, With, Case, Whole, Where };
    void submit(CommandContext& ctx);
    Step step_ = Step::What;
    core::FindTextCommand find_{};
    bool done_ = false;
};

/// TCASE (Express Tools): `Enter case [Sentence/Lower/Upper/Title/tOggle] <Upper>:` for the
/// selected text.
class TextCaseCommand final : public ICommand {
public:
    std::string name() const override { return "TCASE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && selecting_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void after_selection(CommandContext& ctx);
    bool selecting_ = false;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// A hot grip -- a grip clicked rather than dragged: `** STRETCH ** Specify stretch point or
/// [Base point/Copy/Undo/eXit]:`; Enter or Space cycles STRETCH, MOVE, ROTATE, SCALE and
/// MIRROR, each about the grip (or the Base point given) on the selection. With Copy each
/// point makes a copy and the mode goes on until eXit; without, one point ends it.
class GripModeCommand final : public ICommand {
public:
    GripModeCommand(core::EntityHandle h, std::uint32_t index, core::Vec2 pos) : handle_(h), index_(index), base_(pos) {
        begin_.handle = h;
        begin_.grip = index;
    }
    /// `begin`: the drag as it began (Shift's other hot grips, a grip menu's Lengthen or text
    /// movement), begun again so for each copy.
    /// `anchor`: what the stretch is measured from (command::grip_dyn_anchor), `radius` when it
    /// sets a radius -- Dynamic Input's grip dimensions.
    GripModeCommand(const core::GripDragCommand& begin, core::Vec2 pos, std::optional<core::Vec2> anchor = std::nullopt,
                    bool radius = false)
        : handle_(begin.handle), index_(begin.grip), base_(pos), begin_(begin), anchor_(anchor), radius_(radius) {}
    std::string name() const override { return "GRIP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Mode : std::uint8_t { Stretch, Move, Rotate, Scale, Mirror };
    void enter(CommandContext& ctx, Mode m);
    void prompt(CommandContext& ctx);
    void apply(CommandContext& ctx, core::Vec2 p, std::optional<double> typed);
    core::EntityHandle handle_;
    std::uint32_t index_ = 0;
    core::Vec2 base_{};
    core::GripDragCommand begin_{};
    std::optional<core::Vec2> anchor_{};
    bool radius_ = false;
    Mode mode_ = Mode::Stretch;
    bool copy_ = false;
    bool asking_base_ = false;
    bool stretching_ = false; ///< the engine's grip drag is under way
    int copies_ = 0;
    int ref_step_ = 0;        ///< Reference: 1 the reference angle or length asked, 2 the new one
    double ref_value_ = 0.0;
    bool done_ = false;
};

/// ADDSELECTED: `Select object:` -- the command that draws that kind of object starts, and
/// what it draws takes the object's layer, colour, linetype and lineweight.
class AddSelectedCommand final : public ICommand {
public:
    std::string name() const override { return "ADDSELECTED"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    void hover(CommandContext& ctx, std::optional<core::EntityKind> kind) override {
        if (sub_) {
            sub_->hover(ctx, kind);
        }
    }
    bool in_selection_phase() const override { return sub_ && !done_ && sub_->in_selection_phase(); }
    bool selection_removing() const override { return sub_ && sub_->selection_removing(); }
    void selection_gesture(CommandContext& ctx) override;
    bool wants_freehand() const override { return sub_ && sub_->wants_freehand(); }
    void freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) override;
    bool free_text() const override { return sub_ && sub_->free_text(); }

private:
    void after(CommandContext& ctx);
    std::unique_ptr<ICommand> sub_;
    bool done_ = false;
};

/// LAYWALK: the LayerWalk window (only the layers chosen in it shown; restored on exit).
class LayerWalkCommand final : public ICommand {
public:
    std::string name() const override { return "LAYWALK"; }
    void start(CommandContext& ctx) override {
        if (ctx.view() == nullptr || !ctx.view()->layer_walk_dialog()) {
            ctx.echo("LAYWALK needs the drawing window.");
        }
        done_ = true;
    }
    void input(CommandContext& /*ctx*/, const std::string& /*text*/) override { done_ = true; }
    void cancel(CommandContext& /*ctx*/) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// PREVIEW (PRE): the plot preview, with the settings of the last plot.
/// RENAME (REN) and -RENAME: `Enter object type to rename [Block/Dimstyle/LAyer/LType/
/// Material/multileadeRstyle/Plotstyle/textStyle/Tablestyle/Ucs/VPort/View]:`, `Enter old
/// <type> name:`, `Enter new <type> name:`.
class RenameCommand final : public ICommand {
public:
    explicit RenameCommand(bool dash) : dash_(dash) {}
    std::string name() const override { return dash_ ? "-RENAME" : "RENAME"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Kind, From, To };
    bool dash_;
    Step step_ = Step::Kind;
    core::RenameObjectCommand c_{};
    std::string what_;
    bool done_ = false;
};

/// NCOPY (Express Tools): `Select nested objects to copy:` (one pick after another, Enter to
/// end), then `Specify base point or displacement, or [Multiple]:` -- Enter copies them in
/// place -- and `Specify second point of displacement, or <use first point as
/// displacement>:` (Multiple: again and again until Enter).
class NcopyCommand final : public ICommand {
public:
    std::string name() const override { return "NCOPY"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Pick, Base, Second };
    void copy_all(CommandContext& ctx, core::Vec2 offset);
    Step step_ = Step::Pick;
    std::vector<core::Vec2> picks_;
    double radius_ = 0.0;
    core::Vec2 base_{};
    bool multiple_ = false;
    bool done_ = false;
};

/// DATAEXTRACTION (DX): the block references counted by name and attribute values, or every
/// object by its properties, in the Data Extraction window. -DATAEXTRACTION asks:
/// `Extract from [Drawing/Selection/Properties] <Drawing>:` (Selection: `Select objects:`;
/// Properties: `Enter the properties ...`), `Output to [Table/File/Both] <Table>:`, the CSV
/// file (a Save window, or `Enter file name:`) and the table's `Specify insertion point:`.
class DataExtractionCommand final : public ICommand {
public:
    explicit DataExtractionCommand(bool dialog = true) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "DATAEXTRACTION" : "-DATAEXTRACTION"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && step_ == Step::Select && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { From, Properties, Select, Output, File, Place };
    void ask_from(CommandContext& ctx);
    void ask_output(CommandContext& ctx);
    void after_file(CommandContext& ctx);
    Step step_ = Step::From;
    SelectObjectsPhase select_;
    core::DataExtractCommand c_{};
    bool dialog_ = true;
    bool table_ = true;
    bool file_ = false;
    bool done_ = false;
};

/// DBLIST: every object in the drawing listed, as LIST lists one.
class DbListCommand final : public ICommand {
public:
    std::string name() const override { return "DBLIST"; }
    void start(CommandContext& ctx) override {
        ctx.submit(core::ListQueryCommand{{}, 0.0, false, true});
        done_ = true;
    }
    void input(CommandContext& /*ctx*/, const std::string& /*text*/) override { done_ = true; }
    void cancel(CommandContext& /*ctx*/) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// UCS: `Specify origin of UCS or [NAmed/OBject/Previous/World/Z] <World>:`, then
/// `Specify point on X-axis or <accept>:`. Points and angles typed from then on are in it.
class UcsUiCommand final : public ICommand {
public:
    std::string name() const override { return "UCS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Origin, XAxis, Angle, Object, Named, SaveName, RestoreName, DeleteName };
    void set(CommandContext& ctx, const core::Ucs& ucs);
    Step step_ = Step::Origin;
    core::Ucs made_{};
    std::optional<core::Vec2> first_;
    bool done_ = false;
};

/// PLAN: `Enter an option [Current ucs/Ucs/World] <Current>:` -- the drawing seen from
/// above, its extents filling the view (every view here is the plan view of the WCS).
class PlanCommand final : public ICommand {
public:
    std::string name() const override { return "PLAN"; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Enter an option [Current ucs/Ucs/World] <Current>: "); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// SETVAR: `Enter variable name or [?]:`, then the variable's own prompt (the system
/// variables Musa CAD has: PICKBOX, LTSCALE, PDMODE, GRIPSIZE ...).
class SetVarCommand final : public ICommand {
public:
    std::string name() const override { return "SETVAR"; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Enter variable name or [?]: "); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        if (sub_) {
            sub_->cancel(ctx);
        } else {
            ctx.echo("*Cancel*");
        }
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    std::unique_ptr<ICommand> sub_;
    bool done_ = false;
};

/// A file command the window carries out (NEW, OPEN, QSAVE, SAVEAS, CLOSE, CLOSEALL, QUIT,
/// IMPORT, EXPORT); where there is no window it says so.
class WindowActionCommand final : public ICommand {
public:
    WindowActionCommand(std::string name, std::string action) : name_(std::move(name)), action_(std::move(action)) {}
    std::string name() const override { return name_; }
    /// In a script the file commands ask for their path instead of opening a window.
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& /*ctx*/) override { done_ = true; }
    bool done() const override { return done_; }

private:
    std::string name_;
    std::string action_;
    bool confirm_ = false; ///< CLOSE, QUIT: asking whether to discard the changes
    std::optional<std::string> file_{}; ///< EXPORT: the file given, while its version is asked
    bool done_ = false;
};

/// DELAY: `Enter delay time (in milliseconds):`, a pause in a script.
class DelayCommand final : public ICommand {
public:
    std::string name() const override { return "DELAY"; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Enter delay time (in milliseconds): "); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// -PLOT: PLOT at the command line, to a file: the layout, a page setup, the file.
class PlotFileCommand final : public ICommand {
public:
    std::string name() const override { return "-PLOT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    int step_ = 0;
    std::string layout_;
    std::string setup_;
    bool done_ = false;
};

/// -SMARTPLOT: SMARTPLOT at the command line: what frames to look for, and the file or folder.
class SmartPlotFileCommand final : public ICommand {
public:
    std::string name() const override { return "-SMARTPLOT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step { Kind, Names, File };
    void ask(CommandContext& ctx, Step step);
    Step step_ = Step::Kind;
    int kind_ = 0;
    std::string names_;
    bool done_ = false;
};

/// A command the drawing window carries out itself (EXPORTPDF, PUBLISH); where there is no
/// window it says so.
class WindowCommand final : public ICommand {
public:
    WindowCommand(std::string name, bool (ViewControl::*run)()) : name_(std::move(name)), run_(run) {}
    std::string name() const override { return name_; }
    void start(CommandContext& ctx) override {
        if (ctx.view() == nullptr || !(ctx.view()->*run_)()) {
            ctx.echo(name_ + " needs the drawing window.");
        }
        done_ = true;
    }
    void input(CommandContext& /*ctx*/, const std::string& /*text*/) override { done_ = true; }
    void cancel(CommandContext& /*ctx*/) override { done_ = true; }
    bool done() const override { return done_; }

private:
    std::string name_;
    bool (ViewControl::*run_)();
    bool done_ = false;
};

class PlotPreviewCommand final : public ICommand {
public:
    std::string name() const override { return "PREVIEW"; }
    void start(CommandContext& ctx) override {
        if (ctx.view() == nullptr || !ctx.view()->plot_preview()) {
            ctx.echo("PREVIEW needs the drawing window.");
        }
        done_ = true;
    }
    void input(CommandContext& /*ctx*/, const std::string& /*text*/) override { done_ = true; }
    void cancel(CommandContext& /*ctx*/) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// MOCORO (Express Tools): `Select objects:`, `Base point:`, then `Second point or
/// [Copy/Base/Rotate/Scale/Undo] <eXit>:` again and again -- move, rotate and scale the
/// selection in one go; Copy makes the next ones copies, Undo takes the last back.
class MocoroCommand final : public ICommand {
public:
    std::string name() const override { return "MOCORO"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && step_ == Step::Select && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { Select, Base, Main };
    enum class Mode : std::uint8_t { Move, Rotate, Scale };
    void prompt(CommandContext& ctx);
    Step step_ = Step::Select;
    Mode mode_ = Mode::Move;
    SelectObjectsPhase select_;
    core::Vec2 base_{};
    bool copy_ = false;
    bool new_base_ = false;
    int ops_ = 0;
    bool done_ = false;
};

/// TCOUNT (Express Tools): `Select objects:`, `Sort selected objects by [X/Y/Select-order]
/// <Select-order>:`, `Specify starting number and increment (Start,increment) <1,1>:` and
/// `Placement of numbers in text [Overwrite/Prefix/Suffix/Find&replace..] <Prefix>:`
/// (Find&replace asks `Enter search string:`). The answers are offered again next time.
class TextCountUiCommand final : public ICommand {
public:
    std::string name() const override { return "TCOUNT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && step_ == Step::Select && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { Select, Sort, Numbers, Place, Find };
    void after(CommandContext& ctx);
    void submit(CommandContext& ctx);
    Step step_ = Step::Select;
    SelectObjectsPhase select_;
    bool done_ = false;
    static inline core::TextCountCommand s_{};
};

/// TEXTFIT (Express Tools): `Select Text to stretch or shrink:`, then `Specify end point or
/// [Start point]:` (Start point: `Specify new starting point:` and `Specify end point:`).
class TextFitUiCommand final : public ICommand {
public:
    std::string name() const override { return "TEXTFIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Pick, End, Start, EndAfterStart };
    Step step_ = Step::Pick;
    core::TextFitCommand c_{};
    bool done_ = false;
};

/// GATTE (Express Tools): `Select block or attribute [Block name]:` (Block name: `Enter block
/// name:`), `Select attribute or type attribute name:` (the known tags listed), `Enter new
/// text:`, then `Process all of them? [Yes/No] <Yes>:` -- No changes the picked reference only.
class GlobalAttEditUiCommand final : public ICommand {
public:
    std::string name() const override { return "GATTE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Pick, BlockName, Tag, Value, All };
    void ask_tag(CommandContext& ctx);
    Step step_ = Step::Pick;
    core::GlobalAttEditCommand c_{};
    bool done_ = false;
};

/// VPSCALE (Express Tools): `Select the viewport to list the scale:`.
class VpScaleUiCommand final : public ICommand {
public:
    std::string name() const override { return "VPSCALE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// TXTEXP (Express Tools): `Select objects:` (or those selected) -- texts, multiline texts
/// and attribute definitions become polylines.
class TextExplodeUiCommand final : public ICommand {
public:
    std::string name() const override { return "TXTEXP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void after(CommandContext& ctx);
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// FLATTEN (Express Tools): `Select objects to convert to 2d:` -- polylines' elevation and
/// thickness to 0.
class FlattenUiCommand final : public ICommand {
public:
    std::string name() const override { return "FLATTEN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && selecting_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void after(CommandContext& ctx);
    SelectObjectsPhase select_;
    bool selecting_ = false;
    bool asked_ = false;
    bool done_ = false;
};

/// CHANGE (-CH): `Specify change point or [Properties]:` -- lines' nearer ends to the point,
/// circles through it; then, with texts selected, `Specify new text insertion point <no
/// change>:`, the style, height, rotation and text, and with blocks the insertion point and
/// rotation, each for all of them. Properties runs CHPROP.
class ChangeUiCommand final : public ICommand {
public:
    std::string name() const override { return "CHANGE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override {
        return !done_ && ((step_ == Step::Select && select_.active()) || (sub_ && sub_->in_selection_phase()));
    }
    bool selection_removing() const override { return sub_ ? sub_->selection_removing() : select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
    bool free_text() const override { return step_ == Step::TextContent || step_ == Step::TextStyle; }

private:
    enum class Step : std::uint8_t {
        Select, Point, TextPos, TextStyle, TextHeight, TextRotation, TextContent, BlockPos, BlockRotation, Sub
    };
    void after_selection(CommandContext& ctx);
    void next(CommandContext& ctx, Step from);
    Step step_ = Step::Select;
    SelectObjectsPhase select_;
    core::ChangeCommand change_{};
    std::unique_ptr<ICommand> sub_;
    bool done_ = false;
};

/// HATCHEDIT (HE): `Select hatch object:`, then `Enter hatch option [Disassociate/Style/
/// Properties/DRaw order/ADd boundaries/Remove boundaries/recreate Boundary/ASsociative/
/// separate Hatches/Origin/ANnotative/hatch COlor/LAyer/Transparency] <Properties>:` --
/// Properties (the pattern, scale and angle), recreate Boundary, Disassociate, separate
/// Hatches, hatch COlor and LAyer.
class HatchEditUiCommand final : public ICommand {
public:
    std::string name() const override { return "HATCHEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return step_ == Step::Layer; } // a layer name may have spaces

private:
    enum class Step : std::uint8_t { Pick, Option, Pattern, Scale, Angle, BoundaryType, Associate, UserAngle, UserSpacing, UserDouble, Color, Layer,
                                     Origin, OriginPoint, OriginCorner, AddPick, RemovePick, Style, DrawOrder,
                                     Associative, Transparency };
    double user_angle_ = 0.0;   ///< User defined: the lines' angle, degrees
    double user_spacing_ = 1.0; ///< and the distance between them
    void options(CommandContext& ctx);
    Step step_ = Step::Pick;
    bool region_ = false;
    bool done_ = false;
};

/// TEXTMASK (Express Tools): `Select text objects to mask or [Masktype/Offset]:` -- a wipeout behind each
/// text selected, the offset (text heights) clear of it.
class TextMaskUiCommand final : public ICommand {
public:
    std::string name() const override { return "TEXTMASK"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && step_ == Step::Select && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { Select, Offset, Masktype };
    void prompt(CommandContext& ctx);
    void after(CommandContext& ctx);
    Step step_ = Step::Select;
    SelectObjectsPhase select_;
    bool done_ = false;
    static inline double s_offset_ = 0.35;
};

/// DRAWORDER: `Select objects:`, then `Enter object ordering option [Above objects/Under
/// objects/Front/Back] <Back>:`; Above and Under ask `Select reference objects:` and put the
/// objects just over or under them.
class DrawOrderUiCommand final : public ICommand {
public:
    std::string name() const override { return "DRAWORDER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool in_selection_phase() const override {
        return !done_ && (step_ == Step::Select || step_ == Step::Reference) && select_.active();
    }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { Select, Option, Reference };
    void after(CommandContext& ctx);
    void options(CommandContext& ctx);
    /// An option as a whole word: Front / Back submitted, Above / Under on to the reference
    /// objects. False when it is none.
    bool choose(CommandContext& ctx, const std::string& u);
    Step step_ = Step::Select;
    core::DrawOrderCommand::Op op_ = core::DrawOrderCommand::Op::Back;
    std::string preset_; ///< an option given before the selection (the ribbon's Draw Order menu)
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// TEXTTOFRONT: `Bring to front [Text/Dimensions/Leaders/All] <All>:` -- those objects of the
/// drawing drawn over everything else. HATCHTOBACK: every hatch (and wipeout) under it.
class TextToFrontCommand final : public ICommand {
public:
    explicit TextToFrontCommand(bool hatches) : hatches_(hatches) {}
    std::string name() const override { return hatches_ ? "HATCHTOBACK" : "TEXTTOFRONT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    bool hatches_;
    bool done_ = false;
};

/// DIMINSPECT and -DIMINSPECT: `Select dimensions:` (or the ones selected), then the
/// Inspection Dimension window where there is one; otherwise, and always for -DIMINSPECT,
/// `Add inspection data or [Remove] <Add>:`, `Enter shape option [Round/Angular/None]
/// <Round>:`, `Enter label data or <None>:` (`.` for none) and `Enter inspection rate
/// <100%>:`. The shape, label and rate are offered again the next time.
class DimInspectUiCommand final : public ICommand {
public:
    explicit DimInspectUiCommand(bool dialog) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "DIMINSPECT" : "-DIMINSPECT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && step_ == Step::Select && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { Select, Option, Shape, Label, Rate };
    void after(CommandContext& ctx);
    void submit(CommandContext& ctx, bool remove);
    bool dialog_;
    Step step_ = Step::Select;
    SelectObjectsPhase select_;
    bool done_ = false;
    static inline std::uint8_t s_shape_ = 1;
    static inline std::string s_label_{};
    static inline std::string s_rate_ = "100%";
};

/// MLEADEREDIT: `Select a multileader:`, then `Specify leader arrowhead location or [Remove
/// leaders]:` for each leader to add, or `Specify leaders to remove or [Add leaders]:`; Enter
/// ends it. AIMLEADEREDITADD and AIMLEADEREDITREMOVE (the Leaders panel's Add Leader and
/// Remove Leader) start adding or removing.
class MLeaderEditUiCommand final : public ICommand {
public:
    explicit MLeaderEditUiCommand(bool remove = false, std::string name = "MLEADEREDIT")
        : remove_(remove), name_(std::move(name)) {}
    std::string name() const override { return name_; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Select a multileader: "); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    void prompt(CommandContext& ctx);
    bool remove_;
    std::string name_;
    bool picked_ = false;
    bool done_ = false;
};

/// SPLINEDIT (SPE): `Select spline:`, then `Enter an option [Close/Join/Fit data/Edit vertex/
/// convert to Polyline/Reverse/Undo/eXit] <eXit>:` -- Edit vertex (`[Add/Delete/Elevate
/// order/Move/Weight/eXit]`: Add, Delete and Move the control points), convert to Polyline
/// (`Specify a precision <10>:`), Reverse and Undo.
class SplineEditUiCommand final : public ICommand {
public:
    std::string name() const override { return "SPLINEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Pick, Option, Precision, Vertex, Add, Delete, MoveFrom, MoveTo };
    void options(CommandContext& ctx);
    void vertex_options(CommandContext& ctx);
    void edit(CommandContext& ctx, core::SplineEditCommand::Op op, core::Vec2 p1 = {}, core::Vec2 p2 = {}, int precision = 10);
    void finish(CommandContext& ctx);
    Step step_ = Step::Pick;
    core::Vec2 pick_{};
    core::Vec2 from_{};
    int edits_ = 0;
    bool done_ = false;
};

/// DIMBREAK: `Select dimension to add/remove break or [Multiple]:`, then `Select object to
/// break dimension or [Auto/Manual/Remove] <Auto>:` -- a picked object breaks the
/// dimension where it crosses (asked again until Enter); Auto breaks it at every object
/// crossing it; Manual asks for two points on it; Remove takes the breaks away. Multiple:
/// `Select dimensions:`, then `Enter an option [Auto/Remove] <Auto>:`.
class DimBreakUiCommand final : public ICommand {
public:
    std::string name() const override { return "DIMBREAK"; }
    void start(CommandContext& ctx) override {
        ctx.set_prompt("Select dimension to add/remove break or [Multiple]: ");
    }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && step_ == Step::Multiple && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { Dim, Object, First, Second, Multiple, MultipleOption };
    void submit(CommandContext& ctx, core::DimBreakCommand c);
    void after_select(CommandContext& ctx);
    SelectObjectsPhase select_;
    Step step_ = Step::Dim;
    core::Vec2 pick_{};
    core::Vec2 first_{};
    bool broke_ = false; ///< an object picked already: the prompt loses its options
    bool done_ = false;
};

/// DIMJOGLINE (DJL): `Select dimension to add jog or [Remove]:`, `Specify jog location (or
/// press ENTER):` -- a zigzag in a linear or aligned dimension's line; Remove takes one away.
class DimJogLineCommand final : public ICommand {
public:
    std::string name() const override { return "DIMJOGLINE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Pick, Location, Remove };
    Step step_ = Step::Pick;
    core::Vec2 pick_{};
    bool done_ = false;
};

/// NEWVIEW: `Enter view name:` -- the current view saved under that name.
class NewViewCommand final : public ICommand {
public:
    std::string name() const override { return "NEWVIEW"; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Enter view name: "); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& /*ctx*/) override { done_ = true; }
    bool done() const override { return done_; }
    bool free_text() const override { return true; }

private:
    bool done_ = false;
};

/// HELP (F1): the command reference opens in the browser.
class HelpCommand final : public ICommand {
public:
    std::string name() const override { return "HELP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& /*ctx*/, const std::string& /*text*/) override { done_ = true; }
    void cancel(CommandContext& /*ctx*/) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// SKETCH: `Specify sketch or [Type/increment/toLerance]:` -- press and drag to sketch; each
/// stroke is kept as lines, a polyline or a spline (Type), its points at least the
/// increment apart, until Enter. The whole sketch is one undo step.
class SketchCommand final : public ICommand {
public:
    std::string name() const override { return "SKETCH"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool wants_freehand() const override { return !done_ && step_ == Step::Sketch; }
    void freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) override;

private:
    enum class Step : std::uint8_t { Sketch, Type, Increment, Tolerance };
    void main_prompt(CommandContext& ctx);
    Step step_ = Step::Sketch;
    int strokes_ = 0;
    bool done_ = false;
    static inline int s_type_ = 0; ///< SKPOLY: 0 lines, 1 a polyline, 2 a spline
    static inline double s_increment_ = 1.0;
    static inline double s_tolerance_ = 0.5;
};

/// LAYERP: the layer settings back as they were before the last change (at once).
/// LAYERPMODE: `Enter LAYERP mode [ON/OFF] <current>:` -- Enter says which.
class LayerPreviousCommand final : public ICommand {
public:
    explicit LayerPreviousCommand(bool mode) : mode_(mode) {}
    std::string name() const override { return mode_ ? "LAYERPMODE" : "LAYERP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool mode_;
    bool done_ = false;
};

/// LAYERSTATE / -LAYERSTATE: `Enter an option [?/Save/Restore/Delete/Name]:` again and again
/// until Enter -- the named layer states kept with the drawing.
class LayerStateCommand final : public ICommand {
public:
    /// `dialog`: LAYERSTATE opens the Layer States Manager where there is one.
    explicit LayerStateCommand(bool dialog = false) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "LAYERSTATE" : "-LAYERSTATE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    /// Layer state names are typed with their spaces.
    bool free_text() const override { return step_ != Step::Option; }

private:
    enum class Step : std::uint8_t { Option, Name, NewName };
    void options(CommandContext& ctx);
    bool dialog_ = false;
    Step step_ = Step::Option;
    core::LayerStateCommand::Op op_ = core::LayerStateCommand::Op::List;
    std::string from_;
    bool done_ = false;
};

/// The layer tools. LAYOFF and LAYFRZ take one object after another (`[Undo]` takes the last
/// back) until Enter; LAYLCK, LAYULK and LAYMCUR take one; LAYCUR and LAYISO take a
/// selection (objects selected beforehand at once); LAYUNISO, LAYON and LAYTHW act at once.
class LayToolCommand final : public ICommand {
public:
    enum class Kind : std::uint8_t { Off, Freeze, Lock, Unlock, MakeCurrent, ToCurrent, Isolate, Unisolate, AllOn, AllThaw };
    explicit LayToolCommand(Kind kind) : kind_(kind) {}
    std::string name() const override;
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void prompt(CommandContext& ctx);
    void finish_selection(CommandContext& ctx);
    Kind kind_;
    int changed_ = 0; ///< LAYOFF / LAYFRZ: objects taken so far, for [Undo]
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// A whole-number setting typed as a command: `Enter new value for NAME <v>:` (TRIMEXTENDMODE,
/// EDGEMODE, PROJMODE).
class IntVarCommand final : public ICommand {
public:
    IntVarCommand(std::string var, int lo, int hi, int* value)
        : var_(std::move(var)), lo_(lo), hi_(hi), value_(value) {}
    std::string name() const override { return var_; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    std::string var_;
    int lo_;
    int hi_;
    int* value_;
    bool done_ = false;
};

/// COPYCLIP / CUTCLIP (Ctrl+C / Ctrl+X) and COPYBASE / CUTBASE (a base point first): the
/// objects go to the clipboard -- the drawing's own, and the system's as Musa CAD objects
/// and a picture other programs take.
class ClipCopyCommand final : public ICommand {
public:
    ClipCopyCommand(bool cut, bool with_base) : cut_(cut), with_base_(with_base) {}
    std::string name() const override {
        return cut_ ? (with_base_ ? "CUTBASE" : "CUTCLIP") : (with_base_ ? "COPYBASE" : "COPYCLIP");
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    bool cut_;
    bool with_base_;
    std::optional<core::Vec2> base_;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// PASTECLIP (Ctrl+V): what the clipboard holds, at `Specify insertion point:` -- Musa CAD
/// objects (from this window or another; they follow the cursor), an image (embedded,
/// its lower-left corner at the point) or text (an MTEXT). PASTEORIG: objects at their own
/// coordinates, no point asked. PASTEBLOCK: the objects as one block (named A$C and eight
/// hex digits, as AutoCAD names them) inserted at the point.
class PasteClipCommand final : public ICommand {
public:
    explicit PasteClipCommand(bool original, bool as_block = false) : original_(original), as_block_(as_block) {}
    std::string name() const override { return as_block_ ? "PASTEBLOCK" : original_ ? "PASTEORIG" : "PASTECLIP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool original_;
    bool as_block_;
    std::string kind_;
    bool done_ = false;
};

class RotateCommand final : public ICommand {
public:
    std::string name() const override { return "ROTATE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// AutoCAD's flow: base point; angle or [Copy/Reference]; Reference asks the
    /// reference angle (a value, or two points), then the new angle or [Points] (a
    /// value, a point from the base, or two points).
    enum class State : std::uint8_t { Select, Base, Angle, RefAngle, RefSecond, NewAngle, NewFirst, NewSecond };
    State state_ = State::Base;
    std::optional<core::Vec2> base_;
    core::Vec2 first_{};     ///< the first of a two-point angle
    bool copy_ = false;      ///< [Copy]: rotate copies, keep the originals
    double ref_angle_ = 0.0; ///< [Reference]: rotation = new - reference
    bool done_ = false;
    void commit(CommandContext& ctx, double angle);
    void prompt_angle(CommandContext& ctx);
    void begin_base(CommandContext& ctx);
    SelectObjectsPhase select_;

public:
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
};

class ScaleCommand final : public ICommand {
public:
    std::string name() const override { return "SCALE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// AutoCAD's flow: base point; factor or [Copy/Reference]; Reference asks the
    /// reference length (a value, or two points), then the new length or [Points] (a
    /// value, a point from the base, or two points). A picked factor is the distance
    /// from the base point in drawing units.
    enum class State : std::uint8_t { Select, Base, Factor, RefLength, RefSecond, NewLength, NewFirst, NewSecond };
    State state_ = State::Base;
    std::optional<core::Vec2> base_;
    core::Vec2 first_{};   ///< the first of a two-point length
    bool copy_ = false;    ///< [Copy]
    double ref_len_ = 1.0; ///< [Reference]: factor = new length / reference length
    bool done_ = false;
    void commit(CommandContext& ctx, double factor);
    void prompt_factor(CommandContext& ctx);
    void begin_base(CommandContext& ctx);
    SelectObjectsPhase select_;

public:
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
};

/// OSNAP (OS, DDOSNAP): the running object-snap settings dialog.
class OsnapCommand final : public ICommand {
public:
    std::string name() const override { return "OSNAP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// The tracking system variables, each `Enter new value for NAME <current>:` --
/// POLARANG (the increment angle, degrees), POLARADDANG (additional angles, separated by
/// semicolons; `.` for none), POLARMODE (1 relative, 2 track along every polar angle,
/// 4 use the additional angles), POLARDIST (the PolarSnap distance), SNAPTYPE (0 grid,
/// 1 PolarSnap), AUTOSNAP (8 polar tracking, 16 object snap tracking) and TEMPOVERRIDES.
class TrackingVarCommand final : public ICommand {
public:
    enum class Var : std::uint8_t { PolarAng, PolarAddAng, PolarMode, PolarDist, SnapType, AutoSnap, TempOverrides };
    explicit TrackingVarCommand(Var var) : var_(var) {}
    std::string name() const override;
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    Var var_;
    bool done_ = false;
    [[nodiscard]] std::string current(CommandContext& ctx) const;
};

/// OSMODE: `Enter new value for OSMODE <4263>:` -- the running snaps as AutoCAD's bit sum.
class OsmodeCommand final : public ICommand {
public:
    std::string name() const override { return "OSMODE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// -OSNAP: `Enter list of object snap modes <End,Cen,Int,Ext>:` (END, MID, CEN, GCEN, NOD,
/// QUA, INT, EXT, INS, PER, TAN, NEA, APP, PAR, NONE, ALL) -- sets the running snaps
/// from the command line; Enter keeps them.
class OsnapModesCommand final : public ICommand {
public:
    std::string name() const override { return "-OSNAP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// PURGE (AutoCAD PU). No prompts: an imported drawing's unused layers just go, and the
/// engine reports how many. Undo is deliberately NOT offered -- purging removes symbol
/// table entries nothing refers to, so there is no geometry to restore.
/// PURGE opens the Purge dialog; -PURGE (or PURGE where there is no dialog) runs
/// AutoCAD's prompts: the type, `Enter name(s) to purge <*>:`, `Verify each name to be
/// purged? [Yes/No] <Y>:` and then one question per name.
class PurgeCommand final : public ICommand {
public:
    explicit PurgeCommand(bool dialog = true) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "PURGE" : "-PURGE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Type, Names, Verify, Each };
    void ask_next(CommandContext& ctx);
    bool dialog_;
    bool done_ = false;
    State state_ = State::Type;
    std::uint8_t what_ = 0;
    std::string pattern_ = "*";
    std::vector<std::pair<std::uint8_t, std::string>> queue_; ///< (type, name) still to ask
};

/// ALIGN (AutoCAD AL): fit the selection between two known points in one step, with an
/// optional uniform scale. Two source/destination pairs, then the scale question --
/// AutoCAD's 2D flow, without the third pair that only means anything in 3D.
class AlignCommand final : public ICommand {
public:
    std::string name() const override { return "ALIGN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// AutoCAD's flow: one pair (Enter at the second source point) just moves; two pairs
    /// align, then `Specify third source point or <continue>:` and, with two pairs, the
    /// scale question. A rubber line runs from each source point to its destination.
    enum class State { Select, Src1, Dst1, Src2, Dst2, Src3, Dst3, Scale };
    State state_ = State::Src1;
    core::Vec2 src1_{};
    core::Vec2 dst1_{};
    core::Vec2 src2_{};
    core::Vec2 dst2_{};
    bool done_ = false;
    void align(CommandContext& ctx, bool scale);
    void begin_points(CommandContext& ctx);
    SelectObjectsPhase select_;

public:
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
};

/// LENGTHEN (AutoCAD LEN): change the length of a line or arc. The mode is chosen
/// first, as in AutoCAD, then the amount, then the object -- and the end nearer the
/// pick is the one that moves.
class LengthenCommand final : public ICommand {
public:
    std::string name() const override { return "LENGTHEN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// AutoCAD's flow: `Select an object to measure or [DElta/Percent/Total/DYnamic]:` --
    /// a pick there reports the length -- then the amount (Angle for an arc's), then
    /// `Select an object to change or [Undo]:` one object after another; DYnamic asks where
    /// the end goes. The mode and the amounts are kept for the session.
    enum class State { Measure, Amount, Pick, DynEnd };
    void prompt_measure(CommandContext& ctx);
    State state_ = State::Measure;
    inline static core::LengthenCommand::Mode s_mode_ = core::LengthenCommand::Mode::Total;
    inline static double s_delta_ = 0.0;
    inline static double s_percent_ = 100.0;
    inline static double s_total_ = 1.0;
    inline static double s_angle_ = 0.0; ///< DeltaAngle / TotalAngle, radians
    bool asking_angle_ = false;
    int changed_ = 0;
    core::Vec2 dyn_pick_{};
    bool done_ = false;
};

/// BREAK (AutoCAD BR) and BREAKATPOINT.
///
/// AutoCAD's flow is unusual and worth keeping: the pick that SELECTS the object is
/// also the first break point, so the common case is two clicks. `First point` re-asks
/// for it when the selecting click was not where the break should be.
class BreakCommand final : public ICommand {
public:
    /// `at_point` true = BREAKATPOINT: split with no gap, one point only.
    explicit BreakCommand(bool at_point = false) : at_point_(at_point) {}

    std::string name() const override { return at_point_ ? "BREAKATPOINT" : "BREAK"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Select, Second, FirstAgain, AtPoint };
    bool at_point_ = false;
    State state_ = State::Select;
    core::Vec2 pick_{};
    core::Vec2 p1_{};
    bool done_ = false;
};

/// ELLIPSE (AutoCAD EL): axis-endpoint and Center methods, the Rotation option for the
/// second axis, and Arc (elliptical arc) with start/end by angle, parameter or included
/// angle. Commits a real ellipse entity; the second axis may come out longer than the
/// first, in which case the axes swap so the stored major is the longer one (AutoCAD's
/// rule), and arc angles are still measured from the FIRST axis the user gave.
/// ISOPLANE (`Enter isometric plane setting [Left/Top/Right] <next>:`) and ISODRAFT
/// (`Enter isometric drafting option [Orthographic/isoplane Left/isoplane Top/isoplane
/// Right] <...>:`): the isometric plane the crosshair, ORTHO and the isocircles follow;
/// ISODRAFT turns isometric drafting on with a plane, or off (Orthographic). F5 and
/// Ctrl+E cycle the plane.
class IsoPlaneCommand final : public ICommand {
public:
    explicit IsoPlaneCommand(bool draft) : draft_(draft) {}
    std::string name() const override { return draft_ ? "ISODRAFT" : "ISOPLANE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    bool draft_;
    bool done_ = false;
};

class EllipseCommand final : public ICommand {
public:
    std::string name() const override { return "ELLIPSE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State {
        Start,      ///< first axis endpoint or [Arc/Center]
        Center,     ///< centre point (Center method)
        AxisEnd,    ///< axis endpoint after a centre
        OtherEnd,   ///< other endpoint of the first axis
        OtherDist,  ///< distance to the other axis or [Rotation]
        Rotation,   ///< rotation angle about the major axis
        ArcStart,   ///< start angle or [Parameter]
        ArcEnd,     ///< end angle or [Parameter/Included angle]
        ArcIncluded, ///< included angle
        IsoCenter,   ///< Isocircle: its centre
        IsoRadius,   ///< and its radius or [Diameter]
        IsoDiameter
    };
    /// The isocircle of radius `r` about `c` in the current isoplane: an ellipse whose axes
    /// are r*sqrt(3/2) and r*sqrt(1/2), the long one square to the plane's missing axis.
    void commit_isocircle(CommandContext& ctx, double r);
    core::Vec2 iso_center_{};
    void define_axes(CommandContext& ctx, double other_half);
    void after_axes(CommandContext& ctx);
    double param_from_input(const std::string& text, bool parameter_mode, bool* ok,
                            CommandContext& ctx) const;
    void commit(CommandContext& ctx);
    core::EllipseData shape() const;

    State state_ = State::Start;
    bool arc_ = false;
    bool swapped_ = false;
    bool start_param_mode_ = false;
    bool end_param_mode_ = false;
    core::Vec2 axis_a_{};
    core::Vec2 center_{};
    core::Vec2 first_dir_{1.0, 0.0}; ///< unit direction of the FIRST axis the user gave
    double half_ = 0.0;              ///< half-length of that first axis
    core::Vec2 major_{};
    double ratio_ = 1.0;
    double start_ = 0.0;
    double end_ = 0.0;
    bool done_ = false;

public:
    /// PELLIPSE 1: ELLIPSE draws a polyline of arcs (two per sixteenth of a turn) instead.
    inline static bool s_pellipse_ = false;
};

/// PELLIPSE: `Enter new value for PELLIPSE <0>:` -- 1 makes ELLIPSE draw polylines.
class PellipseCommand final : public ICommand {
public:
    std::string name() const override { return "PELLIPSE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// SPLINE (AutoCAD SPL). Method Fit (the curve passes through the picked points; the
/// Knots option chooses chord / square-root / uniform parameterisation) or CV (the
/// picked points are the control vertices; Degree 1..10). Undo drops the last point,
/// Close returns to the first. start and end Tangency and toLerance shape the fit; Object
/// turns a spline-fit polyline into the same curve. Settings persist for the session.
class SplineCommand final : public ICommand {
public:
    std::string name() const override { return "SPLINE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && state_ == State::Object && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State { First, MethodPick, KnotsPick, DegreePick, Next, Object, StartTangent, EndTangent, Tolerance };
    void convert_selection(CommandContext& ctx); ///< [Object]: the polylines picked, made splines
    SelectObjectsPhase select_;
    void prompt_first(CommandContext& ctx) const;
    void prompt_next(CommandContext& ctx) const;
    void refresh_preview(CommandContext& ctx) const;
    void finish(CommandContext& ctx, bool close, std::optional<core::Vec2> end_tangent = std::nullopt);

    inline static bool s_fit_ = true;
    inline static int s_degree_ = 3;
    inline static int s_knots_ = 0;

    State state_ = State::First;
    bool fit_ = true;
    int degree_ = 3;
    int knots_ = 0;
    std::vector<core::Vec2> pts_;
    std::optional<core::Vec2> start_tangent_; ///< start Tangency: the curve's direction at its start
    double tolerance_ = 0.0; ///< toLerance: 0 through the points, else within this of them
    bool done_ = false;
};

/// PEDIT (PE): select a polyline (a line or arc is converted, at the Yes), then AutoCAD's
/// option menu: Close/Open, Join (through JOIN), Width, Edit vertex, Fit, Spline, Decurve,
/// Ltype gen, Reverse, Undo.
class PeditCommand final : public ICommand {
public:
    /// `multiple`: MPEDIT (Express Tools) -- PEDIT's Multiple from the start.
    /// PEDITACCEPT: a line or arc picked becomes a polyline without the question (1), or asks (0).
    inline static int s_peditaccept_ = 0;
    inline static int s_splinetype_ = 6; ///< SPLINETYPE: 5 quadratic, 6 cubic (PEDIT Spline)
    inline static int s_splinesegs_ = 8; ///< SPLINESEGS: the pieces a segment of a spline-fit polyline
    explicit PeditCommand(bool multiple = false) : mpedit_(multiple) {}
    std::string name() const override { return mpedit_ ? "MPEDIT" : "PEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State {
        Select, Option, JoinTargets, Vertex, VInsert, VMoveTo,
        VBreak,      ///< [Edit vertex] > [Break] / [Straighten]: `[Next/Previous/Go/eXit]`
        VTangent,    ///< [Edit vertex] > [Tangent]: the direction
        Accept,      ///< a line or arc picked: `Do you want to turn it into one? <Y>`
        MultiSelect, ///< [Multiple]: `Select objects:`
        Jointype,    ///< [Multiple] > [Join] > [Jointype]: `[Extend/Add/Both]`
        Fuzz,        ///< [Multiple] > [Join]: the fuzz distance
        LtypeGen,    ///< [Ltype gen]: ON / OFF
        WidthVal,    ///< [Width]: one width for every segment
        VWidthStart, ///< [Edit vertex] > [Width]: the starting width of the segment leaving the X
        VWidthEnd,   ///< ... and its ending width
    };
    double vw_start_ = 0.0;
    inline static std::uint8_t s_jointype_ = 0; ///< Multiple Join's Jointype: 0 Extend, 1 Add, 2 Both
    bool mpedit_ = false;
    bool multiple_ = false;
    SelectObjectsPhase select_;
    void prompt_option(CommandContext& ctx) const;
    void prompt_vertex(CommandContext& ctx) const;
    State state_ = State::Select;
    std::optional<bool> closed_; ///< the polyline picked is closed (only Open offered) or open (only Close)
    core::Vec2 pick_{};
    bool straighten_ = false; ///< the vertex editor's Go straightens (else it breaks)
    std::vector<core::Vec2> join_picks_;
    bool done_ = false;
};

/// BLOCK (B, -BLOCK): name, base point, then "Select objects:"; Enter makes the
/// selection a block definition and replaces it with one insert in place. Redefining an
/// existing name updates every insert of it.
/// ATTREDEF: `Enter name of the block you wish to redefine:`, `Select objects for new
/// Block...` and `Select objects:`, `Specify insertion base point of new Block:` -- the block
/// made again of the objects (attribute definitions among them), its references keeping
/// their values by tag, new attributes taking their defaults.
class AttRedefCommand final : public ICommand {
public:
    std::string name() const override { return "ATTREDEF"; }
    void start(CommandContext& ctx) override {
        ctx.clear_last_point();
        ctx.set_prompt("Enter name of the block you wish to redefine: ");
    }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }

private:
    enum class State : std::uint8_t { Name, Select, Base } state_ = State::Name;
    std::string name_;
    bool done_ = false;
};

/// ATTSYNC: a block's references given its attributes as they are now (the values kept).
class AttSyncCommand final : public ICommand {
public:
    std::string name() const override { return "ATTSYNC"; }
    void start(CommandContext& ctx) override {
        ctx.clear_last_point();
        state_ = State::Option;
        ctx.set_prompt("Enter an option [?/Name/Select] <Select>: ");
    }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    enum class State : std::uint8_t { Option, Name, Select, Confirm } state_ = State::Option;
    std::string block_;
    bool done_ = false;
};

class BlockCommand final : public ICommand {
public:
    std::string name() const override { return "BLOCK"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }

private:
    enum class State { Name, Base, Select } state_ = State::Name;
    std::string name_;
    core::Vec2 base_{};
    bool done_ = false;
};

/// INSERT (I, -INSERT): block name (? lists), insertion point, X and Y scale, rotation.
/// A drawing file in place of the name -- `~` to choose one, or its path -- is read in
/// as a block named after the file, at its base point (BASE); a block of that name
/// already in the drawing is redefined only when the user says so.
class InsertCommand final : public ICommand {
public:
    std::string name() const override { return "INSERT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Attrib; } // an attribute's value may have spaces

private:
    /// AutoCAD's -INSERT: `Specify insertion point or [Scale/X/Y/Z/Rotate]:` (those set before
    /// the point are not asked after it), `Enter X scale factor, specify opposite corner, or
    /// [Corner/XYZ] <1>:`, `Enter Y scale factor <use X scale factor>:`, `Specify rotation
    /// angle <0>:` -- the block carried at the cursor, then scaled and turned with it.
    enum class State {
        Name, Redefine, Point, PresetScale, PresetX, PresetY, PresetZ, PresetRot,
        ScaleX, Corner, XyzX, XyzY, XyzZ, ScaleY, Rotation, Attrib
    } state_ = State::Name;
    inline static std::string s_last_;
    std::string name_;
    std::string file_; ///< the drawing file being inserted, if any
    core::Vec2 pos_{};
    double sx_ = 1.0;
    double sy_ = 1.0;
    double rot_ = 0.0;
    bool preset_scale_ = false; ///< Scale, X or Y given before the point
    bool preset_rot_ = false;   ///< Rotate given before the point
    void point_prompt(CommandContext& ctx);
    void after_point(CommandContext& ctx);
    void rotation_prompt(CommandContext& ctx);
    /// The block's outline: at the cursor (its scale and angle so far), or about the
    /// insertion point sized (`corner`: by the cursor's corner; else by its distance) or
    /// turned (`turn`) by the cursor.
    void ghost(CommandContext& ctx, bool anchored = false, bool corner = false, bool turn = false);
    // Attribute values: one prompt per attribute that is neither Constant nor Preset.
    std::vector<core::BlockAttDefInfo> attdefs_;
    std::vector<std::string> values_;
    std::size_t attrib_index_ = 0;
    void next_attrib_or_finish(CommandContext& ctx);
    bool done_ = false;
};

/// ATTDEF (ATT, -ATTDEF): an attribute definition -- modes, tag, prompt, default, then
/// the text placement. In model space it shows its tag; BLOCK makes it an attribute.
class AttdefCommand final : public ICommand {
public:
    std::string name() const override { return "ATTDEF"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Prompt || state_ == State::Default; } // both may have spaces

private:
    enum class State { Modes, Tag, Prompt, Default, Point, Height, Rotation } state_ = State::Modes;
    void prompt_modes(CommandContext& ctx);
    std::uint8_t flags_ = 0;
    std::string tag_;
    std::string prompt_;
    std::string default_;
    core::Vec2 pos_{};
    inline static double s_height_ = 2.5;
    double height_ = 2.5;
    bool done_ = false;
};

/// REFEDIT: pick a block reference to edit its definition in place (its members become
/// a working set of ordinary objects); REFCLOSE ends the edit.
class RefeditCommand final : public ICommand {
public:
    std::string name() const override { return "REFEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// REFSET: add objects to, or remove them from, the working set of a REFEDIT.
class RefsetCommand final : public ICommand {
public:
    std::string name() const override { return "REFSET"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }

private:
    enum class State { Option, Select } state_ = State::Option;
    bool add_ = true;
    bool done_ = false;
};

/// REFCLOSE: save the working set back into the block definition, or discard.
class RefcloseCommand final : public ICommand {
public:
    std::string name() const override { return "REFCLOSE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// IMAGEATTACH (IAT): a raster file (typed path, or ~ for the file dialog), whether to
/// embed it, then insertion point, scale and rotation.
class ImageAttachCommand final : public ICommand {
public:
    std::string name() const override { return "IMAGEATTACH"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { File, Embed, Point, Scale, Rotation } state_ = State::File;
    void ask_embed(CommandContext& ctx);
    /// The image's size at scale 1 (AutoCAD's base size: its true size in a drawing with a
    /// unit when the file says its resolution, else one unit wide), read from the file's
    /// header; unset when the header is not one read here.
    void read_base(CommandContext& ctx);
    /// The image's frame: at the cursor, or about the insertion point sized (distance) or
    /// turned by the cursor.
    void frame(CommandContext& ctx, bool anchored = false, bool turn = false);
    std::string path_;
    bool embed_ = false;
    core::Vec2 pos_{};
    double scale_ = 1.0;
    std::optional<core::Vec2> base_;
    bool done_ = false;
};

/// IMAGECLIP (ICL): a rectangular clipping boundary on an image, or Delete / ON / OFF.
class ImageClipCommand final : public ICommand {
public:
    std::string name() const override { return "IMAGECLIP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Pick, Option, Shape, First, Second, PolyFirst, PolyNext } state_ = State::Pick;
    core::Vec2 pick_{};
    core::Vec2 first_{};
    std::vector<core::Vec2> poly_;
    bool done_ = false;
};

/// XCLIP (XC): the part of block references and xrefs that shows -- a new boundary from two
/// corners, points or a polyline; ON / OFF; Delete; or the boundary drawn as a polyline.
class XclipUiCommand final : public ICommand {
public:
    std::string name() const override { return "XCLIP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State : std::uint8_t { Select, Option, Shape, Pick, First, Second, PolyFirst, PolyNext };
    void selected(CommandContext& ctx);
    void send(CommandContext& ctx, core::XclipCommand c);
    State state_ = State::Select;
    SelectObjectsPhase select_;
    core::Vec2 first_{};
    std::vector<core::Vec2> poly_;
    bool done_ = false;
};

/// IMAGEFRAME: 0 hidden, 1 shown and plotted, 2 shown on screen only.
/// DIMEX (Express Tools): `Dimension styles to export <*>:`, then the file (a Save window,
/// or `Export filename:` on the command line). DIMIM: the file (an Open window, or `Import
/// filename:`), then `Existing styles of the same name [Keep/Overwrite] <Keep>:`.
class DimStyleFileCommand final : public ICommand {
public:
    explicit DimStyleFileCommand(bool import) : import_(import) {}
    std::string name() const override { return import_ ? "DIMIM" : "DIMEX"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Names, File, Overwrite };
    void ask_file(CommandContext& ctx);
    void got_file(CommandContext& ctx, const std::string& path);
    bool import_;
    Step step_ = Step::Names;
    std::string names_;
    std::string path_;
    bool done_ = false;
};

/// The current colour, linetype or lineweight -- what new objects take. COLOR (COL) opens
/// the Select Color window; -COLOR and CECOLOR ask `Enter default object color
/// [Truecolor/COlorbook] <BYLAYER>:` (BYLAYER, a colour number 1 to 255 or a name, or
/// Truecolor and `Red, Green, Blue:`). LWEIGHT (LW) opens Lineweight Settings; -LWEIGHT asks
/// `Enter default lineweight for new objects or [?]:` (mm, BYLAYER or DEFAULT), CELWEIGHT
/// its value (-1 ByLayer, -3 Default, or 1/100 mm). LINETYPE (LT) opens the Linetype
/// Manager; -LINETYPE asks `Enter an option [?/Create/Load/Set]:`, CELTYPE the name.
class CurrentPropCommand final : public ICommand {
public:
    enum class Kind : std::uint8_t { Color, Linetype, Lineweight, Transparency };
    CurrentPropCommand(Kind kind, std::string name, bool dialog) : kind_(kind), name_(std::move(name)), dialog_(dialog) {}
    std::string name() const override { return name_; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

    bool free_text() const override { return step_ == Step::LtCreateDesc || step_ == Step::LtLoadFile; }

private:
    enum class Step : std::uint8_t { Value, TrueColor, LtOption, LtList, LtSet, LtLoadNames, LtLoadFile, LtReload,
                                     LtCreateName, LtCreateDesc, LtCreatePattern };
    void ask(CommandContext& ctx);
    void set(CommandContext& ctx, const core::EntityProps& p);
    /// -LINETYPE Load: the linetypes named (`names_`, wild cards too) from `defs`, each already
    /// loaded one asked about.
    void load_from(CommandContext& ctx, const std::vector<core::LinetypeDef>& defs);
    void next_reload(CommandContext& ctx);
    Kind kind_;
    std::string name_;
    bool dialog_;
    Step step_ = Step::Value;
    bool done_ = false;
    std::string names_;                     ///< Load: the names asked for
    std::vector<core::LinetypeDef> pending_; ///< Load: found, waiting for Reload it?
    std::vector<core::LinetypeDef> accepted_;
    core::LinetypeDef created_;             ///< Create: the linetype being made
};

/// LWDISPLAY: `Enter new value for LWDISPLAY <OFF>:` -- ON or OFF, as LWT on the status bar.
class LwDisplayCommand final : public ICommand {
public:
    std::string name() const override { return "LWDISPLAY"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// NAVBAR: `Enter an option [ON/OFF] <ON>:` -- the navigation bar at the drawing's right
/// edge (Pan, the Zoom tools).
class NavBarCommand final : public ICommand {
public:
    std::string name() const override { return "NAVBAR"; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Enter an option [ON/OFF] <ON>: "); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// UCSICON: `Enter an option [ON/OFF/All/Noorigin/ORigin] <ON>:` -- the UCS icon shown or
/// not, at the origin when it is on screen or always in the lower-left corner. All is
/// taken (every viewport shares the setting) and the options asked again without it.
class UcsIconCommand final : public ICommand {
public:
    std::string name() const override { return "UCSICON"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    void ask(CommandContext& ctx);
    bool all_ = false;
    bool done_ = false;
};

/// WORKSPACE: `Enter workspace option [setCurrent/SAveas/Rename/Delete/?] <setCurrent>:` -- a
/// workspace (the window's palettes, the ribbon and the Quick Access Toolbar as they were
/// saved) made current, saved, renamed, deleted or listed. WSCURRENT asks for the one to
/// make current; WSSAVE opens Save Workspace.
class WorkspaceCommand final : public ICommand {
public:
    enum class Mode : std::uint8_t { Workspace, Current, Save };
    explicit WorkspaceCommand(Mode mode = Mode::Workspace) : mode_(mode) {}
    std::string name() const override {
        return mode_ == Mode::Current ? "WSCURRENT" : mode_ == Mode::Save ? "WSSAVE" : "WORKSPACE";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool free_text() const override { return step_ != Step::Option && step_ != Step::Replace; }

private:
    enum class Step : std::uint8_t { Option, Current, SaveAs, Replace, Rename, RenameTo, Delete };
    void ask(CommandContext& ctx, Step step);
    void list(CommandContext& ctx) const;
    Mode mode_;
    Step step_ = Step::Option;
    std::string name_;
    bool done_ = false;
};

/// TFRAMES (Express Tools): the frames of wipeouts and images off, or on again.
class ToggleFramesUiCommand final : public ICommand {
public:
    std::string name() const override { return "TFRAMES"; }
    void start(CommandContext& ctx) override {
        ctx.submit(core::ToggleFramesCommand{});
        done_ = true;
    }
    void input(CommandContext& /*ctx*/, const std::string& /*text*/) override { done_ = true; }
    void cancel(CommandContext& /*ctx*/) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// UPDATEFIELD: `Select objects:` -- the fields in them worked out again (they are each
/// time the drawing is drawn, so this redraws it) and counted.
class UpdateFieldCommand final : public ICommand {
public:
    std::string name() const override { return "UPDATEFIELD"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void after(CommandContext& ctx);
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// ATTOUT / ATTIN (Express Tools): ATTOUT's `Select objects:`, then the file to write the
/// attribute values to (tab-separated, for a spreadsheet); ATTIN's file to read them back
/// from. Where there is no window the file name is asked for.
class AttFileCommand final : public ICommand {
public:
    explicit AttFileCommand(bool in) : in_(in) {}
    std::string name() const override { return in_ ? "ATTIN" : "ATTOUT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override {
        if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
            ask_file(ctx);
        }
    }
    bool free_text() const override { return asking_name_; }

private:
    void ask_file(CommandContext& ctx);
    void finish(CommandContext& ctx, const std::string& path);
    bool in_;
    bool asking_name_ = false;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// LAYMRG / LAYDEL: `Select object on layer to merge or [Name]:` (or `... to delete ...`)
/// again and again, Enter ending; LAYMRG then `Select object on target layer or [Name]:`;
/// then AutoCAD's warning and `Do you wish to continue? [Yes/No] <No>:`. The objects move to
/// the target layer, or are erased; the emptied layers stay for PURGE.
class LayerMergeUiCommand final : public ICommand {
public:
    explicit LayerMergeUiCommand(bool erase) : erase_(erase) {}
    std::string name() const override { return erase_ ? "LAYDEL" : "LAYMRG"; }
    void start(CommandContext& ctx) override { ask_source(ctx); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool free_text() const override { return step_ == Step::SourceName || step_ == Step::TargetName; }

private:
    enum class Step : std::uint8_t { Source, SourceName, Target, TargetName, Confirm };
    void ask_source(CommandContext& ctx);
    void ask_confirm(CommandContext& ctx);
    bool erase_;
    Step step_ = Step::Source;
    core::LayerMergeCommand cmd_;
    bool done_ = false;
};

/// The point `text` gives at a prompt for one, said back; nothing (and why) when it is none.
[[nodiscard]] std::optional<core::Vec2> ask_point(CommandContext& ctx, const std::string& text);

/// BEDIT / -BEDIT: the Block Editor on a block -- `Enter block name or [?]:` (BEDIT picks it
/// in the Edit Block Definition window where there is one). BCLOSE: `Save changes to block?
/// [Yes/No] <Yes>:`, then the drawing back. BSAVE: the block saved, the editor kept open.
class BlockEditUiCommand final : public ICommand {
public:
    enum class Mode : std::uint8_t { Open, OpenTyped, Close, Save, Test, CloseTest };
    explicit BlockEditUiCommand(Mode mode) : mode_(mode) {}
    std::string name() const override {
        if (mode_ == Mode::Test) {
            return "BTESTBLOCK";
        }
        if (mode_ == Mode::CloseTest) {
            return "BCLOSETEST";
        }
        return mode_ == Mode::Close ? "BCLOSE" : mode_ == Mode::Save ? "BSAVE" : mode_ == Mode::OpenTyped ? "-BEDIT" : "BEDIT";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool free_text() const override { return mode_ == Mode::OpenTyped || mode_ == Mode::Open; }

private:
    Mode mode_;
    bool done_ = false;
};

/// EXTRIM (Express Tools): `Pick a POLYLINE, LINE, CIRCLE, ARC or ELLIPSE for cutting edge..`, then `Specify the side to trim on:` -- everything crossing the edge is
/// trimmed away on that side.
class ExtrimUiCommand final : public ICommand {
public:
    std::string name() const override { return "EXTRIM"; }
    void start(CommandContext& ctx) override {
        ctx.set_prompt("Pick a POLYLINE, LINE, CIRCLE, ARC or ELLIPSE for cutting edge..");
    }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    std::optional<core::Vec2> edge_;
    bool done_ = false;
};

/// VPSYNC (Express Tools): `Select master viewport:`, then `Select viewports to be aligned to
/// master viewport:` -- they take its scale and line up with it.
class VpSyncUiCommand final : public ICommand {
public:
    std::string name() const override { return "VPSYNC"; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Select master viewport: "); }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && picked_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override {
        if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
            finish(ctx);
        }
    }

private:
    void finish(CommandContext& ctx);
    SelectObjectsPhase select_;
    core::Vec2 master_{};
    bool picked_ = false;
    bool done_ = false;
};

/// XLIST (Express Tools): `Select nested xref or block object to list:` -- the object inside a
/// block reference under the pick: what it is, the block, and its layer, colour and linetype.
class XListCommand final : public ICommand {
public:
    std::string name() const override { return "XLIST"; }
    void start(CommandContext& ctx) override { ctx.set_prompt("Select nested xref or block object to list: "); }
    void input(CommandContext& ctx, const std::string& text) override {
        if (trimmed_empty(text)) {
            done_ = true;
            return;
        }
        if (const auto p = pick_point(ctx, text)) {
            core::NestedCopyCommand c{*p, ctx.pick_radius(), {}, 0};
            c.list = true;
            ctx.submit(std::move(c));
            done_ = true;
        }
    }
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    static bool trimmed_empty(const std::string& t);
    static std::optional<core::Vec2> pick_point(CommandContext& ctx, const std::string& text);
    bool done_ = false;
};

/// DIMREASSOC (Express Tools): `Select dimension objects:` -- each one's text override taken
/// away, so it shows its measurement again.
class DimReassocCommand final : public ICommand {
public:
    std::string name() const override { return "DIMREASSOC"; }
    void start(CommandContext& ctx) override {
        if (ctx.has_selection()) {
            after(ctx);
            return;
        }
        select_.begin(ctx, "Select dimension objects: ");
    }
    void input(CommandContext& ctx, const std::string& text) override {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
    }
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override {
        if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
    }

private:
    void after(CommandContext& ctx) {
        if (ctx.has_selection()) {
            core::DimEditCommand c;
            c.op = core::DimEditCommand::Op::New; // an empty override: the measurement
            c.group = ctx.group_id();
            ctx.submit(std::move(c));
        }
        done_ = true;
    }
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// DIMASSOC: `Enter new value for DIMASSOC <2>:` -- 2, the dimensions drawn follow the
/// objects their points are on; 1, they do not; 0, they are drawn exploded (lines, solids
/// and text).
class DimAssocUiCommand final : public ICommand {
public:
    std::string name() const override { return "DIMASSOC"; }
    void start(CommandContext& ctx) override {
        ctx.set_prompt("Enter new value for DIMASSOC <" + std::to_string(s_value_) + ">: ");
    }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    inline static int s_value_ = 2; ///< the session's DIMASSOC

private:
    bool done_ = false;
};

/// HPASSOC: `Enter new value for HPASSOC <1>:` -- 1, the hatches made follow their boundaries
/// when those are moved or reshaped; 0, they do not.
class HpAssocCommand final : public ICommand {
public:
    std::string name() const override { return "HPASSOC"; }
    void start(CommandContext& ctx) override {
        ctx.set_prompt("Enter new value for HPASSOC <" + std::to_string(s_value_) + ">: ");
    }
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    inline static int s_value_ = 1; ///< the session's HPASSOC

private:
    bool done_ = false;
};

/// A system variable that is a number: `Enter new value for NAME <now>:`. Whole numbers from
/// `lo` to `hi`, or (`real`) a distance of `lo` or more, shown in the drawing's units -- an
/// angle in degrees (`angle`) in its angle units. `get` gives the value now; `set` takes a new
/// one in.
class SysVarCommand final : public ICommand {
public:
    struct Spec {
        std::string name;
        bool real = false;
        double lo = 0.0;
        double hi = 1.0;
        std::function<double(CommandContext&)> get;
        std::function<void(CommandContext&, double)> set;
        bool angle = false;
    };
    explicit SysVarCommand(Spec spec) : spec_(std::move(spec)) {}
    std::string name() const override { return spec_.name; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    [[nodiscard]] std::string shown(CommandContext& ctx, double v) const;
    Spec spec_;
    bool done_ = false;
};

/// BLOCKREPLACE (Express Tools): the block to be replaced and the block to replace it, picked
/// from lists (or, with no window -- -BLOCKREPLACE -- typed); every reference of the first
/// becomes one of the second. The first's definition stays until PURGE.
class BlockReplaceCommand final : public ICommand {
public:
    explicit BlockReplaceCommand(bool dialog) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "BLOCKREPLACE" : "-BLOCKREPLACE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }
    bool free_text() const override { return true; } // block names may have spaces

private:
    void finish(CommandContext& ctx);
    bool dialog_ = true;
    int step_ = 0; ///< 0 the block to be replaced, 1 the replacement
    std::string from_;
    std::string to_;
    bool done_ = false;
};

/// DIMDISASSOCIATE: `Select dimensions to disassociate:` -- they no longer follow the objects
/// their points are on. DIMREASSOCIATE: `Select dimensions to reassociate:`, then, dimension by
/// dimension as AutoCAD asks, each definition point (`Specify first extension line origin or
/// [Select object] <next>:`, `Specify second extension line origin <next>:`; an angular one's
/// vertex and endpoints; `Select arc or circle <next>:` for a radial one; an ordinate one's
/// feature), Enter keeping it: the dimension follows the objects the new points are on.
class DimDisassociateCommand final : public ICommand {
public:
    explicit DimDisassociateCommand(bool reassociate = false) : reassociate_(reassociate) {}
    std::string name() const override { return reassociate_ ? "DIMREASSOCIATE" : "DIMDISASSOCIATE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override {
        if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
    }

private:
    void after(CommandContext& ctx);
    void ask(CommandContext& ctx);     ///< the prompt for the point in hand
    void next_dim(CommandContext& ctx); ///< the dimension in hand is done: the next one
    bool reassociate_ = false;
    SelectObjectsPhase select_;
    std::vector<core::SelectedDim> dims_; ///< DIMREASSOCIATE: the dimensions, one by one
    std::size_t dim_ = 0;
    std::size_t point_ = 0;
    std::vector<core::Vec2> points_; ///< the dimension in hand's points so far
    bool changed_ = false;
    bool picking_object_ = false; ///< Select object: a line or an arc gives both origins
    bool done_ = false;
};

/// DATALINKUPDATE: `Select an option [Update data link/Write data link] <Update data link>:`
/// then, to update, `Select objects or [Data link/all data linKs]:` (the tables picked,
/// those of one link, or every linked table read again from its file); to write,
/// `Select objects:` (the tables picked written back to their files).
class DataLinkUpdateUiCommand final : public ICommand {
public:
    std::string name() const override { return "DATALINKUPDATE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
    bool free_text() const override { return step_ == Step::LinkName; }

private:
    enum class Step : std::uint8_t { Option, Objects, LinkName };
    void after_select(CommandContext& ctx);
    SelectObjectsPhase select_;
    Step step_ = Step::Option;
    bool write_ = false;
    bool done_ = false;
};

class ImageFrameCommand final : public ICommand {
public:
    std::string name() const override { return "IMAGEFRAME"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// LAYOUT: Copy / Delete / New / Rename / Set / ? over the drawing's layouts.
class LayoutCommand final : public ICommand {
public:
    std::string name() const override { return "LAYOUT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Option, Name, NewName } state_ = State::Option;
    core::LayoutCommand::Op op_ = core::LayoutCommand::Op::New;
    bool set_ = false; ///< the Set option (switch), which is not a LayoutCommand op
    std::string name_;
    bool done_ = false;
};

/// MODEL: back to model space. PSPACE: to the last layout used (viewports: MSPACE).
class ModelSpaceCommand final : public ICommand {
public:
    explicit ModelSpaceCommand(bool to_paper) : to_paper_(to_paper) {}
    std::string name() const override { return to_paper_ ? "PSPACE" : "MODEL"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool to_paper_;
    bool done_ = false;
};

/// Asks for the corners of a viewport's boundary, straight or with arcs, as PLINE does: an arc
/// goes on in the direction of what is before it, or through a second point.
class ViewportOutlinePhase {
public:
    enum class Result : std::uint8_t { Continue, Done };
    void begin(CommandContext& ctx);
    Result input(CommandContext& ctx, const std::string& text);
    [[nodiscard]] const std::vector<core::Vec2>& points() const noexcept { return points_; }
    [[nodiscard]] const std::vector<double>& bulges() const noexcept { return bulges_; }

private:
    void ask(CommandContext& ctx);
    [[nodiscard]] double tangent_bulge(core::Vec2 to) const;
    std::vector<core::Vec2> points_;
    std::vector<double> bulges_; ///< one per side drawn so far
    bool arc_ = false;
    bool second_ = false; ///< the arc's second point is asked for
    std::optional<core::Vec2> through_;
};

/// MVIEW: a viewport on the layout from two corners (or Fit: the sheet inside a margin),
/// showing the whole model; ON / OFF / Scale / Center adjust a picked viewport.
class MviewCommand final : public ICommand {
public:
    std::string name() const override { return "MVIEW"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { First, Second, PickOnOff, PickScale, Scale, PickCenter, Center, LockMode, PickLock, Object, Outline };
    State state_ = State::First;
    ViewportOutlinePhase outline_;
    core::Vec2 first_{};
    core::Vec2 pick_{};
    int on_ = 1;
    bool done_ = false;
};

/// VPCLIP: another boundary for a layout viewport -- a closed object, a polygon -- or Delete,
/// back to a rectangle.
class VpclipUiCommand final : public ICommand {
public:
    std::string name() const override { return "VPCLIP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State : std::uint8_t { Viewport, Object, Outline };
    State state_ = State::Viewport;
    ViewportOutlinePhase outline_;
    core::Vec2 pick_{};
    bool done_ = false;
};

/// MSPACE: edit model space through a viewport (pick one, or double-click inside one).
class MspaceCommand final : public ICommand {
public:
    std::string name() const override { return "MSPACE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// VPORTS (-VPORTS, VIEWPORTS): tiled model-space viewports. 2 / 3 / 4 split the current
/// viewport (Horizontal / Vertical, and for three the side the large one takes); SIngle
/// keeps the current view in one viewport; Join merges two that share an edge; Save /
/// Restore / Delete / ? manage named configurations.
class VportsCommand final : public ICommand {
public:
    std::string name() const override { return "VPORTS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Option, Two, Three, SaveName, RestoreName, DeleteName, JoinDominant, JoinOther } state_ =
        State::Option;
    void prompt_option(CommandContext& ctx);
    void apply_split(CommandContext& ctx, const char* kind);
    std::size_t dominant_ = 0;
    bool done_ = false;
};

/// EATTEDIT: pick a block reference; its attribute values open in the Enhanced Attribute
/// Editor (a dialog, through the view). -ATTEDIT stays the command-line form.
class EatteditCommand final : public ICommand {
public:
    std::string name() const override { return "EATTEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// BATTMAN: the Block Attribute Manager (a dialog, through the view): a block's
/// attribute definitions -- edit, reorder, remove -- and sync its references.
class BattmanCommand final : public ICommand {
public:
    std::string name() const override { return "BATTMAN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// VPLAYER: layer visibility per viewport. Freeze / Thaw layers (named, or those of picked
/// objects) in the current viewport, all viewports or a selected one; Reset restores a
/// viewport's defaults; Newfrz creates layers frozen in every viewport; Vpvisdflt sets a
/// layer's default for new viewports; ? lists what each viewport freezes.
class VplayerCommand final : public ICommand {
public:
    std::string name() const override { return "VPLAYER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && state_ == State::SelectObjects; }

private:
    enum class State {
        Option,
        Layers,
        SelectObjects,
        Target,
        PickViewport,
        NewNames,
        DefaultLayers,
        DefaultValue
    } state_ = State::Option;
    void prompt_option(CommandContext& ctx);
    void ask_target(CommandContext& ctx);
    void finish(CommandContext& ctx, core::SetViewportLayerFreezeCommand::Target target,
                core::Vec2 pick);

    core::SetViewportLayerFreezeCommand::Op op_ = core::SetViewportLayerFreezeCommand::Op::Freeze;
    std::vector<std::string> names_;
    bool from_selection_ = false;
    bool default_mode_ = false; ///< the object selection feeds Vpvisdflt, not Freeze/Thaw
    bool done_ = false;
};

/// XREF (XR): ? / Attach or Overlay (a drawing file, insertion point, scale, rotation) /
/// Bind / Detach / Path / pAthtype / Reload / Type / Unload. An xref is a block that follows its file.
class XrefCommand final : public ICommand {
public:
    std::string name() const override { return "XREF"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Option, File, Point, Scale, Rotation, Name, BindType, NewPath, Mode } state_ = State::Option;
    enum class Op { Reload, Detach, Bind, Path, PathType, Type, Unload } op_ = Op::Reload; ///< what the name is asked for
    std::string name_;
    std::string path_;
    core::Vec2 pos_{};
    double scale_ = 1.0;
    bool overlay_ = false;
    bool done_ = false;
};

/// ATTDISP: show every attribute, hide every attribute, or let each keep its own mode.
class AttdispCommand final : public ICommand {
public:
    std::string name() const override { return "ATTDISP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// ATTEDIT (-ATTEDIT): change one attribute value (by tag, or all) of a block reference.
class AtteditCommand final : public ICommand {
public:
    std::string name() const override { return "ATTEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Value; } // the value may have spaces

private:
    enum class State { Pick, Tag, Value } state_ = State::Pick;
    core::Vec2 pick_{};
    std::string tag_;
    bool done_ = false;
};

/// WBLOCK (W): a block by name, or the whole drawing, written to a .musa file.
class WblockCommand final : public ICommand {
public:
    std::string name() const override { return "WBLOCK"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Name, Path } state_ = State::Name;
    std::string name_;
    bool done_ = false;
};

/// REGEN (RE): rebuild and republish the scene.
class RegenCommand final : public ICommand {
public:
    std::string name() const override { return "REGEN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// STYLE (ST, -STYLE): the command-line flow -- name (existing or new), font, fixed
/// height (0 = ask at TEXT), width factor, obliquing angle; backwards / upside-down /
/// vertical are reported as not supported. The style becomes current.
class StyleCommand final : public ICommand {
public:
    explicit StyleCommand(bool dialog = false) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "STYLE" : "-STYLE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Name, Font, Height, Width, Oblique, Backwards, Upside, Vertical };
    bool dialog_;
    State state_ = State::Name;
    core::TextStyle ts_{};
    bool done_ = false;
};

/// UNITS (UN, -UNITS): the command-line flow -- linear format and precision, angle
/// format and precision, direction of angle 0, clockwise -- stored with the drawing.
/// MLEADERALIGN (MLA): `Select multileaders:`, `Select multileader to align to or
/// [Options]:`, `Specify direction:` -- their text lined up along that direction.
class MLeaderAlignUiCommand final : public ICommand {
public:
    std::string name() const override { return "MLEADERALIGN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && step_ == Step::Select && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { Select, Base, Direction, Option, Spacing, First, Second };
    using Mode = core::MLeaderAlignCommand::Mode;
    void base_prompt(CommandContext& ctx);
    Step step_ = Step::Select;
    SelectObjectsPhase select_;
    core::Vec2 base_{};
    core::Vec2 first_{};
    bool done_ = false;
    static inline Mode s_mode_ = Mode::UseCurrent; ///< remembered, as AutoCAD does
    static inline double s_spacing_ = 0.0;
};

/// ALIGNSPACE (Express Tools, #77): `Specify first alignment point in model space:` and
/// `Specify second alignment point in model space or <continue>:` -- picked on the drawing
/// seen through a viewport -- then `Specify first alignment point in paper space:` and the
/// second: the viewport panned, and scaled, so the model's points fall on the sheet's.
class AlignSpaceUiCommand final : public ICommand {
public:
    std::string name() const override { return "ALIGNSPACE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Model1, Model2, Paper1, Paper2 };
    Step step_ = Step::Model1;
    core::AlignSpaceCommand cmd_{};
    bool done_ = false;
};

/// ARCTEXT (Express Tools, #77): `Select an arc:`, `Enter text:`, `Specify text height <..>:`,
/// `Specify position [Outward/Inward] <Outward>:`, `Specify alignment [Fit/Left/Right/Center]
/// <Fit>:` and `Specify offset from arc <0>:` -- the text along the arc, a character a text.
class ArcTextUiCommand final : public ICommand {
public:
    std::string name() const override { return "ARCTEXT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return step_ == Step::Text; }

private:
    enum class Step : std::uint8_t { Arc, Text, Height, Position, Align, Offset };
    Step step_ = Step::Arc;
    core::ArcTextCommand cmd_{};
    bool done_ = false;
    static inline double s_height_ = 2.5;
};

/// RTEXT (Express Tools, #77): `Enter an option [Style/Height/Rotation/File/Diesel] <File>:`
/// -- File: `Enter file name:`; Diesel: `Enter a DIESEL expression:` -- then `Specify start
/// point of RText:`. A multiline text whose text is the file's (read again when the file
/// changes) or the expression's value, as a field (`\AcDiesel` is AutoCAD's own).
class RTextCommand final : public ICommand {
public:
    std::string name() const override { return "RTEXT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return step_ == Step::File || step_ == Step::Diesel; }

private:
    enum class Step : std::uint8_t { Option, Style, Height, Rotation, File, Diesel, Point };
    void option_prompt(CommandContext& ctx);
    Step step_ = Step::Option;
    std::string field_;
    bool done_ = false;
    static inline double s_height_ = 2.5;
    static inline double s_rotation_ = 0.0;
};

/// SUPERHATCH (Express Tools, #77): `Enter a pattern type [Block/Wipeout/Select existing]
/// <Block>:`; Block: `Enter block name or [?]:`, `Specify block scale <1>:`, `Specify rotation
/// angle <0>:`; Select existing: `Select a block reference or an image:`; then `Specify an
/// internal point:` again and again until Enter -- each area filled with copies side by side.
class SuperHatchUiCommand final : public ICommand {
public:
    std::string name() const override { return "SUPERHATCH"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Type, Block, Scale, Rotation, Existing, Point };
    Step step_ = Step::Type;
    core::SuperHatchCommand cmd_{};
    bool done_ = false;
    static inline std::string s_block_;
    static inline double s_scale_ = 1.0;
};

/// LAYOUTMERGE (Express Tools, #77): `Enter layout name(s) to merge, separated by commas,
/// or [*] <*>:` and `Enter destination layout name or [Current] <Current>:` -- each layout's
/// objects onto the destination's sheet where they were, and the layout deleted.
class LayoutMergeCommand final : public ICommand {
public:
    std::string name() const override { return "LAYOUTMERGE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    std::vector<std::string> from_;
    bool asked_from_ = false;
    bool done_ = false;
};

/// MLEADERCOLLECT (#61): `Select multileaders:`, then `Specify collected multileader location
/// or [Vertical/Horizontal/Wrap] <Horizontal>:` -- the multileaders with the same block made
/// one, their blocks in a row, a column or rows (Wrap: `Specify wrap width or [Number]:`, then
/// the number of blocks a row), the first's leader to them. One undo step.
class MLeaderCollectCommand final : public ICommand {
public:
    std::string name() const override { return "MLEADERCOLLECT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && step_ == Step::Select && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Step : std::uint8_t { Select, Location, Wrap, Number };
    void location_prompt(CommandContext& ctx);
    Step step_ = Step::Select;
    SelectObjectsPhase select_;
    bool done_ = false;
    static inline std::uint8_t s_collect_ = 0; ///< 0 Horizontal, 1 Vertical, n Wrap: n a row
};

/// -DWGUNITS: the drawing's unit (`Unit for length <3>:` from Inches, Feet, Millimeters,
/// Centimeters, Decimeters, Meters), the display format and precision, and whether the
/// objects are scaled to the new unit (`Scale objects in current drawing to reflect change
/// in units? [Yes/No] <Yes>:`), as one step.
class DwgUnitsCommand final : public ICommand {
public:
    std::string name() const override { return "-DWGUNITS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Unit, Format, Precision, InsertScale, Match, Scale };
    void ask(CommandContext& ctx);
    Step step_ = Step::Unit;
    core::DrawingUnits units_{};
    std::uint8_t from_ = 0;
    bool done_ = false;
};

/// UNITS opens the Drawing Units dialog; -UNITS (or UNITS with no dialog) prints
/// AutoCAD's numbered format tables and asks `Enter choice, 1 to 5 <2>:` and the rest.
class UnitsCommand final : public ICommand {
public:
    explicit UnitsCommand(bool dialog = true) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "UNITS" : "-UNITS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Linear, LinearPrecision, Angular, AngularPrecision, Base, Clockwise };
    void prompts(CommandContext& ctx);
    bool dialog_;
    State state_ = State::Linear;
    core::DrawingUnits u_{};
    bool done_ = false;
};

/// INSUNITS: the drawing's insertion unit (0..20; AutoCAD's numbering).
class InsunitsCommand final : public ICommand {
public:
    std::string name() const override { return "INSUNITS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// SELECT: a "Select objects:" step on its own; the set stays for the next command
/// (and is what Previous recalls).
class SelectCommand final : public ICommand {
public:
    std::string name() const override { return "SELECT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// SELECTSIMILAR: objects of the same kind and properties as the selected ones
/// (SELECTSIMILARMODE says which properties count).
class SelectSimilarCommand final : public ICommand {
public:
    std::string name() const override { return "SELECTSIMILAR"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && selecting_; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
    inline static std::uint32_t s_mode_ = 130; ///< SELECTSIMILARMODE

private:
    void finish(CommandContext& ctx);
    SelectObjectsPhase select_;
    bool selecting_ = false;
    bool done_ = false;
};

/// SELECTSIMILARMODE: the bit sum (1 colour, 2 layer, 4 linetype, 8 linetype scale, 16
/// lineweight, 32 plot style, 64 object style, 128 name).
class SelectSimilarModeCommand final : public ICommand {
public:
    std::string name() const override { return "SELECTSIMILARMODE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// QSELECT and FILTER open the Quick Select dialog (FILTER with several conditions).
class QSelectCommand final : public ICommand {
public:
    explicit QSelectCommand(bool filter) : filter_(filter) {}
    std::string name() const override { return filter_ ? "FILTER" : "QSELECT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool filter_;
    bool done_ = false;
};

/// ISOLATEOBJECTS (0), HIDEOBJECTS (1) and UNISOLATEOBJECTS (2).
class IsolateCommand final : public ICommand {
public:
    explicit IsolateCommand(std::uint8_t mode) : mode_(mode) {}
    std::string name() const override {
        return mode_ == 0 ? "ISOLATEOBJECTS" : mode_ == 1 ? "HIDEOBJECTS" : "UNISOLATEOBJECTS";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && selecting_; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    std::uint8_t mode_;
    SelectObjectsPhase select_;
    bool selecting_ = false;
    bool done_ = false;
};

/// The selection system variables (PICKBOX, PICKFIRST, PICKADD, PICKAUTO, PICKDRAG,
/// HIGHLIGHT, SELECTIONPREVIEW, SELECTIONCYCLING): `Enter new value for X <current>:`,
/// kept by the viewport.
class SelectionSettingCommand final : public ICommand {
public:
    explicit SelectionSettingCommand(std::string var) : var_(std::move(var)) {}
    std::string name() const override { return var_; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    std::string var_;
    bool done_ = false;
};

/// CELTSCALE, PSLTSCALE and MSLTSCALE as system variables.
class LtscaleVarCommand final : public ICommand {
public:
    explicit LtscaleVarCommand(std::string var) : var_(std::move(var)) {}
    std::string name() const override { return var_; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    std::string var_;
    bool done_ = false;
};

/// CANNOSCALE: `Enter new value for CANNOSCALE <"1:1">:`, a scale such as 1:50.
class AnnotationScaleCommand final : public ICommand {
public:
    std::string name() const override { return "CANNOSCALE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// AUDIT: "Fix any errors detected? [Yes/No] <N>:" then the engine's report.
class AuditDrawingCommand final : public ICommand {
public:
    std::string name() const override { return "AUDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// DONUT (DO): inside diameter, outside diameter, then centres until Enter. Drawn as a
/// SOLID hatch with two circular loops (an inside diameter of 0 gives a filled disc):
/// the polyline-with-width AutoCAD uses has no counterpart here yet.
class DonutCommand final : public ICommand {
public:
    std::string name() const override { return "DONUT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// A diameter is typed, or shown by two points (InnerSecond / OuterSecond).
    enum class State { Inner, InnerSecond, Outer, OuterSecond, Center } state_ = State::Inner;
    inline static double s_inner_ = 0.5;
    inline static double s_outer_ = 1.0;
    double inner_ = 0.5;
    double outer_ = 1.0;
    core::Vec2 first_{};
    bool done_ = false;
    void take_inner(CommandContext& ctx, double v);
    void take_outer(CommandContext& ctx, double v);
};

/// FILL (`Enter mode [ON/OFF] <ON>:`) and FILLMODE (`Enter new value for FILLMODE <1>:`):
/// whether wide polylines, solids and hatches are filled.
class FillCommand final : public ICommand {
public:
    explicit FillCommand(bool sysvar) : sysvar_(sysvar) {}
    std::string name() const override { return sysvar_ ? "FILLMODE" : "FILL"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool sysvar_ = false;
    bool done_ = false;
};

/// PLINEWID: `Enter new value for PLINEWID <0.0000>:` -- the width new polylines start with.
class PlinewidCommand final : public ICommand {
public:
    std::string name() const override { return "PLINEWID"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// VIEW (V): Save / Restore / Delete / ? / Window, on the drawing's named-view table.
/// Orthographic and Ucs are reported as not applicable (2D).
class ViewCommand final : public ICommand {
public:
    /// `dialog`: VIEW opens the View Manager where there is one; -VIEW always asks here.
    explicit ViewCommand(bool dialog = false) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "VIEW" : "-VIEW"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Option, SaveName, RestoreName, DeleteName, WinFirst, WinSecond, WinName };
    bool dialog_ = false;
    State state_ = State::Option;
    core::Vec2 w0_{};
    core::Vec2 w1_{};
    bool done_ = false;
};

/// GROUP (G): "Select objects or [Name/Description]:", Enter makes the selection a group
/// (unnamed groups are "*A1", "*A2", ... as in AutoCAD). Group creation is not on the
/// undo stack (it changes no geometry); UNGROUP reverses it.
class GroupCommand final : public ICommand {
public:
    std::string name() const override { return "GROUP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Description; } // a description may have spaces
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }

private:
    enum class State { Select, Name, Description } state_ = State::Select;
    std::string name_;
    std::string description_;
    bool done_ = false;
};

/// -GROUP: `[?/Order/Add/Remove/Explode/REName/Selectable/Create] <Create>`.
class DashGroupCommand final : public ICommand {
public:
    std::string name() const override { return "-GROUP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Description; } // a description may have spaces
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State { Option, Name, NewName, Description, Selectable, From, To, Select };
    void prompt_option(CommandContext& ctx);
    void finish_select(CommandContext& ctx);
    State state_ = State::Option;
    char op_ = 'C'; ///< ?, O, A, R, E, N (rename), S, C
    std::string name_;
    std::string text_;
    int from_ = 0;
    bool done_ = false;
    SelectObjectsPhase select_;
};

/// GROUPEDIT: `Select group or [Name]:` then `[Add objects/Remove objects/REName]`.
class GroupEditCommand final : public ICommand {
public:
    std::string name() const override { return "GROUPEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State { Pick, Name, Option, NewName, Select };
    void prompt_option(CommandContext& ctx);
    State state_ = State::Pick;
    core::GroupEditCommand cmd_{};
    bool done_ = false;
    SelectObjectsPhase select_;
};

/// UNGROUP: pick a member (or give a name) to dissolve the group.
class UngroupCommand final : public ICommand {
public:
    std::string name() const override { return "UNGROUP"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool by_name_ = false;
    bool done_ = false;
};

/// PICKSTYLE: 1 = picking a group member selects its whole group, 0 = members only.
class PickStyleCommand final : public ICommand {
public:
    std::string name() const override { return "PICKSTYLE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// XLINE (AutoCAD XL) and RAY: construction lines. XLINE offers Hor/Ver/Ang/Bisect and
/// the default two-point form (all repeat until Enter); Offset is deferred (it needs a
/// picked reference, noted in docs/COMMANDS.md). RAY is start point + through points.
class XlineCommand final : public ICommand {
public:
    /// `ray` = the RAY command (semi-infinite from the start point).
    explicit XlineCommand(bool ray = false) : ray_(ray) {}

    std::string name() const override { return ray_ ? "RAY" : "XLINE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State {
        First, Through, Angle, BisectVertex, BisectStart, BisectEnd,
        RefLine, RefAngle, OffsetDist, OffsetLine, OffsetSide
    };
    void emit(CommandContext& ctx, core::Vec2 base, core::Vec2 dir);
    void preview(CommandContext& ctx, int mode);
    inline static double s_offset_ = 0.0; ///< XLINE Offset's last distance (0 = Through)
    core::Vec2 ref_pick_{};
    core::Vec2 offset_pick_{};

    bool ray_ = false;
    State state_ = State::First;
    core::Vec2 root_{};       ///< the through-point family's fixed point (XLINE) or start (RAY)
    core::Vec2 bvertex_{};
    core::Vec2 bstart_{};
    double angle_ = 0.0;      ///< radians, for the Ang option
    int mode_ = 0;            ///< 0 = two-point/through, 1 = horizontal, 2 = vertical, 3 = angle
    bool done_ = false;
};

/// REVCLOUD (AutoCAD). Arc length, Object (with Reverse direction), Rectangular,
/// Polygonal, and Freehand: a press and drag draws the cloud along the cursor (closed when
/// it ends back near its start), or the path is clicked point by point and Enter closes
/// it. Style: Normal or Calligraphy. Modify redraws a stretch of a cloud: the vertex nearest
/// the pick starts it, the points follow and Enter brings it back at the vertex nearest the
/// last, and a closed one asks which side to erase. The lobes come from
/// core::polyline_ops::revcloud_from_path, so an Object conversion and a drawn cloud
/// produce identical arcs.
class RevcloudCommand final : public ICommand {
public:
    std::string name() const override { return "REVCLOUD"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    /// Freehand: a press and drag from the first point draws the cloud along the cursor.
    bool wants_freehand() const override { return !done_ && s_type_ == 2 && state_ == State::Main; }
    void freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) override;

private:
    enum class State {
        Main,
        ArcMin,
        ArcMax,
        RectFirst,
        RectSecond,
        PathNext,
        ObjectPick,
        ObjectReverse,
        Style,
        ModifyPick,
        ModifyNext,
        ModifySide,
        ModifyReverse,
    };
    void main_prompt(CommandContext& ctx);
    void submit_modify(CommandContext& ctx, bool reverse);
    void emit_cloud(CommandContext& ctx, const std::vector<core::Vec2>& path, bool closed);
    [[nodiscard]] double arc_len() const { return 0.5 * (min_arc_ + max_arc_); }

    inline static double s_min_arc_ = 0.5; ///< session defaults, as AutoCAD keeps them
    inline static double s_max_arc_ = 0.5;
    inline static int s_type_ = 2;            ///< 0 Rectangular, 1 Polygonal, 2 Freehand
    inline static bool s_calligraphy_ = false; ///< the Calligraphy style
    double min_arc_ = s_min_arc_;
    double max_arc_ = s_max_arc_;
    State state_ = State::Main;
    core::Vec2 first_{};
    std::vector<core::Vec2> path_;
    bool modify_closed_ = true; ///< Modify: the polyline picked is closed (asks for a side)
    core::Vec2 side_{};
    bool done_ = false;
};

/// MLINE (ML): `Current settings: Justification = Top, Scale = 20.00, Style = STANDARD`, then
/// `Specify start point or [Justification/Scale/STyle]:`, the next points (`[Undo]`, `[Close/Undo]`
/// from the third) and Enter. The multiline is drawn at the cursor as it will be. Justification,
/// Scale and STyle set CMLJUST, CMLSCALE and CMLSTYLE.
class MlineCommand final : public ICommand {
public:
    std::string name() const override { return "MLINE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class Step : std::uint8_t { Points, Justification, Scale, Style };
    void settings(CommandContext& ctx);
    void prompt(CommandContext& ctx);
    void finish(CommandContext& ctx, bool closed);
    Step step_ = Step::Points;
    std::vector<core::Vec2> points_;
    core::MLineSettings set_{};
    bool done_ = false;
};

/// MLEDIT (the Multilines Edit Tools, chosen from a list) and -MLEDIT (`Enter mline editing
/// option [CC/OC/MC/CT/OT/MT/CJ/AV/DV/CS/CA/WA]:`): the crosses and tees (`Select first mline:`,
/// `Select second mline:`), Corner Joint, Add Vertex and Delete Vertex (`Select mline:`), Cut
/// Single, Cut All and Weld All (`Select mline:`, `Select second point:`), again and again until
/// Enter; Undo takes the last one back.
class MleditCommand final : public ICommand {
public:
    explicit MleditCommand(bool dash) : dash_(dash) {}
    std::string name() const override { return dash_ ? "-MLEDIT" : "MLEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    void ask(CommandContext& ctx);
    bool choose(CommandContext& ctx, const std::string& option);
    bool dash_ = false;
    int tool_ = -1; ///< core::MLineEditCommand::Op, -1 while not chosen
    bool second_ = false;
    core::Vec2 first_{};
    std::vector<std::uint64_t> groups_; ///< each edit's undo group (Undo)
    bool done_ = false;
};

/// EXPLODE (AutoCAD X). "Select objects:" then Enter, or a pre-selected set; the engine
/// decides what each kind becomes and reports what it could not break.
class ExplodeCommand final : public ICommand {
public:
    /// `burst`: BURST, whose blocks' attributes become their values as text.
    explicit ExplodeCommand(bool burst = false) : burst_(burst) {}
    std::string name() const override { return burst_ ? "BURST" : "EXPLODE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    bool burst_ = false;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// POLYGON (AutoCAD POL). A regular n-gon, committed as an ordinary closed polyline.
///
/// Follows AutoCAD's two ways of sizing one: about a CENTRE, where the cursor distance
/// is either the circumradius (Inscribed) or the apothem (Circumscribed), or by one
/// EDGE, where two picks give a side and the polygon is built to its left.
class PolygonCommand final : public ICommand {
public:
    std::string name() const override { return "POLYGON"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Sides, Center, Fit, Radius, Edge1, Edge2 };
    void refresh_preview(CommandContext& ctx);

    State state_ = State::Sides;
    inline static int s_sides_ = 4;       ///< POLYSIDES: the last side count
    inline static bool s_inscribed_ = true;
    int sides_ = s_sides_;
    bool inscribed_ = s_inscribed_;
    core::Vec2 center_{};
    core::Vec2 edge1_{};
    bool done_ = false;
};

/// POINT (AutoCAD PO). Places a POINT entity at each pick and keeps going until Esc,
/// which is what AutoCAD does -- points are almost always placed in groups.
class PointCommand final : public ICommand {
public:
    std::string name() const override { return "POINT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// MULTIPLE: `Enter command name to repeat:`, then that command again and again until Esc.
class MultipleCommand final : public ICommand {
public:
    std::string name() const override { return "MULTIPLE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void hover(CommandContext& ctx, std::optional<core::EntityKind> kind) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && sub_ && sub_->in_selection_phase(); }
    bool selection_removing() const override { return sub_ && sub_->selection_removing(); }
    void selection_gesture(CommandContext& ctx) override;
    bool wants_selection() const override { return sub_ && sub_->wants_selection(); }
    bool wants_freehand() const override { return sub_ && sub_->wants_freehand(); }
    void freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) override;
    bool free_text() const override { return sub_ && sub_->free_text(); }

private:
    void again(CommandContext& ctx);
    std::string alias_;
    std::unique_ptr<ICommand> sub_;
    bool done_ = false;
};

/// PDMODE and PDSIZE (`Enter new value for PDMODE <0>:`), and PTYPE, which asks both.
class PointDisplayCommand final : public ICommand {
public:
    enum class Var : std::uint8_t { Mode, Size, Both };
    explicit PointDisplayCommand(Var v) : var_(v) {}
    std::string name() const override { return var_ == Var::Mode ? "PDMODE" : var_ == Var::Size ? "PDSIZE" : "PTYPE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    void ask_size(CommandContext& ctx);
    Var var_;
    bool sizing_ = false;
    std::uint8_t mode_ = 0;
    bool done_ = false;
};

/// INSUNITSDEFSOURCE / INSUNITSDEFTARGET: `Enter new value for INSUNITSDEFSOURCE <4>:` (an
/// INSUNITS code, 0 to 24) -- the units a unitless drawing inserted or attached is taken
/// to be in, and those this drawing is taken to be in when it is unitless.
class UnitsDefaultCommand final : public ICommand {
public:
    explicit UnitsDefaultCommand(bool target) : target_(target) {}
    std::string name() const override { return target_ ? "INSUNITSDEFTARGET" : "INSUNITSDEFSOURCE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    bool target_;
    bool done_ = false;
    inline static int s_source_ = 4;
    inline static int s_target_ = 4;
};

/// TEXTSIZE: `Enter new value for TEXTSIZE <2.5000>:` -- the height TEXT offers.
class TextSizeCommand final : public ICommand {
public:
    std::string name() const override { return "TEXTSIZE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// BASE: `Enter base point <0.0000,0.0000,0.0000>:` -- the drawing's insertion base point
/// (INSBASE): where it sits on the cursor when inserted into another drawing as a block,
/// or attached as an xref.
class BaseCommand final : public ICommand {
public:
    std::string name() const override { return "BASE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override {
        ctx.echo("*Cancel*");
        done_ = true;
    }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// LIMITS: `Specify lower left corner or [ON/OFF] <0.0000,0.0000>:`, then the upper right.
class LimitsCommand final : public ICommand {
public:
    std::string name() const override { return "LIMITS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool second_ = false;
    core::Vec2 lower_{};
    bool done_ = false;
};

/// DIVIDE and MEASURE (AutoCAD DIV / ME). Both pick a curve and then place POINT marks
/// along it; they differ only in whether the second answer is a segment COUNT or a
/// segment LENGTH, so they share one state machine.
class DivideCommand final : public ICommand {
public:
    /// `measure` false = DIVIDE (into N equal parts), true = MEASURE (every N units).
    explicit DivideCommand(bool measure = false) : measure_(measure) {}

    std::string name() const override { return measure_ ? "MEASURE" : "DIVIDE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Pick, Amount, BlockName, BlockAlign };
    bool measure_ = false;
    State state_ = State::Pick;
    core::Vec2 pick_{};
    std::string block_; ///< [Block]
    bool align_ = true;
    void amount_prompt(CommandContext& ctx);
    bool done_ = false;
};

/// ARRAY (AR), ARRAYRECT, ARRAYPOLAR and ARRAYPATH, as AutoCAD asks them: the array is
/// drawn at once with its defaults (4 columns and 3 rows; 6 items round a full turn; items
/// along the whole path), and `Select grip to edit array or [...]` changes it option by
/// option, the preview following, until eXit or Enter makes it. The items are separate
/// copies (an associative array object is not there yet). -ARRAY is ArrayClassicCommand.
class ArrayCommand final : public ICommand {
public:
    enum class Type { Ask, Rect, Polar, Path };
    explicit ArrayCommand(Type type = Type::Ask) : type_(type) {}
    std::string name() const override {
        return type_ == Type::Rect ? "ARRAYRECT" : type_ == Type::Polar ? "ARRAYPOLAR" : type_ == Type::Path ? "ARRAYPATH" : "ARRAY";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool wants_selection() const override { return false; }
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;
    /// ARRAYASSOCIATIVITY: whether ARRAY makes one associative array or separate copies.
    static bool& associativity() noexcept { return s_associative_; }

private:
    inline static bool s_associative_ = true;
    enum class State { Select, Type, Center, PathPick, Main, Ask };
    /// The questions an option asks, in turn.
    enum class Q {
        Assoc, Base, Cols, Rows, ColSpace, RowSpace, ColTotal, RowTotal, RowElev, Levels, LevelSpace,
        LevelTotal, Items, AngleBetween, Fill, RotItems, ItemRows, ItemRowSpace, ItemRowTotal, Method, PathSpace,
        PathItems, PathDivideItems, Align, ZDir, Tangent, Tangent2, CellCorner1, CellCorner2, Expression,
    };
    void begin(CommandContext& ctx);
    void begin_type(CommandContext& ctx);
    void main_prompt(CommandContext& ctx);
    void ask(CommandContext& ctx, std::vector<Q> qs);
    void ask_next(CommandContext& ctx);
    void answer(CommandContext& ctx, const std::string& text);
    void preview(CommandContext& ctx);
    void finish(CommandContext& ctx);
    [[nodiscard]] double angle_between() const;
    /// The path array as it stands, for the preview and the result alike.
    [[nodiscard]] core::ArrayPathCommand path_command(CommandContext& ctx) const;
    [[nodiscard]] std::string len(CommandContext& ctx, double v) const;

    Type type_ = Type::Ask;
    State state_ = State::Select;
    SelectObjectsPhase select_;
    std::vector<Q> queue_;
    std::optional<Q> expression_for_; ///< Expression: the question it answers
    // Rectangular
    int cols_ = 4;
    int rows_ = 3;
    double dx_ = 0.0;
    double dy_ = 0.0;
    bool auto_spacing_ = true; ///< dx_/dy_ not known yet: the engine's 1.5 x the selection
    int levels_ = 1;
    double level_space_ = 1.0;
    core::Vec2 cell1_{};
    // Polar
    core::Vec2 center_{};
    bool center_set_ = false;
    int items_ = 6;
    double fill_ = 360.0; ///< degrees, + counter-clockwise
    bool rotate_ = true;
    int item_rows_ = 1; ///< rows of a polar array (rings) or a path array (along the path)
    double item_row_space_ = 0.0;
    // Path
    core::Vec2 path_pick_{};
    bool measure_ = true;
    double path_space_ = 0.0;
    bool path_auto_ = true;
    int path_items_ = 0; ///< 0: as many as the path holds (Measure); Divide makes at least 2
    bool align_ = true;
    core::Vec2 tangent_from_{};       ///< Tangent direction's first point
    std::optional<double> tangent_{}; ///< ... and the direction to its second; none: Normal
    std::optional<core::Vec2> base_{};
    bool done_ = false;
};

/// ARRAYEDIT: the numbers of an associative array, one option at a time, and [Source], which
/// opens its objects in the Block Editor.
class ArrayEditCommand final : public ICommand {
public:
    std::string name() const override { return "ARRAYEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool wants_selection() const override { return false; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }

private:
    enum class Q { Main, First, Spacing, Total, Between, Fill, Rows, RowSpacing, RowTotal, Method, Turn };
    void begin(CommandContext& ctx);
    void ask(CommandContext& ctx, Q q);
    void set(CommandContext& ctx, std::size_t parameter, double value);
    void answer(CommandContext& ctx, const std::string& t);
    SelectObjectsPhase select_;
    core::SelectedArray array_;
    Q q_ = Q::Main;
    bool done_ = false;
};

/// -ARRAY, AutoCAD's classic prompts: `Enter the type of array [Rectangular/Polar] <R>:`;
/// rectangular asks the rows (---) and columns (|||) and their distances (or a unit cell),
/// polar the centre, the number of items, the angle to fill (or the angle between items)
/// and whether the items turn. No preview, no path: those are ARRAY's.
class ArrayClassicCommand final : public ICommand {
public:
    std::string name() const override { return "-ARRAY"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool wants_selection() const override { return false; }
    bool in_selection_phase() const override { return !done_ && state_ == State::Select; }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State { Select, Type, Rows, Cols, RowSpace, CellCorner, ColSpace, Center, Base, Items, Fill, Between, Rotate };
    void begin(CommandContext& ctx);
    void make_rect(CommandContext& ctx);
    SelectObjectsPhase select_;
    State state_ = State::Select;
    int rows_ = 1;
    int cols_ = 1;
    double row_space_ = 0.0;
    double col_space_ = 0.0;
    core::Vec2 corner_{};
    core::Vec2 center_{};
    std::optional<core::Vec2> base_; ///< Base: the point of the objects that goes round
    int items_ = 0;       ///< 0: not given (Enter), the angle between items decides
    double fill_ = 360.0; ///< degrees
    bool done_ = false;
};

/// EXTEND: every pick is its own undo step and `Undo` takes the last one back.

class FilletCommand final : public ICommand {
public:
    std::string name() const override { return "FILLET"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    /// FILLETRAD, and TRIMMODE -- which CHAMFER shares, as in AutoCAD.
    static double& filletrad() noexcept { return s_radius_; }
    static bool& trimmode() noexcept { return s_trim_; }

private:
    /// AutoCAD's flow: `Select first object or [Undo/Polyline/Radius/Trim/Multiple]:`, then
    /// `Select second object or shift-select to apply corner or [Radius]:`. The radius and
    /// the Trim mode are kept for the session (FILLETRAD, TRIMMODE).
    enum class State : std::uint8_t { First, Second, Radius, TrimMode, Polyline };
    State state_ = State::First;
    State return_ = State::First; ///< where a [Radius] sub-step goes back to
    inline static double s_radius_ = 0.0;
    inline static bool s_trim_ = true;
    bool multiple_ = false;
    std::uint64_t last_group_ = 0; ///< the last fillet of this run, for [Undo]
    core::Vec2 pick1_{};
    bool done_ = false;
    void prompt_first(CommandContext& ctx);
    void after_fillet(CommandContext& ctx);
};

class ChamferCommand final : public ICommand {
public:
    std::string name() const override { return "CHAMFER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    /// CHAMFERA and CHAMFERB (the distances), CHAMFERC (the length) and CHAMFERD (the angle).
    static double& chamfera() noexcept { return s_dist1_; }
    static double& chamferb() noexcept { return s_dist2_; }
    static double& chamferc() noexcept { return s_length_; }
    static double& chamferd() noexcept { return s_angle_; }
    /// CHAMMODE: 0 the Distance method, 1 the Angle method.
    static bool& chammode() noexcept { return s_angle_method_; }

private:
    /// AutoCAD's flow: `Select first line or [Undo/Polyline/Distance/Angle/Trim/mEthod/
    /// Multiple]:`, then `Select second line or shift-select to apply corner or
    /// [Distance/Angle/Method]:`. The distances, the length and angle, the method and the
    /// Trim mode are kept for the session (CHAMFERA/B/C/D, CHAMMODE, TRIMMODE).
    enum class State : std::uint8_t {
        First, Second, Dist1, Dist2, AngleLen, AngleVal, Method, TrimMode, Polyline
    };
    State state_ = State::First;
    State return_ = State::First;
    inline static double s_dist1_ = 0.0;
    inline static double s_dist2_ = 0.0;
    inline static double s_length_ = 0.0;
    inline static double s_angle_ = 0.0; ///< degrees
    inline static bool s_angle_method_ = false;
    static bool& s_trim() noexcept { return FilletCommand::trimmode(); } ///< TRIMMODE, shared with FILLET
    bool multiple_ = false;
    std::uint64_t last_group_ = 0;
    core::Vec2 pick1_{};
    bool done_ = false;
    [[nodiscard]] double dist1() const;
    [[nodiscard]] double dist2() const;
    [[nodiscard]] double angle() const; ///< the Angle method's (radians), else -1
    void prompt_first(CommandContext& ctx);
    void after_chamfer(CommandContext& ctx);
};

// --- Annotation (Phase 13) -------------------------------------------------

class TextCommand final : public ICommand {
public:
    /// TEXTSIZE: the height TEXT offers (the last one used), also set from Annotate's
    /// text-height field and by the TEXTSIZE variable.
    [[nodiscard]] static double text_size() noexcept { return s_height_; }
    static void set_text_size(double h) noexcept {
        if (h > 0.0) {
            s_height_ = h;
        }
    }
    std::string name() const override { return "TEXT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// AutoCAD's flow: `Specify start point of text or [Justify/Style]:` (a justification
    /// may be typed here too), the point its justification asks for (two for Align and
    /// Fit), `Specify height <last>:` and `Specify rotation angle of text <last>:` (a
    /// value or a point; remembered), then the text line after line -- each Enter starts
    /// the next line under the last, an empty line ends the command.
    enum class State { Point, Justify, Style, Second, Height, Rotation, Content } state_ = State::Point;
    inline static double s_height_ = 2.5;   ///< TEXTSIZE
    inline static double s_rotation_ = 0.0; ///< the last rotation
    inline static std::uint8_t s_justify_ = 0;
    core::Vec2 pos_{};
    core::Vec2 align_{};
    std::uint8_t justify_ = s_justify_;
    double height_ = s_height_;
    double rotation_ = s_rotation_;
    bool turned_ = false; ///< `rotation_` has the UCS's angle in it
    std::string style_;         ///< the text style's name ("" = Standard)
    double style_factor_ = 1.0; ///< its width factor, for the line shown while typed
    bool vertical_ = false;     ///< its letters go downwards: the angle offered is 270
    bool fixed_height_ = false; ///< the style fixes the height: no height prompt
    bool annotative_ = false;   ///< the style is annotative: the height asked is the one on paper
    int lines_ = 0;
    bool done_ = false;
    void read_style(CommandContext& ctx);
    void prompt_point(CommandContext& ctx);
    void after_point(CommandContext& ctx);
    void prompt_height(CommandContext& ctx);
    void prompt_rotation(CommandContext& ctx);
    void begin_content(CommandContext& ctx);
    void show_line(CommandContext& ctx);

public:
    bool free_text() const override { return !done_ && state_ == State::Content; }
};

/// JUSTIFYTEXT, SCALETEXT and TXT2MTXT: `Select objects:`, then what the tool asks.
class TextToolCommand final : public ICommand {
public:
    enum class Tool : std::uint8_t { Justify, Scale, ToMText };
    explicit TextToolCommand(Tool tool) : tool_(tool) {}
    std::string name() const override {
        return tool_ == Tool::Justify ? "JUSTIFYTEXT" : tool_ == Tool::Scale ? "SCALETEXT" : "TXT2MTXT";
    }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && state_ == State::Select && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State { Select, Justify, Base, Height, Match, Factor, RefLength, RefNew } state_ = State::Select;
    inline static std::uint8_t s_justify_ = 0;
    inline static double s_height_ = 2.5;
    inline static double s_factor_ = 2.0;
    Tool tool_;
    SelectObjectsPhase select_;
    std::uint8_t base_ = 0;
    double ref_ = 1.0;
    bool done_ = false;
    void selected(CommandContext& ctx);
    void prompt_height(CommandContext& ctx);
    void scale(CommandContext& ctx, std::uint8_t mode, double value, core::Vec2 pick = {});
};

/// DIMLINEAR / DIMALIGNED share one state machine, parameterised by type/name.
class LinearDimensionCommand final : public ICommand {
public:
    LinearDimensionCommand(core::DimType type, std::string name)
        : type_(type), name_(std::move(name)) {}
    std::string name() const override { return name_; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Text; } // the dimension text may have spaces

private:
    // Two points (First -> Second) or an object (Enter at the first prompt, or the
    // [Object] keyword: SelectObj), then Place with its options: Text asks for the
    // text, Rotated for the angle (a value, or two points: Rotation -> Rotation2).
    enum class State { First, Second, SelectObj, Place, Text, TextAngle, Rotation, Rotation2 } state_ = State::First;
    double text_angle_ = 0.0; ///< Angle: radians; 0 = along the dimension line
    void enter_place(CommandContext& ctx);
    void place_prompt(CommandContext& ctx);
    void show_preview(CommandContext& ctx) const;
    void place(CommandContext& ctx, core::Vec2 at);
    core::DimType type_;
    std::string name_;
    core::Vec2 a_{};
    core::Vec2 b_{};
    core::Vec2 obj_pick_{};
    bool object_ = false;      ///< placing a dimension of the selected object
    bool angle_fixed_ = false; ///< Horizontal / Vertical / Rotated chose the angle
    double angle_ = 0.0;       ///< ... this one (radians)
    core::Vec2 angle_from_{};  ///< Rotated by two points: the first
    std::string text_;         ///< the text typed at Text / Mtext ("" = the measurement)
    bool done_ = false;
};

/// DIMRADIUS / DIMDIAMETER: select a circle or arc, then place the dimension line.
/// The value comes from the entity's own centre + radius (object-aware).
class RadialDimensionCommand final : public ICommand {
public:
    RadialDimensionCommand(core::DimType type, std::string name)
        : type_(type), name_(std::move(name)) {}
    std::string name() const override { return name_; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return typing_; }

private:
    enum class State { Select, Place } state_ = State::Select;
    core::DimType type_;
    std::string name_;
    core::Vec2 obj_pick_{};
    std::string text_;   ///< typed at Mtext / Text ("" = the measurement)
    bool typing_ = false; ///< the next input is that text
    bool angling_ = false;    ///< the next input is the text's angle (Angle)
    double text_angle_ = 0.0; ///< radians; 0 = as the dimension lays it out
    bool done_ = false;
};

/// DIMORDINATE (DOR): a feature point, then the leader endpoint; the datum axis is
/// chosen from the leader's direction (a mostly vertical leader measures X), or forced
/// with [Xdatum/Ydatum]; Mtext / Text type the text (Angle is not there yet).
class OrdinateDimensionCommand final : public ICommand {
public:
    std::string name() const override { return "DIMORDINATE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return typing_; }

private:
    enum class State { Feature, End } state_ = State::Feature;
    core::Vec2 feature_{};
    int forced_ = -1; ///< -1 auto, 0 X datum, 1 Y datum
    std::string text_;
    bool typing_ = false;
    bool angling_ = false;
    double text_angle_ = 0.0;
    bool done_ = false;
};

/// DIMJOGGED (DJO): select an arc or circle, give the centre location override, the
/// dimension line location, then the jog location -- AutoCAD's four steps.
class JoggedDimensionCommand final : public ICommand {
public:
    std::string name() const override { return "DIMJOGGED"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return typing_; }

private:
    enum class State { Select, Override, Place, Jog } state_ = State::Select;
    core::Vec2 obj_pick_{};
    core::Vec2 override_{};
    core::Vec2 place_{};
    std::string text_;
    bool typing_ = false;
    bool angling_ = false;
    double text_angle_ = 0.0;
    bool done_ = false;
};

/// DIMARC (DAR): select an arc or a polyline arc segment, then place the dimension
/// arc; the value is the true arc length. Mtext / Text type the text; Partial, Leader
/// and Angle are not there yet.
class ArcLengthDimensionCommand final : public ICommand {
public:
    std::string name() const override { return "DIMARC"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return typing_; }

private:
    enum class State { Select, Place, Partial1, Partial2 } state_ = State::Select;
    core::Vec2 obj_pick_{};
    std::string text_;
    bool typing_ = false;
    bool angling_ = false;
    double text_angle_ = 0.0;
    bool leader_ = false;                       ///< [Leader]
    std::optional<core::Vec2> partial_from_{};  ///< [Partial]: the part of the arc
    std::optional<core::Vec2> partial_to_{};
    void place_prompt(CommandContext& ctx);
    bool done_ = false;
};

/// DIMANGULAR: select two lines (or polyline edges); the angle is read from the
/// entities' directions (object-aware).
class AngularDimensionCommand final : public ICommand {
public:
    std::string name() const override { return "DIMANGULAR"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Text; }

private:
    // Select (an arc, a circle, a line, or Enter for the vertex) -> Line2 / CircleEnd, or
    // Vertex -> First -> Second; then Place, with Text and Quadrant on the way.
    enum class State { Select, Line2, CircleEnd, Vertex, First, Second, Place, Text, TextAngle, Quadrant } state_ = State::Select;
    double text_angle_ = 0.0; ///< Angle: radians; 0 = upright on the arc
    void place_prompt(CommandContext& ctx);
    void show_preview(CommandContext& ctx) const;
    core::Vec2 pick1_{};
    core::Vec2 pick2_{};
    bool points_ = false;     ///< three points (vertex, endpoints) rather than an object
    core::Vec2 vertex_{};
    core::Vec2 end1_{};
    core::Vec2 end2_{};
    std::optional<core::Vec2> quadrant_{};
    std::string text_;
    bool done_ = false;
};

/// DIM (#57): AutoCAD's one command for every dimension, one after another until Enter.
/// An object picked is dimensioned by its kind -- a line aligned (a second line picked at
/// the placement prompt makes it angular), a circle by its diameter, an arc by its radius --
/// two points linearly; the dimension the hovered object would get is previewed. Angular,
/// Baseline, Continue and Ordinate run those commands; aliGn and Distribute arrange
/// dimensions already drawn; Layer sets DIMLAYER; Undo takes the last dimension back. The
/// kinds are the dimension commands themselves, run inside DIM.
class DimCommand final : public ICommand {
public:
    std::string name() const override { return "DIM"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void hover(CommandContext& ctx, std::optional<core::EntityKind> kind) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return sub_ && sub_->free_text(); }
    bool in_selection_phase() const override {
        return !done_ && (sub_ ? sub_->in_selection_phase() : select_.active());
    }
    bool selection_removing() const override { return sub_ ? sub_->selection_removing() : select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class State : std::uint8_t { Main, AlignBase, DistMethod, DistOffset, DistBase, Select, Layer };
    void prompt(CommandContext& ctx);
    void begin(CommandContext& ctx, std::unique_ptr<ICommand> sub);
    void after_sub(CommandContext& ctx);
    void arrange(CommandContext& ctx);
    State state_ = State::Main;
    std::unique_ptr<ICommand> sub_;
    bool sub_from_line_ = false;       ///< sub_ is placing a line's dimension (a second line: angular)
    core::Vec2 line_pick_{};
    int made_ = 0;                     ///< dimensions this run, for Undo
    bool align_ = true;                ///< the selection step is aliGn (else Distribute)
    bool equal_ = true;                ///< Distribute Equal (else Offset)
    double offset_ = 3.75;
    core::Vec2 base_{};
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// LEADER: pick the arrow tip, the landing point, then enter the label.
/// LEADER: `Specify leader start point:`, `Specify next point:`, then `Specify next point or
/// [Annotation/Format/Undo] <Annotation>:` until Enter; `Enter first line of annotation text
/// or <options>:` and the next lines until Enter (the options: `[Tolerance/Copy/Block/None/
/// Mtext]`). Two points make a leader with its text at the second; more, a multileader.
class LeaderCommand final : public ICommand {
public:
    std::string name() const override { return "LEADER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override {
        return state_ == State::AnnoFirst || state_ == State::AnnoNext || state_ == State::AnnoMtext;
    }

private:
    enum class State { Start, Next, More, Format, AnnoFirst, AnnoNext, AnnoOption, AnnoMtext };
    void more_prompt(CommandContext& ctx);
    void finish(CommandContext& ctx);
    State state_ = State::Start;
    std::vector<core::Vec2> pts_;
    std::vector<std::string> lines_;
    bool spline_ = false;   ///< Format Spline: the leader a spline through its points
    bool no_arrow_ = false; ///< Format None: no arrowhead
    bool done_ = false;
};

/// MLEADER (MLD): `Specify leader arrowhead location or [leader Landing first/Content first/
/// Options] <Options>:`, the landing, then the text, which sits beside a short horizontal
/// landing. Options: Maxpoints (`Enter the maximum points for leader line <2>:`), Content
/// type Mtext or None, Leader type and landing (straight, with a landing).
class MLeaderCommand final : public ICommand {
public:
    std::string name() const override { return "MLEADER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return state_ == State::Text || state_ == State::Attrib; }

private:
    enum class Order : std::uint8_t { Arrow, Landing, Content };
    enum class State : std::uint8_t { First, Next, Landing, Arrow, Text, Options, MaxPoints, ContentType, LeaderType, UseLanding,
                                      BlockName, Attrib };
    /// Block content (#61): the next attribute's prompt, or the multileader made.
    void next_attrib(CommandContext& ctx);
    void first_prompt(CommandContext& ctx);
    void after_points(CommandContext& ctx);
    void finish(CommandContext& ctx, const std::string& text);
    State state_ = State::First;
    Order order_ = Order::Arrow;
    std::vector<core::Vec2> pts_; ///< arrowhead first, the landing last
    std::optional<core::Vec2> text_at_;
    std::string text_;
    bool done_ = false;
    static inline int s_max_points_ = 2;
    static inline bool s_content_ = true;
    static inline bool s_landing_ = true;
    static inline int s_leader_type_ = 0; ///< Leader type: 0 Straight, 1 sPline, 2 None
    static inline bool s_block_content_ = false;          ///< Content type Block (#61)
    static inline std::string s_block_ = "_TagCircle";    ///< ... and its block
    core::AddBlockMLeaderCommand block_cmd_{};            ///< the multileader, its values being asked
    std::vector<core::BlockAttDefInfo> attdefs_;
    core::MLeaderStyle style_{}; ///< the current multileader style, taken at the start
    std::uint16_t style_index_ = 0; ///< ... and which it is (the multileader follows it)
};

/// MTEXT (MT/T): pick two corners (insertion + wrap width), then enter paragraph
/// text. Wraps within the defined width across multiple lines.
/// `Specify opposite corner or [Height/Justify/Line spacing/Rotation/Style/Width/Columns]:`
/// -- each option asked, then the corner again; the text height from the current style.
class MTextCommand final : public ICommand {
public:
    /// `typed`: -MTEXT, the text line by line at `MText:` until an empty line.
    explicit MTextCommand(bool typed = false) : typed_(typed) {}
    std::string name() const override { return typed_ ? "-MTEXT" : "MTEXT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return !done_ && state_ == State::Content; }

private:
    enum class State { First, Second, Content, Height, Justify, SpacingType, Spacing, Rotation, Style, Width, Columns, ColumnWidth, ColumnGutter, ColumnCount, ColumnHeight };
    void corner_prompt(CommandContext& ctx);
    void place(CommandContext& ctx, core::Vec2 other);
    State state_ = State::First;
    bool typed_ = false;
    std::vector<std::string> lines_;
    core::Vec2 c1_{};
    core::Vec2 pos_{};
    double width_ = 0.0;
    double height_ = 0.0;
    double rotation_ = 0.0;
    double spacing_ = 1.0;
    std::uint8_t attach_ = 0;
    core::MTextBlock columns_{}; ///< the columns asked for
    std::string font_;
    bool done_ = false;
};

/// QLEADER (LE/QLEADER): pick the arrow point, then leader vertices (Enter to
/// finish), then enter the annotation (MTEXT). Arrow + leader line + attached text.
class QLeaderCommand final : public ICommand {
public:
    std::string name() const override { return "QLEADER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return !done_ && (state_ == State::FirstLine || state_ == State::NextLine); }

private:
    enum class State { Arrow, Vertices, Width, FirstLine, NextLine } state_ = State::Arrow;
    void after_points(CommandContext& ctx);
    void finish(CommandContext& ctx);
    std::vector<core::Vec2> verts_;
    std::vector<std::string> lines_;
    double width_ = 0.0;
    bool done_ = false;
    static inline QLeaderSettings s_{}; ///< the Leader Settings, kept for the session
};

/// TEXTEDIT / DDEDIT (ED): pick a text-bearing entity (TEXT / MTEXT / QLEADER
/// label), then type the new content. The scriptable/keyboard path to text edit;
/// same one-undo-group content change as the double-click editor.
class TextEditCommand final : public ICommand {
public:
    std::string name() const override { return "TEXTEDIT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    /// `Select an annotation object or [Undo/Mode]:`, then the new text; with
    /// TEXTEDITMODE 0 (Multiple) the command asks for the next object until Enter.
    enum class State { Pick, Mode, Content } state_ = State::Pick;
    core::Vec2 at_{};
    double radius_ = 0.0;
    int edits_ = 0;
    bool done_ = false;
    void prompt_pick(CommandContext& ctx);

public:
    inline static bool s_single_ = false; ///< TEXTEDITMODE 1
    bool free_text() const override { return !done_ && state_ == State::Content; }
};

/// TEXTEDITMODE: 0 TEXTEDIT repeats (Multiple), 1 it edits one object (Single).
class TextEditModeCommand final : public ICommand {
public:
    std::string name() const override { return "TEXTEDITMODE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// LTSCALE: set the global linetype scale (drawing-wide). Prompts for the factor,
/// then submits SetLtscaleCommand; all non-continuous entities re-dash live.
class LtscaleCommand final : public ICommand {
public:
    std::string name() const override { return "LTSCALE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// DWGIN / DWGOUT: one-shot view commands that trigger the external-converter DWG
/// import/export via ViewControl (the MainWindow owns the file dialog + converter).
class DwgInCommand final : public ICommand {
public:
    std::string name() const override { return "DWGIN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

class DwgOutCommand final : public ICommand {
public:
    std::string name() const override { return "DWGOUT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// PR / PROPERTIES / PROPS / CH: toggle the Properties palette. A one-shot view
/// command -- it opens the panel via ViewControl and finishes immediately.
class PropertiesCommand final : public ICommand {
public:
    std::string name() const override { return "PROPERTIES"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// DIMSTYLE (D, DST, DDIM): the Dimension Style Manager -- the drawing's styles, Set
/// Current, New, Modify. -DIMSTYLE (and DIMSTYLE with no window) at the command line:
/// `Enter a dimension style option [Save/Restore/STatus/?] <Restore>:`.
class DimStyleCommand final : public ICommand {
public:
    explicit DimStyleCommand(bool dialog) : dialog_(dialog) {}
    std::string name() const override { return dialog_ ? "DIMSTYLE" : "-DIMSTYLE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    enum class State { Option, Restore, Save, Redefine } state_ = State::Option;
    void option_prompt(CommandContext& ctx);
    bool dialog_ = true;
    std::string save_name_;
    bool done_ = false;
};

/// A dimension variable (DIMTXT, DIMASZ, DIMBLK, DIMDEC, DIMDSEP, DIMZIN, DIMEXO, DIMEXE,
/// DIMTAD, DIMATFIT, DIMLWD, DIMCLRD, DIMCLRE, DIMCLRT): `Enter new value for DIMTXT
/// <2.5000>:` sets it in the current dimension style.
class DimVarCommand final : public ICommand {
public:
    explicit DimVarCommand(std::string var) : var_(std::move(var)) {}
    std::string name() const override { return var_; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    std::string var_;
    bool done_ = false;
};

/// OPTIONS (OP): open the application settings. One-shot view command.
class OptionsCommand final : public ICommand {
public:
    std::string name() const override { return "OPTIONS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// PLOT / PRINT: open the plot dialog (PDF + printer). One-shot view command.
class PlotCommand final : public ICommand {
public:
    std::string name() const override { return "PLOT"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override { done_ = true; }
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

} // namespace musacad::command
