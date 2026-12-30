// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "musacad/command/command_context.hpp"
#include "musacad/command/command_registry.hpp"
#include "musacad/core/command.hpp"

namespace musacad::command {

class ICommand;

/// The AutoLISP side of the window, as the processor sees it: it knows a typed line that is an
/// expression, and makes the command that evaluates it. Without one (a processor in a test)
/// a line that starts with "(" is just text.
class ExpressionHandler {
public:
    virtual ~ExpressionHandler() = default;
    /// True for a line that starts with "(" (an expression) or "!" (a variable's value).
    [[nodiscard]] virtual bool is_expression(const std::string& line) const = 0;
    /// True for an expression with a "(" that is not closed yet: Space is a space in it, not Enter.
    [[nodiscard]] virtual bool is_open(const std::string& line) const = 0;
    /// The command that evaluates `line`, and prints what it gives.
    [[nodiscard]] virtual std::unique_ptr<ICommand> expression_command(const std::string& line) = 0;
    /// `line` typed where a command asks for something: its value as the text to type in its
    /// place ("(getvar "LASTPOINT")" for a point). Nothing, after saying why, when it has none.
    [[nodiscard]] virtual std::optional<std::string> expression_value(const std::string& line) = 0;
};

/// Drives the command-line REPL on the UI thread: looks up commands in the alias
/// table, runs the active command's state machine, manages the per-invocation
/// undo group, ENTER-repeats-last, and ESC-cancel. Geometry effects leave only
/// as core::Command messages through the sink (the UI->geometry MPSC queue);
/// the processor never touches the GeometryStore.
class CommandProcessor : public CommandContext {
public:
    using CommandSink = std::function<void(core::Command)>;

    CommandProcessor(CommandSink sink, ViewControl* view, CommandOutput& output);

    /// Handles one submitted line (ENTER). Empty line repeats the last command
    /// when idle, or is delivered to the active command (e.g. to end LINE).
    void submit_line(const std::string& text);
    /// The same, for a line a routine types (AutoLISP's `command`): it stays out of the
    /// history that the Up key recalls.
    void feed_line(const std::string& text);

    /// Writes a line to the command line as it is, whatever CMDECHO says: what a routine prints.
    /// An error line ("; error: ...") is a line like any other, so that a script stops at it.
    void print(const std::string& line) {
        if (line.starts_with("; error: ")) {
            output_.append_line(line);
        } else {
            output_.append_text(line);
        }
    }
    /// How many times a command has turned down what was typed (see is_rejection). A routine
    /// that waits at PAUSE for a good answer reads it before and after.
    [[nodiscard]] std::uint64_t refusals() const noexcept { return refusals_; }
    /// LASTPOINT as the routine puts it back after a base point only drew a rubber band.
    void set_lastpoint(std::optional<core::Vec2> p) noexcept { lastpoint_ = p; }

    /// Where a line starting with "(" or "!" goes at the Command prompt.
    void set_expression_handler(ExpressionHandler* handler) noexcept { expressions_ = handler; }
    [[nodiscard]] bool has_expression_handler() const noexcept { return expressions_ != nullptr; }
    /// What is typed at the Command prompt: an AutoLISP expression (so letters keep their case
    /// and parentheses are allowed), and one that still has an open "(" (so Space is a space).
    [[nodiscard]] bool is_expression(const std::string& typed) const {
        return expressions_ != nullptr && !active_ && expressions_->is_expression(typed);
    }
    [[nodiscard]] bool expression_open(const std::string& typed) const {
        return is_expression(typed) && expressions_->is_open(typed);
    }
    /// Starts the command that evaluates an expression, as a command typed by name starts: its
    /// own undo group, any command in progress cancelled first.
    void start_expression(const std::string& line);

    /// True while the active command works by itself (ICommand::busy).
    [[nodiscard]] bool busy() const { return active_ != nullptr && active_->busy(); }
    /// Moves the active command on if it is busy. The window's timer calls it; so does a
    /// script's loop.
    void pump();
    /// `wake` is called when a command asks to be pumped (CommandContext::wake).
    void set_wake(std::function<void()> wake) { wake_ = std::move(wake); }
    /// How the processor waits for the drawing engine: `request` sends a marker, `current` says
    /// whether the engine has reached it.
    void set_engine_sync(std::function<void()> request, std::function<bool()> current) {
        sync_request_ = std::move(request);
        sync_current_ = std::move(current);
    }

    /// Starts a command by alias (ribbon clicks, shortcuts, programmatic invocation).
    /// An unambiguous command start: any command in progress is cancelled cleanly first
    /// (its preview dropped, the selection preserved), then the new command begins.
    void start_command(const std::string& alias);
    /// A grip clicked rather than dragged becomes hot: the grip modes (GripModeCommand)
    /// start on it. The press already began the engine's grip drag.
    void start_grip_mode(core::EntityHandle handle, std::uint32_t index, core::Vec2 pos);
    /// The same, for a drag begun as `begin` says (Shift's hot grips, a grip menu's choice).
    /// `anchor`, `radius`: what a stretch is measured from (command::grip_dyn_anchor).
    void start_grip_mode(const core::GripDragCommand& begin, core::Vec2 pos,
                         std::optional<core::Vec2> anchor = std::nullopt, bool radius = false);

    /// Cancels the active command (ESC).
    void cancel();

    /// Starts `alias` and feeds it `tokens` the way an AutoCAD ribbon macro does: each
    /// token is submitted as a typed line, and the token "\\" (a backslash) waits for the
    /// user's next input before the rest goes on -- so "Circle > 2-Point" is {"2P"} and
    /// "Arc > Start, Center, End" is {"\\", "C"}. The queue empties when the command ends
    /// or is cancelled.
    void start_macro(const std::string& alias, std::vector<std::string> tokens);
    [[nodiscard]] bool macro_pending() const noexcept { return !macro_.empty(); }
    [[nodiscard]] std::optional<std::string> next_answer() override;

    /// Delivers a cursor pick (a viewport click). `snap` is the active OSNAP
    /// point if any (it wins over `world`). For a selection command (ERASE) this
    /// becomes an ErasePick; otherwise it feeds a coordinate (after ortho/polar/
    /// grid-snap resolution) to the active command.
    void pick_point(core::Vec2 world, std::optional<core::Vec2> snap);

    /// The object snap typed for the next pick, if any: its mask stands in for the
    /// running snaps for that pick (0 = NON, no snap at all).
    [[nodiscard]] std::optional<std::uint32_t> snap_override() const noexcept {
        if (snap_override_) {
            return snap_override_;
        }
        std::uint32_t held = 0;
        if (override_held(Override::Endpoint)) {
            held |= core::snap_bit(core::SnapType::Endpoint);
        }
        if (override_held(Override::Midpoint)) {
            held |= core::snap_bit(core::SnapType::Midpoint);
        }
        if (override_held(Override::Center)) {
            held |= core::snap_bit(core::SnapType::Center);
        }
        if (held != 0) {
            return held;
        }
        if (override_held(Override::DisableAll)) {
            return 0u;
        }
        return std::nullopt;
    }
    /// The temporary tracking points (TT) in force: the cursor locks onto the horizontal
    /// and the vertical through each.
    [[nodiscard]] const std::vector<core::Vec2>& track_points() const noexcept { return track_points_; }
    /// True while FROM, M2P, TT or TK is gathering its points.
    [[nodiscard]] bool point_filter_active() const noexcept {
        return filter_.kind != PointFilter::Kind::None;
    }
    bool point_modifier(const std::string& text) override;

    /// Undo / redo the last command group (Ctrl+Z / Ctrl+Y).
    void undo();
    void redo();

    /// Erase the current selection as one undo group (Delete key).
    void delete_selection();

    /// The active command's previous point, if any -- enables deferred OSNAPs
    /// (perpendicular/tangent) on the render-side preview path.
    [[nodiscard]] std::optional<core::Vec2> active_from() const {
        return active_ ? last_point_ : std::nullopt;
    }

    // Drawing-aid modes (set from the UI toggles).
    void set_ortho(bool on) { ortho_ = on; }
    void set_polar(bool on) { polar_ = on; }
    /// Object snap tracking (F11). Switching it off lets the acquired points go.
    void set_otrack(bool on) {
        otrack_ = on;
        if (!on) {
            acquired_.clear();
            hover_.reset();
        }
    }
    [[nodiscard]] bool polar_tracking() const override { return polar_; }
    [[nodiscard]] bool object_snap_tracking() const override { return otrack_; }
    /// As a command switches them (AUTOSNAP): the status bar follows.
    void set_polar_tracking(bool on) override {
        polar_ = on;
        if (on) {
            ortho_ = false; // the two exclude each other, as F8 and F10 do
        }
        if (view_ != nullptr) {
            view_->set_polar_mode(on);
        }
    }
    void set_object_snap_tracking(bool on) override {
        set_otrack(on);
        if (view_ != nullptr) {
            view_->set_otrack_mode(on);
        }
    }
    [[nodiscard]] bool temp_overrides() const override { return temp_overrides_; }
    void set_temp_overrides(bool on) override {
        temp_overrides_ = on;
        if (!on) {
            clear_overrides();
        }
    }
    [[nodiscard]] TrackingSettings tracking_settings() const override { return tracking_; }
    void set_tracking_settings(const TrackingSettings& settings) override { tracking_ = settings; }
    [[nodiscard]] int snap_type() const override { return polar_snap_type_ ? 1 : 0; }
    void set_snap_type(int type) override { polar_snap_type_ = type == 1; }

    /// The keys AutoCAD reads as temporary overrides while they are held: Shift alone
    /// (ORTHO the other way), Shift + A (OSNAP), Shift + X (POLAR), Shift + Q (OTRACK),
    /// Shift + D (no snapping or tracking at all), Shift + E / V / C (Endpoint,
    /// Midpoint or Center alone).
    enum class Override : std::uint8_t {
        Ortho, Osnap, Polar, Otrack, DisableAll, Endpoint, Midpoint, Center, Count
    };
    /// True while the running command's prompt asks for a point (`Specify next point`,
    /// `Specify opposite corner`, `... location`): the only time the override keys are
    /// read, so a name or a text being typed keeps its capitals.
    [[nodiscard]] bool asking_for_point() const;
    void set_override(Override which, bool held);
    [[nodiscard]] bool override_held(Override which) const noexcept {
        return overrides_[static_cast<std::size_t>(which)];
    }
    void clear_overrides();
    /// OSNAP as the held keys leave it, given the status bar's setting.
    [[nodiscard]] bool effective_osnap(bool running) const noexcept;

    /// The object snap under the cursor, handed over on every move: a point the cursor
    /// rests on (a fifth of a second) is acquired for object snap tracking, and let go
    /// when the cursor comes back to rest on it. `now` is a clock in seconds.
    void note_snap(std::optional<core::Vec2> snap, const std::string& label, double now);
    [[nodiscard]] const std::vector<TrackPoint>& acquired_points() const noexcept { return acquired_; }
    /// What tracking made of the cursor last resolved: the paths in hand (none when the
    /// cursor is free), for the dashed lines and the tooltip.
    [[nodiscard]] const TrackResult& tracked() const noexcept { return tracked_; }
    /// "Polar: 12.3456 < 45°", "Endpoint: < 90°, Polar: < 0°"; empty when free.
    [[nodiscard]] std::string tracking_tooltip() const;
    void set_grid_snap(bool on) { grid_snap_ = on; }
    void set_grid_spacing(double s) {
        grid_spacing_ = s;
        grid_spacing_y_ = s;
    }
    /// As ORTHO and SNAP switch them: the status bar follows.
    [[nodiscard]] bool ortho_mode() const override { return ortho_; }
    void set_ortho_mode(bool on) override {
        ortho_ = on;
        if (on) {
            polar_ = false; // the two exclude each other, as F8 and F10 do
        }
        if (view_ != nullptr) {
            view_->set_ortho_mode(on);
        }
    }
    [[nodiscard]] bool snap_mode() const override { return grid_snap_; }
    void set_snap_mode(bool on) override {
        grid_snap_ = on;
        if (view_ != nullptr) {
            view_->set_snap_mode(on);
        }
    }
    [[nodiscard]] double snap_spacing() const override { return grid_spacing_; }
    void set_snap_spacing(double spacing) override {
        grid_spacing_ = spacing;
        grid_spacing_y_ = spacing;
    }
    [[nodiscard]] double snap_spacing_y() const override { return grid_spacing_y_; }
    [[nodiscard]] core::GridSettings grid_settings() const override { return grid_settings_; }
    void set_grid_settings(const core::GridSettings& g) override {
        grid_settings_ = g;
        if (view_ != nullptr) {
            view_->set_grid_settings(g);
        }
    }
    void set_snap_spacing_xy(double x, double y) override {
        grid_spacing_ = x;
        grid_spacing_y_ = y;
    }
    /// The drawing's point display and limits, as the UI reads them from the snapshot.
    void set_point_display(std::uint8_t mode, double size) {
        pdmode_ = mode;
        pdsize_ = size;
    }
    void set_limits(core::Vec2 lo, core::Vec2 hi, bool on) { limits_ = Limits{lo, hi, on}; }
    void set_insbase(core::Vec2 p) { insbase_ = p; }
    /// The drawing's coordinate systems as the engine published them. The current one is
    /// taken only when the drawing's has changed, so the one a command has just set is not
    /// put back by a snapshot from before it.
    void drawing_ucs(const core::Ucs& u, std::vector<core::NamedUcs> named) {
        named_ucs_ = std::move(named);
        if (!published_ucs_ || !(*published_ucs_ == u)) {
            published_ucs_ = u;
            ucs_ = u;
        }
    }
    [[nodiscard]] core::Ucs ucs() const override {
        return active_space_ == 0 || mspace_active_ ? ucs_ : core::Ucs{};
    }
    void set_ucs(const core::Ucs& u) override { ucs_ = u; }
    [[nodiscard]] std::vector<core::NamedUcs> named_ucs() const override { return named_ucs_; }
    void set_parameters(std::vector<core::ParameterInfo> p) { parameters_ = std::move(p); }
    [[nodiscard]] std::vector<core::ParameterInfo> parameters() const override { return parameters_; }
    void set_data_link_names(std::vector<std::string> names) { data_link_names_ = std::move(names); }
    [[nodiscard]] std::vector<std::string> data_link_names() const override { return data_link_names_; }
    /// TEXTSIZE: the height TEXT offers (Annotate's text-height field).
    [[nodiscard]] double text_size() const;
    void set_text_size(double h);
    [[nodiscard]] core::Vec2 insbase() const override { return insbase_; }
    [[nodiscard]] std::uint8_t pdmode() const override { return pdmode_; }
    [[nodiscard]] double pdsize() const override { return pdsize_; }
    [[nodiscard]] Limits limits() const override { return limits_; }
    [[nodiscard]] std::unique_ptr<ICommand> make_command(const std::string& alias) override {
        return registry_.create(alias);
    }
    void set_pick_radius(double world_radius) { pick_radius_ = world_radius; }

    /// Starts a fresh undo group and returns its id, for one-shot commands
    /// submitted outside the command-line state machine (e.g. dialog boxes).
    std::uint64_t begin_group() {
        current_group_ = ++group_counter_;
        return current_group_;
    }

    /// Resolves a raw cursor point exactly as a commit would: OSNAP point wins,
    /// otherwise ortho/polar/grid-snap relative to the anchor. Used by both the
    /// commit path and the render-side preview so they always agree.
    [[nodiscard]] core::Vec2 resolve_pick(core::Vec2 world, std::optional<core::Vec2> snap) const;

    /// The active command's preview request (None when idle).
    [[nodiscard]] const PreviewSpec& preview() const noexcept { return preview_; }

    /// Cached selection count, fed from the published snapshot by the UI.
    void set_selection_count(int n) noexcept { selection_count_ = n; }
    void set_selection_kinds(std::uint32_t mask) noexcept { selection_kinds_ = mask; }
    [[nodiscard]] std::uint32_t selection_kinds() const override { return selection_kinds_; }
    void set_selection_size(core::Vec2 size) noexcept { selection_size_ = size; }
    [[nodiscard]] core::Vec2 selection_size() const override { return selection_size_; }

    /// Cached hovered-entity kind, fed from the published snapshot by the UI. When
    /// it changes while a command is active, the command's hover() hook fires (the
    /// smart DIM preview). nullopt means the cursor is over empty space.
    void set_hovered_kind(std::optional<core::EntityKind> kind);
    void set_hovered_closed(bool closed) noexcept { hovered_closed_ = closed; }
    [[nodiscard]] bool hovered_closed() const override { return hovered_closed_; }
    /// The block index (as set_block_names lists them) of the reference under the cursor, -1 none.
    void set_hovered_block(int index) noexcept { hovered_block_ = index; }
    [[nodiscard]] std::optional<std::string> hovered_block() const override {
        if (hovered_block_ < 0 || static_cast<std::size_t>(hovered_block_) >= block_names_.size()) {
            return std::nullopt;
        }
        return block_names_[static_cast<std::size_t>(hovered_block_)];
    }
    void set_selected_dims(std::vector<core::SelectedDim> v) { selected_dims_ = std::move(v); }
    [[nodiscard]] std::vector<core::SelectedDim> selected_dims() const override { return selected_dims_; }
    void set_selected_array(core::SelectedArray v) { selected_array_ = std::move(v); }
    [[nodiscard]] core::SelectedArray selected_array() const override { return selected_array_; }
    void set_named_views(std::vector<core::NamedView> v) { named_views_ = std::move(v); }
    void set_custom_patterns(std::vector<std::string> v) { custom_patterns_ = std::move(v); }
    void set_support_paths(std::vector<std::string> v) { support_paths_ = std::move(v); }
    void set_units(const core::DrawingUnits& u) { units_ = u; }
    void set_text_styles(std::vector<core::TextStyle> v, std::uint16_t current) {
        text_styles_ = std::move(v);
        current_text_style_ = current;
    }
    [[nodiscard]] std::vector<core::TextStyle> text_styles() const override { return text_styles_; }
    [[nodiscard]] std::uint16_t current_text_style() const override { return current_text_style_; }
    void set_dim_styles(std::vector<core::DimStyle> v, std::uint16_t current) {
        dim_styles_ = std::move(v);
        current_dim_style_ = current < dim_styles_.size() ? current : 0;
    }
    [[nodiscard]] std::vector<core::DimStyle> dim_styles() const override { return dim_styles_; }
    [[nodiscard]] std::uint16_t current_dim_style() const override { return current_dim_style_; }
    void set_table_styles(std::vector<core::TableStyle> v, std::uint16_t current) {
        table_styles_ = std::move(v);
        current_table_style_ = current < table_styles_.size() ? current : 0;
    }
    [[nodiscard]] std::vector<core::TableStyle> table_styles() const override { return table_styles_; }
    [[nodiscard]] std::uint16_t current_table_style() const override { return current_table_style_; }
    void set_mleader_styles(std::vector<core::MLeaderStyle> v, std::uint16_t current) {
        if (!v.empty()) {
            mleader_styles_ = std::move(v);
        }
        current_mleader_style_ = current < mleader_styles_.size() ? current : 0;
    }
    [[nodiscard]] std::vector<core::MLeaderStyle> mleader_styles() const override { return mleader_styles_; }
    [[nodiscard]] std::uint16_t current_mleader_style() const override { return current_mleader_style_; }
    void set_mline_settings(core::MLineSettings s) { mline_settings_ = std::move(s); }
    [[nodiscard]] core::MLineSettings mline_settings() const override { return mline_settings_; }
    void set_current_props(const core::EntityProps& p) { current_props_ = p; }
    [[nodiscard]] core::EntityProps current_props() const override { return current_props_; }
    void set_block_names(std::vector<std::string> v) { block_names_ = std::move(v); }
    /// The blocks' geometry, in block_names order (RenderSnapshot::block_previews).
    void set_block_previews(std::shared_ptr<const std::vector<std::vector<core::Vec2>>> p) {
        block_previews_ = std::move(p);
    }
    [[nodiscard]] std::vector<core::Vec2> block_preview(const std::string& name) const override {
        for (std::size_t i = 0; block_previews_ && i < block_names_.size() && i < block_previews_->size(); ++i) {
            if (block_names_[i] == name) {
                return (*block_previews_)[i];
            }
        }
        return {};
    }
    void set_linetypes(std::vector<core::LinetypeDef> v) { linetypes_ = std::move(v); }
    [[nodiscard]] std::vector<core::LinetypeDef> linetypes() const override { return linetypes_; }
    void set_purge_candidates(core::RenderSnapshot::PurgeCandidates p) { purge_ = std::move(p); }
    [[nodiscard]] core::RenderSnapshot::PurgeCandidates purge_candidates() const override { return purge_; }
    void set_ltscales(double ltscale, double celtscale, bool ps, bool ms) noexcept {
        ltscale_ = ltscale;
        celtscale_ = celtscale;
        psltscale_ = ps;
        msltscale_ = ms;
    }
    void set_annotation_scale(std::string name, double factor) {
        annotation_scale_ = std::move(name);
        annotation_factor_ = factor;
    }
    [[nodiscard]] std::string annotation_scale() const override { return annotation_scale_; }
    [[nodiscard]] double annotation_factor() const override { return annotation_factor_; }
    [[nodiscard]] double ltscale() const override { return ltscale_; }
    void set_fillmode(bool on) noexcept { fillmode_ = on; }
    [[nodiscard]] bool fillmode() const override { return fillmode_; }
    void set_image_frame(int mode) noexcept { image_frame_ = mode; }
    [[nodiscard]] int image_frame() const override { return image_frame_; }
    [[nodiscard]] double current_celtscale() const override { return celtscale_; }
    [[nodiscard]] bool psltscale() const override { return psltscale_; }
    [[nodiscard]] bool msltscale() const override { return msltscale_; }
    void set_pickstyle(std::uint8_t v) noexcept { pickstyle_ = v; }
    [[nodiscard]] std::uint8_t pickstyle() const override { return pickstyle_; }
    [[nodiscard]] std::string status_modes() const override;
    void set_drawing_props(core::DrawingProps p) { drawing_props_ = std::move(p); }
    [[nodiscard]] core::DrawingProps drawing_props() const override { return drawing_props_; }
    /// The drawing's blocks, without the anonymous ones (*U1): nobody names those.
    [[nodiscard]] std::vector<std::string> block_names() const override {
        std::vector<std::string> named = block_names_;
        std::erase_if(named, [](const std::string& n) { return n.starts_with('*'); });
        return named;
    }
    void set_edited_block(core::EditedBlock b) { edited_block_ = std::move(b); }
    [[nodiscard]] core::EditedBlock edited_block() const override { return edited_block_; }
    void set_layouts(std::vector<std::string> names, std::uint8_t active) {
        layout_names_ = std::move(names);
        active_space_ = active;
    }
    [[nodiscard]] std::vector<std::string> layout_names() const override { return layout_names_; }
    [[nodiscard]] std::uint8_t active_space() const override { return active_space_; }
    void set_mspace_active(bool on) noexcept { mspace_active_ = on; }
    [[nodiscard]] bool mspace_active() const override { return mspace_active_; }
    /// Per block (parallel to the names): its attributes, for INSERT's value prompts.
    void set_block_attdefs(std::vector<std::vector<core::BlockAttDefInfo>> v) {
        block_attdefs_ = std::move(v);
    }
    [[nodiscard]] std::vector<core::BlockAttDefInfo> block_attdefs(const std::string& block) const override {
        for (std::size_t i = 0; i < block_names_.size() && i < block_attdefs_.size(); ++i) {
            if (block_names_[i] == block) {
                return block_attdefs_[i];
            }
        }
        return {};
    }
    [[nodiscard]] core::DrawingUnits units() const override { return units_; }
    [[nodiscard]] std::vector<core::NamedView> named_views() const override { return named_views_; }
    [[nodiscard]] std::vector<std::string> custom_patterns() const override { return custom_patterns_; }
    [[nodiscard]] std::vector<std::string> support_paths() const override { return support_paths_; }

    [[nodiscard]] bool has_active_command() const noexcept { return active_ != nullptr; }
    /// A press-and-drag on empty canvas draws a freehand path for the running command.
    [[nodiscard]] bool wants_freehand() const { return active_ != nullptr && active_->wants_freehand(); }
    void submit_freehand(const std::vector<core::Vec2>& path);
    [[nodiscard]] bool input_is_pick() const override { return feeding_pick_; }
    [[nodiscard]] bool input_in_world() const override { return feeding_pick_ || feeding_world_; }
    /// True while the running command is taking text as typed (see ICommand::free_text).
    [[nodiscard]] bool wants_free_text() const { return active_ != nullptr && active_->free_text(); }

    /// True while the active command is at its "Select objects:" prompt (see
    /// ICommand::in_selection_phase). The viewport then treats presses and drags as
    /// selection gestures rather than coordinate picks.
    [[nodiscard]] bool in_selection_phase() const {
        return active_ != nullptr && active_->in_selection_phase();
    }
    /// Remove mode at "Select objects:": the viewport's gestures take objects out.
    [[nodiscard]] bool selection_phase_removing() const {
        return active_ != nullptr && active_->selection_removing();
    }
    /// The viewport finished a selection gesture at "Select objects:".
    void notify_selection_gesture();
    [[nodiscard]] const std::string& last_command() const noexcept { return last_command_alias_; }
    [[nodiscard]] const CommandRegistry& registry() const noexcept { return registry_; }
    [[nodiscard]] CommandRegistry& registry() noexcept { return registry_; }

    /// The current prompt ("Command: " when idle). Owned here so any surface (the
    /// bottom bar OR the on-canvas Dynamic Input) renders the same prompt; hiding the
    /// bar never loses it.
    [[nodiscard]] const std::string& current_prompt() const noexcept { return current_prompt_; }

    /// Submitted-line history (newest last), owned here so the bottom bar and the
    /// canvas command-entry box recall from ONE place. `history_recall(+1)` steps to
    /// older entries, `-1` to newer; returns "" past the newest.
    [[nodiscard]] const std::vector<std::string>& history() const noexcept { return history_; }
    [[nodiscard]] std::string history_recall(int dir);
    /// Distinct command names, newest last, for the idle Recent Input menu.
    [[nodiscard]] const std::vector<std::string>& recent_commands() const noexcept { return recent_commands_; }
    void history_reset_cursor() noexcept { history_cursor_ = static_cast<int>(history_.size()); }

    // --- CommandContext ---
    void echo(const std::string& line) override;
    void set_prompt(const std::string& prompt) override;
    void submit(core::Command command) override;
    [[nodiscard]] std::uint64_t group_id() const override { return current_group_; }
    [[nodiscard]] std::uint64_t command_group() const override { return command_group_; }
    [[nodiscard]] std::uint64_t new_group() override { return group_held_ && active_ ? current_group_ : begin_group(); }
    void hold_group(bool on) override { group_held_ = on; }
    void set_echo(bool on) override;
    /// Catches what commands echo and the prompts they set, instead of showing it: how the
    /// system variables are read through their commands. Pass null to stop.
    struct Capture {
        std::vector<std::string> lines;
        std::string prompt;
    };
    void set_capture(Capture* capture) noexcept { capture_ = capture; }
    void wake() override {
        if (wake_) {
            wake_();
        }
    }
    void sync_engine() override {
        if (sync_request_) {
            sync_waiting_ = true;
            sync_request_();
        }
    }
    [[nodiscard]] bool engine_current() const override {
        if (sync_waiting_ && sync_current_ && !sync_current_()) {
            return false;
        }
        sync_waiting_ = false;
        return true;
    }
    [[nodiscard]] std::optional<core::Vec2> last_point_ever() const override { return lastpoint_; }
    [[nodiscard]] std::optional<core::Vec2> last_point() const override { return last_point_; }
    void set_last_point(core::Vec2 p) override {
        lastpoint_ = p;
        if (last_point_ && core::distance(*last_point_, p) > 1e-12) {
            // The direction just drawn: what relative polar angles are measured from.
            last_direction_ = std::atan2(p.y - last_point_->y, p.x - last_point_->x);
        }
        last_point_ = p;
        track_points_.clear(); // the points tracked for it have served
        acquired_.clear();
        hover_.reset();
    }
    void clear_last_point() override {
        last_point_.reset();
        last_direction_ = 0.0;
    }
    [[nodiscard]] std::optional<LastSegment> last_segment() const override { return last_segment_; }
    void set_last_segment(LastSegment segment) override { last_segment_ = segment; }
    [[nodiscard]] bool ctrl_held() const override { return ctrl_held_; }
    /// The viewport's Ctrl state at a pick (set before pick_point(), cleared after).
    void set_ctrl_held(bool held) { ctrl_held_ = held; }
    [[nodiscard]] bool shift_held() const override { return shift_held_; }
    void set_shift_held(bool held) { shift_held_ = held; }
    [[nodiscard]] std::optional<core::Vec2> cursor_world() const override { return cursor_world_; }
    /// The viewport's constrained cursor, streamed on every move (direct distance entry).
    void set_cursor_world(core::Vec2 p) { cursor_world_ = p; }
    void set_preview(PreviewSpec spec) override { preview_ = std::move(spec); }
    void clear_preview() override { preview_ = PreviewSpec{}; }
    [[nodiscard]] int selection_count() const override { return selection_count_; }
    [[nodiscard]] double pick_radius() const override { return pick_radius_; }
    [[nodiscard]] std::optional<core::EntityKind> hovered_kind() const override {
        return hovered_kind_;
    }
    [[nodiscard]] ViewControl* view() override { return view_; }

private:
    void finalize_if_done();
    void show_ready();
    void deliver_line(const std::string& text);
    void release_routine_state();

    /// FROM (a base point, then an offset from it), M2P (the middle of two points), TT
    /// (a temporary tracking point) and TK (a chain of orthogonal moves): the points a
    /// filter asks for are taken here, ahead of the command, which then receives the
    /// one point they make.
    struct PointFilter {
        enum class Kind : std::uint8_t { None, From, MidBetween, TempTrack, Track };
        Kind kind = Kind::None;
        int stage = 0;
        core::Vec2 a{};
        std::string prompt;                   ///< the command's prompt, put back afterwards
        std::optional<core::Vec2> last_point; ///< ... and its last point
    };
    PointFilter filter_;
    std::optional<std::uint32_t> snap_override_;
    std::string snap_override_name_;   ///< "Endpoint", for "No Endpoint found ..."
    std::string snap_override_prompt_; ///< the prompt the override was typed at
    std::vector<core::Vec2> track_points_;
    bool feeding_pick_ = false; ///< submit_line() is delivering a viewport pick
    // Tracking (AutoTrack).
    TrackingSettings tracking_;
    bool otrack_ = false;
    bool polar_snap_type_ = false; ///< SNAPTYPE 1
    bool temp_overrides_ = true;   ///< TEMPOVERRIDES
    double last_direction_ = 0.0;  ///< the direction of the segment that reached last_point_
    std::vector<TrackPoint> acquired_;
    struct Hover {
        core::Vec2 at{};
        std::string label;
        double since = 0.0;
        bool taken = false; ///< this rest has been counted already
    };
    std::optional<Hover> hover_;
    mutable TrackResult tracked_;
    std::array<bool, static_cast<std::size_t>(Override::Count)> overrides_{};
    bool try_snap_override(const std::string& text);
    void end_snap_override(bool restore_prompt);
    void begin_filter(PointFilter::Kind kind);
    void end_filter();
    void feed_filter(const std::string& text);
    void deliver_point(core::Vec2 p);
    void drop_point_modifiers();

    CommandSink sink_;
    ViewControl* view_;
    std::vector<core::NamedView> named_views_;
    std::vector<std::string> custom_patterns_;
    std::vector<std::string> support_paths_;
    core::DrawingUnits units_{};
    std::vector<core::TextStyle> text_styles_;
    std::uint16_t current_text_style_ = 0;
    std::vector<core::DimStyle> dim_styles_;
    std::uint16_t current_dim_style_ = 0;
    std::vector<core::TableStyle> table_styles_;
    std::uint16_t current_table_style_ = 0;
    std::vector<core::MLeaderStyle> mleader_styles_{core::MLeaderStyle{}};
    std::uint16_t current_mleader_style_ = 0;
    core::EntityProps current_props_{};
    std::vector<std::string> block_names_;
    core::EditedBlock edited_block_;
    std::shared_ptr<const std::vector<std::vector<core::Vec2>>> block_previews_;
    std::vector<core::LinetypeDef> linetypes_;
    std::vector<std::vector<core::BlockAttDefInfo>> block_attdefs_;
    std::vector<std::string> layout_names_;
    std::uint8_t active_space_ = 0;
    bool mspace_active_ = false;
    CommandOutput& output_;
    CommandRegistry registry_;

    [[nodiscard]] core::Vec2 resolve_constraints(core::Vec2 world) const;
    /// The same in the coordinates of `u`, where its axes are the axes.
    [[nodiscard]] core::Vec2 constrain(core::Vec2 at, const core::Ucs& u) const;

    std::unique_ptr<ICommand> active_;
    std::optional<core::Vec2> last_point_;
    std::optional<core::Vec2> lastpoint_; ///< LASTPOINT: kept after the command that took it
    ExpressionHandler* expressions_ = nullptr;
    std::function<void()> wake_;
    std::function<void()> sync_request_;
    std::function<bool()> sync_current_;
    mutable bool sync_waiting_ = false;
    bool group_held_ = false;
    bool echo_on_ = true;
    Capture* capture_ = nullptr;
    std::uint64_t refusals_ = 0;
    std::deque<std::string> macro_;  ///< tokens still to feed (start_macro)
    bool macro_waiting_ = false;     ///< the next user input releases the macro
    void run_macro();
    std::optional<LastSegment> last_segment_;
    bool ctrl_held_ = false;
    bool shift_held_ = false;
    std::optional<core::Vec2> cursor_world_;
    std::uint64_t group_counter_ = 0;
    std::uint64_t current_group_ = 0;
    std::uint64_t command_group_ = 0; ///< current_group_ when the running command started
    std::string last_command_alias_;
    std::string current_prompt_ = "Command: "; ///< mirrored to every input surface
    std::vector<std::string> recent_commands_;
    std::vector<std::string> history_;          ///< submitted lines (newest last)
    int history_cursor_ = 0;                     ///< recall position into history_

    bool ortho_ = false;
    bool polar_ = false;
    bool grid_snap_ = false;
    double grid_spacing_ = 1.0;
    double grid_spacing_y_ = 1.0;
    core::GridSettings grid_settings_{};
    std::uint8_t pdmode_ = 0;
    double pdsize_ = 0.0;
    Limits limits_{};
    core::Vec2 insbase_{};
    core::Ucs ucs_{};
    std::optional<core::Ucs> published_ucs_;
    std::vector<core::NamedUcs> named_ucs_;
    std::vector<core::ParameterInfo> parameters_;
    bool feeding_world_ = false; ///< a point filter's result is being handed over
    std::vector<std::string> data_link_names_;
    double pick_radius_ = 0.0;
    int selection_count_ = 0;
    std::uint32_t selection_kinds_ = ~0u; ///< bit per EntityKind; all bits: not known
    core::Vec2 selection_size_{};         ///< the selection's extents (0, 0: not known)
    std::optional<core::EntityKind> hovered_kind_;
    bool hovered_closed_ = false;
    int hovered_block_ = -1;
    std::vector<core::SelectedDim> selected_dims_;
    core::SelectedArray selected_array_;
    core::MLineSettings mline_settings_;
    PreviewSpec preview_;
    core::RenderSnapshot::PurgeCandidates purge_;
    double ltscale_ = 1.0;
    double celtscale_ = 1.0;
    std::string annotation_scale_ = "1:1";
    double annotation_factor_ = 1.0;
    bool psltscale_ = true;
    bool fillmode_ = true;
    int image_frame_ = 1;
    bool msltscale_ = true;
    std::uint8_t pickstyle_ = 1;
    core::DrawingProps drawing_props_;
};

} // namespace musacad::command
