// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <limits>
#include <functional>
#include <mutex>
#include <optional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QPoint>
#include <QWindow>

#include "musacad/command/canvas_messages.hpp"
#include "musacad/command/command_context.hpp"
#include "musacad/command/command_registry.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/threading/jthread.hpp"
#include "musacad/ui/qt_image_decoder.hpp"
#include "musacad/render/camera.hpp"
#include "musacad/render/overlay.hpp"
#include "musacad/ui/viewport_modes.hpp"

class QExposeEvent;
class QMouseEvent;
class QWheelEvent;
class QResizeEvent;
class QKeyEvent;

class QTimer;
class QOffscreenSurface;

namespace musacad::core {
class IFontEngine;
}

namespace musacad::command {
class CommandProcessor;
}

namespace musacad::ui {

/// An OpenGL viewport hosted in a QWindow. Linux/Windows use a dedicated render
/// thread; macOS draws on a GUI timer because Cocoa view attachment and updates
/// require the main thread. Both consume render snapshots lock-free
/// from the GeometryEngine (it never touches the GeometryStore). Camera input is
/// handled on the GUI thread and shared with the render thread under a small
/// lock, so pan/zoom never involve the geometry thread. Implements ViewControl
/// so the ZOOM command can drive the view without a geometry round-trip.
class ViewportWindow : public QWindow, public command::ViewControl {
    Q_OBJECT

public:
    explicit ViewportWindow(core::GeometryEngine& engine, QWindow* parent = nullptr);
    ~ViewportWindow() override;

    // ViewControl (callable from the GUI thread).
    void zoom_extents() override;
    void set_pan_mode(bool on) override;
    bool current_view(core::Vec2& center, double& scale) override;
    void set_view(core::Vec2 center, double scale) override;
    bool viewport_size(int& w, int& h) const override;
    /// The drawing's saved views, from the last consumed snapshot (GUI thread).
    std::vector<core::NamedView> named_views();
    std::vector<std::string> custom_patterns(); ///< the drawing's own hatch patterns
    std::vector<core::LayerGroupFilter> layer_filters(); ///< the Layer Properties Manager's group filters
    std::vector<std::string> layer_state_names();
    core::DrawingUnits units();
    /// PDMODE / PDSIZE and LIMITS from the last snapshot, for the commands that show them.
    std::pair<std::uint8_t, double> point_display();
    std::tuple<core::Vec2, core::Vec2, bool> limits();
    core::Vec2 insbase();
    std::pair<core::Ucs, std::vector<core::NamedUcs>> coordinate_systems(); ///< UCS: the current one, and the named
    std::vector<core::DataLink> data_links();
    std::vector<core::TextStyle> text_styles();
    std::uint16_t current_text_style();
    std::vector<core::DimStyle> dim_styles();
    std::uint16_t current_dim_style();
    std::vector<core::TableStyle> table_styles();
    std::uint16_t current_table_style();
    std::vector<core::MLeaderStyle> mleader_styles();
    /// The multiline styles, CMLSTYLE, CMLJUST and CMLSCALE (MLINE, MLSTYLE).
    core::MLineSettings mline_settings();
    std::uint16_t current_mleader_style();
    std::vector<std::string> block_names();
    core::EditedBlock edited_block(); ///< the Block Editor's block: parameters, visibility state
    /// The selected dimensions' definition points (DIMREASSOCIATE).
    std::vector<core::SelectedDim> selected_dims();
    core::SelectedArray selected_array(); ///< ARRAYEDIT's
    std::vector<std::vector<core::BlockAttDefInfo>> block_attdefs();
    /// Per block (as block_names): its geometry as segment pairs (the Insert gallery).
    std::shared_ptr<const std::vector<std::vector<core::Vec2>>> block_previews();
    /// Per dimension, multileader and table style: a sample drawn with it (the style galleries).
    using Previews = std::shared_ptr<const std::vector<std::vector<core::Vec2>>>;
    struct StylePreviews {
        Previews dims;
        Previews mleaders;
        Previews tables;
    };
    StylePreviews style_previews();
    /// The linetypes loaded beyond the built-in four.
    std::vector<core::LinetypeDef> linetypes();
    std::vector<core::LayoutInfo> layouts();
    std::uint8_t active_space();
    /// Image definitions whose pixels are embedded in the drawing (a DXF export writes
    /// each one out as a file beside the DXF), from the last consumed snapshot.
    std::size_t embedded_image_count();
    bool mspace_active();
    void zoom_scale(double factor) override;
    void open_properties() override;
    void import_dwg() override;
    void export_dwg() override;
    void plot_dialog() override;
    void options_dialog() override;
    bool dimstyle_dialog() override;
    void set_dimstyle_dialog_callback(std::function<void()> cb) { dimstyle_dialog_callback_ = std::move(cb); }
    std::string prepare_paste() override { return prepare_paste_ ? prepare_paste_() : std::string(); }
    bool paste_at(core::Vec2 at, bool original) override { return paste_at_ ? paste_at_(at, original) : false; }
    void set_paste_callbacks(std::function<std::string()> prepare, std::function<bool(core::Vec2, bool)> paste) {
        prepare_paste_ = std::move(prepare);
        paste_at_ = std::move(paste);
    }
    [[nodiscard]] core::MatchPropFilter match_filter() const override;
    void match_settings_dialog() override;
    /// The selection system variables (PICKBOX, PICKFIRST, PICKADD, PICKAUTO, PICKDRAG,
    /// HIGHLIGHT, SELECTIONPREVIEW, SELECTIONCYCLING), kept here: the viewport is what
    /// they change.
    [[nodiscard]] int selection_setting(const std::string& name) const override;
    bool set_selection_setting(const std::string& name, int value) override;
    [[nodiscard]] int autosave_seconds_left() const override;
    [[nodiscard]] std::optional<bool> group_selectable(const std::string& name) const override;
    /// The minutes since the last automatic save, or -1 while none is made (a script run).
    void set_autosave_elapsed(int minutes) { autosave_elapsed_ = minutes; }
    bool quick_select_dialog(bool filter) override;
    bool purge_dialog() override;
    bool find_dialog() override;
    bool layer_walk_dialog() override;
    bool text_style_dialog() override;
    bool plot_preview() override;
    bool export_pdf() override;
    bool publish() override;
    bool page_setup_manager() override;
    bool plot_style_manager() override;
    bool parameters_manager() override;
    std::vector<core::ParameterInfo> parameters(); ///< PARAMETERS
    [[nodiscard]] bool constraint_bars();          ///< CONSTRAINTBAR
    bool set_navbar(bool on) override;
    bool window_action(const std::string& action) override;
    command::ScriptHost* script_host() override { return script_host_; }
    void set_script_host(command::ScriptHost* host) { script_host_ = host; }
    /// For a window that is never shown (musacad --script), so nothing renders: takes the
    /// newest snapshot on this thread.
    void take_snapshot_without_rendering();
    /// The last SyncCommand the published state includes, and the failed opens and saves.
    [[nodiscard]] std::uint64_t sync_id() const { return sync_id_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t file_errors() const { return file_errors_.load(std::memory_order_acquire); }
    [[nodiscard]] std::shared_ptr<const core::FieldObject> field_object();
    int field_dialog(std::string& code) override { return field_dialog_callback_ ? field_dialog_callback_(code) : -1; }
    void set_field_dialog_callback(std::function<int(std::string&)> cb) { field_dialog_callback_ = std::move(cb); }
    int tolerance_dialog(std::vector<std::string>& cells) override {
        return tolerance_dialog_callback_ ? tolerance_dialog_callback_(cells) : -1;
    }
    void set_tolerance_dialog_callback(std::function<int(std::vector<std::string>&)> cb) {
        tolerance_dialog_callback_ = std::move(cb);
    }
    std::shared_ptr<const core::GeometryStore> drawing_copy(std::uint64_t& document,
                                                             std::vector<core::EntityHandle>* selected = nullptr) override {
        return drawing_copy_callback_ ? drawing_copy_callback_(document, selected) : nullptr;
    }
    void set_drawing_copy_callback(std::function<std::shared_ptr<const core::GeometryStore>(std::uint64_t&, std::vector<core::EntityHandle>*)> cb) {
        drawing_copy_callback_ = std::move(cb);
    }
    int form_dialog(command::Form& form) override {
        const bool scripted = script_host_ != nullptr && script_host_->scripted(); // answered line by line
        if (!form_dialog_callback_ || scripted) {
            return -1;
        }
        // The prompt of the step before is not drawn behind the window, nor left over when it closes.
        form_open_ = true;
        rebuild_overlay();
        const int answer = form_dialog_callback_(form);
        form_open_ = false;
        return answer;
    }
    void set_form_dialog_callback(std::function<int(command::Form&)> cb) { form_dialog_callback_ = std::move(cb); }
    int choose_dialog(const std::string& title, const std::vector<std::string>& items, std::string& chosen) override {
        return choose_dialog_callback_ ? choose_dialog_callback_(title, items, chosen) : -1;
    }
    void set_choose_dialog_callback(
        std::function<int(const std::string&, const std::vector<std::string>&, std::string&)> cb) {
        choose_dialog_callback_ = std::move(cb);
    }
    std::vector<std::string> workspaces() const override {
        return workspace_list_callback_ ? workspace_list_callback_().first : std::vector<std::string>{};
    }
    std::string current_workspace() const override {
        return workspace_list_callback_ ? workspace_list_callback_().second : std::string{};
    }
    bool workspace_op(const std::string& op, const std::string& name, const std::string& to) override {
        return workspace_op_callback_ && workspace_op_callback_(op, name, to);
    }
    void set_workspace_callbacks(std::function<std::pair<std::vector<std::string>, std::string>()> list,
                                 std::function<bool(const std::string&, const std::string&, const std::string&)> op) {
        workspace_list_callback_ = std::move(list);
        workspace_op_callback_ = std::move(op);
    }
    void set_window_action_callback(std::function<bool(const std::string&)> cb) { window_action_callback_ = std::move(cb); }
    void set_navbar_callback(std::function<void(bool)> cb) { navbar_callback_ = std::move(cb); }
    int insert_table_dialog(command::InsertTableSettings& io) override;
    int data_extraction_dialog(command::DataExtractionSettings& io) override;
    int qleader_settings_dialog(command::QLeaderSettings& io) override;
    int select_color_dialog(bool& by_layer, core::Rgb& color) override;
    int lineweight_dialog(bool& by_layer, std::uint8_t& lineweight) override;
    bool linetype_manager() override;
    void set_property_dialogs(std::function<int(bool&, core::Rgb&)> color, std::function<int(bool&, std::uint8_t&)> lineweight,
                              std::function<void()> linetypes) {
        color_dialog_callback_ = std::move(color);
        lineweight_dialog_callback_ = std::move(lineweight);
        linetype_manager_callback_ = std::move(linetypes);
    }
    void set_qleader_settings_callback(std::function<int(command::QLeaderSettings&)> cb) {
        qleader_settings_callback_ = std::move(cb);
    }
    bool edit_text_at(core::Vec2 at) override;
    bool edit_text_soon(core::Vec2 at) override;
    void set_data_extraction_callback(std::function<int(command::DataExtractionSettings&)> cb) {
        data_extraction_callback_ = std::move(cb);
    }
    void set_insert_table_callback(std::function<int(command::InsertTableSettings&)> cb) {
        insert_table_callback_ = std::move(cb);
    }
    void set_export_pdf_callbacks(std::function<void()> export_pdf, std::function<void()> publish,
                                  std::function<void()> page_setups) {
        export_pdf_callback_ = std::move(export_pdf);
        publish_callback_ = std::move(publish);
        page_setup_callback_ = std::move(page_setups);
    }
    void set_parameters_callback(std::function<void()> cb) { parameters_callback_ = std::move(cb); }
    void set_plot_style_callback(std::function<void()> cb) { plot_style_callback_ = std::move(cb); }
    bool view_manager() override;
    bool layer_states_manager() override;
    int dim_inspect_dialog(core::DimInspectCommand& io) override;
    bool table_style_dialog() override;
    void set_table_style_dialog_callback(std::function<void()> cb) { table_style_dialog_callback_ = std::move(cb); }
    void set_dim_inspect_callback(std::function<int(core::DimInspectCommand&)> cb) {
        dim_inspect_callback_ = std::move(cb);
    }
    bool units_dialog() override;
    void set_quick_select_callback(std::function<void(bool)> cb) { quick_select_callback_ = std::move(cb); }
    void set_purge_dialog_callback(std::function<void()> cb) { purge_dialog_callback_ = std::move(cb); }
    void set_find_dialog_callback(std::function<void()> cb) { find_dialog_callback_ = std::move(cb); }
    void set_layer_walk_callback(std::function<void()> cb) { layer_walk_callback_ = std::move(cb); }
    void set_text_style_callback(std::function<void()> cb) { text_style_callback_ = std::move(cb); }
    void set_plot_preview_callback(std::function<void()> cb) { plot_preview_callback_ = std::move(cb); }
    void set_view_manager_callback(std::function<void()> cb) { view_manager_callback_ = std::move(cb); }
    void set_layer_states_callback(std::function<void()> cb) { layer_states_callback_ = std::move(cb); }
    void set_units_dialog_callback(std::function<void()> cb) { units_dialog_callback_ = std::move(cb); }
    bool quickcalc_dialog() override;
    bool dwgprops_dialog() override;
    void set_quickcalc_callback(std::function<void()> cb) { quickcalc_callback_ = std::move(cb); }
    void set_dwgprops_callback(std::function<void()> cb) { dwgprops_callback_ = std::move(cb); }
    /// DWGPROPS: the drawing's summary information and times, as last published.
    [[nodiscard]] core::DrawingProps drawing_props() const {
        std::scoped_lock lock(layers_mutex_);
        return drawing_props_;
    }
    [[nodiscard]] core::DrawingTimes drawing_times() const {
        std::scoped_lock lock(layers_mutex_);
        return times_;
    }
    /// PURGE's candidates, LTSCALE / CELTSCALE / PSLTSCALE / MSLTSCALE and PICKSTYLE, as
    /// last published (the host hands them to the processor).
    [[nodiscard]] core::RenderSnapshot::PurgeCandidates purge_candidates() const {
        std::scoped_lock lock(layers_mutex_);
        return purge_;
    }
    [[nodiscard]] double ltscale() const {
        std::scoped_lock lock(layers_mutex_);
        return ltscale_;
    }
    [[nodiscard]] double current_celtscale() const {
        std::scoped_lock lock(layers_mutex_);
        return celtscale_;
    }
    [[nodiscard]] std::pair<std::string, double> annotation_scale() const {
        std::scoped_lock lock(layers_mutex_);
        return {annotation_scale_, annotation_factor_};
    }
    [[nodiscard]] bool psltscale() const {
        std::scoped_lock lock(layers_mutex_);
        return psltscale_;
    }
    [[nodiscard]] bool fillmode() const {
        std::scoped_lock lock(layers_mutex_);
        return fillmode_;
    }
    [[nodiscard]] std::uint8_t image_frame() const {
        std::scoped_lock lock(layers_mutex_);
        return image_frame_;
    }
    [[nodiscard]] bool msltscale() const {
        std::scoped_lock lock(layers_mutex_);
        return msltscale_;
    }
    [[nodiscard]] std::uint8_t pickstyle() const {
        std::scoped_lock lock(layers_mutex_);
        return pickstyle_;
    }
    [[nodiscard]] bool object_isolation() const {
        std::scoped_lock lock(layers_mutex_);
        return object_isolation_;
    }
    [[nodiscard]] std::uint32_t snap_mask() const override;
    void set_snap_mask(std::uint32_t mask) override;
    void osnap_settings_dialog() override;
    bool open_help() override;
    void snap_override_changed() override;
    void set_polar_mode(bool on) override;
    void set_otrack_mode(bool on) override;
    void set_ortho_mode(bool on) override;
    void set_snap_mode(bool on) override;
    void set_grid_mode(bool on) override;
    void set_grid_settings(const core::GridSettings& g) override;
    [[nodiscard]] bool grid_mode() const override;
    bool layer_dialog() override;
    /// The status bar's ORTHO, SNAP and GRID buttons (and whether GRID is on), and the
    /// Layer Properties Manager, for the commands that reach them.
    void set_drafting_mode_callbacks(std::function<void(bool)> ortho, std::function<void(bool)> snap,
                                     std::function<void(bool)> grid, std::function<bool()> grid_on) {
        ortho_mode_callback_ = std::move(ortho);
        snap_mode_callback_ = std::move(snap);
        grid_mode_callback_ = std::move(grid);
        grid_on_callback_ = std::move(grid_on);
    }
    void set_layer_dialog_callback(std::function<void()> cb) { layer_dialog_callback_ = std::move(cb); }
    /// The status bar's POLAR and OTRACK buttons, for the commands that switch the modes.
    void set_tracking_mode_callbacks(std::function<void(bool)> polar, std::function<void(bool)> otrack) {
        polar_mode_callback_ = std::move(polar);
        otrack_mode_callback_ = std::move(otrack);
    }
    /// A temporary override key went down or came up (Shift alone, Shift + A / X / Q / D /
    /// E / V / C ...). True when the key was one and is not to be typed.
    bool override_key(int key, Qt::KeyboardModifiers modifiers, bool pressed, bool repeat);
    void attribute_editor_at(core::Vec2 pick, double pick_radius) override { edit_attributes_at(pick, pick_radius, false); }
    void edit_attributes_at(core::Vec2 pick, double pick_radius, bool double_click);
    void block_attribute_manager() override;
    [[nodiscard]] std::vector<core::TiledViewport> tiled_viewports() const override;
    [[nodiscard]] int active_tile() const override;
    /// The text shown when no usable OpenGL 4.1 Core context is available: the version,
    /// renderer, requirement and platform-specific recovery steps.
    /// `on_macos` defaults to the platform this build runs on.
    [[nodiscard]] static QString gl_requirement_message(int major, int minor, const QString& renderer,
                                                        bool on_macos =
#if defined(Q_OS_MACOS)
                                                            true
#else
                                                            false
#endif
    );
    /// VPORTS: how many tiles the model window is split into (1 = not split).
    [[nodiscard]] int tile_count() const {
        std::scoped_lock lock(camera_mutex_);
        return tiles_.size() > 1 ? static_cast<int>(tiles_.size()) : 1;
    }
    [[nodiscard]] std::string image_file_dialog() override;
    [[nodiscard]] std::string open_file_dialog(const std::string& filter) override;
    void set_open_file_dialog(std::function<std::string(const std::string&)> cb) { open_file_dialog_ = std::move(cb); }
    [[nodiscard]] std::string save_file_dialog(const std::string& filter, const std::string& suggested) override;
    void set_save_file_dialog(std::function<std::string(const std::string&, const std::string&)> cb) {
        save_file_dialog_ = std::move(cb);
    }
    void set_image_file_dialog(std::function<std::string()> cb) { image_file_dialog_ = std::move(cb); }
    void set_osnap_settings_callback(std::function<void()> cb) { osnap_settings_callback_ = std::move(cb); }
    /// What stands in the command line's input field (TEXT draws its line from it; the
    /// canvas prompt's own buffer takes its place in canvas mode).
    void set_typed_text(std::string text);
    /// A dialog-driven ghost of the selection (Rotate/Scale dialogs): mode 3 rotates
    /// about `a` by `param` radians, 4 scales about `a` by `param`; 0 clears.
    void set_dialog_ghost(int mode, core::Vec2 a, double param);
    /// The selection's drawn extents from the last snapshot (dialog defaults).
    bool selection_bounds(core::Vec2& mn, core::Vec2& mx) override;
    void set_match_cursor(bool on) override;

Q_SIGNALS:
    /// The render thread could not get the OpenGL the viewport needs (4.5 Core); `reason`
    /// is the text for the user (what was found, what is required, what to do). The host
    /// shows it and closes the application -- nothing is drawn after this.
    void viewportUnavailable(const QString& reason);
    void cursorWorldMoved(double x, double y);
    /// Cursor position in the viewport's logical local pixels (for anchoring DYN).
    void cursorScreenMoved(double px, double py);
    /// The constrained (ortho/polar/snap) world cursor during a preview (DYN reads
    /// this to show live length/angle/radius without recomputing geometry).
    void constrainedCursorMoved(double cx, double cy);
    /// A viewport pick/select interaction completed (so the host can re-acquire DYN
    /// focus -- it is only re-grabbed after a viewport mouse event, never on a timer).
    void pickerInteracted();

public:
    /// Cancel a grip drag if one is active, else the active command / selection.
    /// Public so the Dynamic Input field can route Esc here (it holds focus when on).
    void handle_escape();

    /// Latest measured frames-per-second (thread-safe).
    [[nodiscard]] double fps() const noexcept { return fps_.load(std::memory_order_relaxed); }

    /// Developer capture: the render thread writes its next frame -- the GL framebuffer
    /// itself, not a window grab, which comes back black for a GL surface under some
    /// compositors -- to `png_path`. Thread-safe. (MUSACAD_SCREENSHOT uses it.)
    void request_frame_capture(std::string png_path);
    /// Presentation (the listing screenshots): no frame-rate counter, no crosshair, and
    /// the real mouse ignored, so a picture shows the drawing and nothing of where the
    /// pointer happened to be.
    void set_presentation(bool on) noexcept {
        presentation_.store(on, std::memory_order_relaxed);
        presentation_cursor_.store(false, std::memory_order_relaxed);
        note_activity();
    }
    /// ... and, in presentation, a pointer resting at `world`: the crosshair, the canvas
    /// command entry, snaps, tracking and Dynamic Input follow it as they would the mouse.
    void set_presentation_cursor(core::Vec2 world);

    /// AutoCAD's multi-functional polyline grip menu (right-click on a grip while idle).
    void show_polyline_grip_menu(const core::GripInfo& grip, QPoint global);
    /// A dimension's grip menu: on its text, Stretch, Move with Dim Line, Move Text Only, Move
    /// with Leader, Above Dim Line, Center Vertically, Reset Text Position; on its other grips,
    /// Stretch, Continue Dimension, Baseline Dimension, Flip Arrow.
    void show_dimension_grip_menu(const core::GripInfo& grip, QPoint global);
    /// A line's or an arc's end: Stretch, Lengthen; an arc's middle: Stretch, Radius.
    void show_curve_grip_menu(const core::GripInfo& grip, QPoint global);
    /// A dynamic block's flip or visibility grip: turned over, or its states listed.
    void click_dynamic_grip(const core::GripInfo& grip, QPoint global);
    /// The grip's menu, when its object has one (a right-click on it, or resting on it).
    bool show_grip_menu(const core::GripInfo& grip, QPoint global);
    /// Dynamic Input's down arrow: the current prompt's [options] in a menu at the cursor;
    /// false when the prompt has none.
    bool show_prompt_options();
    [[nodiscard]] static bool has_grip_menu(const core::GripInfo& grip);
    /// The idle right-click menu (Repeat, Recent Input, Clipboard, Isolate, Select
    /// Similar, Quick Select, Deselect All, Undo / Redo, Properties).
    void show_context_menu(QPoint global, core::Vec2 world);
    /// Shift + right-click: AutoCAD's object snap menu (a snap for the next pick, the
    /// point filters, the settings).
    void show_osnap_menu(QPoint global);
    /// Hands the cursor to the geometry thread with the snaps in force for it.
    void submit_cursor(core::Vec2 world, double aperture);
    core::Vec2 last_cursor_world_{};
    double last_cursor_aperture_ = 0.0;
    std::function<void(bool)> polar_mode_callback_;
    std::function<void(bool)> otrack_mode_callback_;
    std::atomic<int> snap_type_{0}; ///< the published snap's type, for the tracking label
    QTimer* rest_timer_ = nullptr;  ///< fires once the cursor has rested (OTRACK acquires)
    QTimer* hatch_hover_timer_ = nullptr; ///< HATCH's pick preview: asked for once the cursor rests
    QTimer* grip_hover_timer_ = nullptr; ///< resting on a grip opens its menu (multi-functional grips)
    core::GripInfo grip_hover_{};        ///< the grip rested on
    bool grip_hovering_ = false;
    /// The snap under the cursor goes to the processor: a point rested on is acquired.
    void note_snap_for_tracking();
    /// The alignment paths in hand, dashed, the acquired points, and the tooltip.
    void append_tracking(render::RenderOverlay& ov, core::Vec2 cursor);
    /// Selection cycling: the objects under the last pick, offered as a list at the cursor.
    void show_cycle_menu();
    /// A finished selection gesture: the engine command(s), then the running command's
    /// "Select objects:" step hears about it.
    void finish_gesture();
    void submit_selection_preview(bool clear);
    [[nodiscard]] double pick_aperture(double dpr, double scale) const {
        return static_cast<double>(pickbox_) * dpr / scale;
    }

    /// Number of currently-selected entities (for enabling Modify buttons).
    [[nodiscard]] int selection_count() const noexcept {
        return selection_count_.load(std::memory_order_relaxed);
    }
    /// The kinds among the selected objects, one bit per core::EntityKind.
    /// BEDIT is open (the Block Editor tab shows).
    [[nodiscard]] bool block_test() const noexcept { return block_test_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool block_editor() const noexcept { return block_editor_.load(std::memory_order_relaxed); }
    [[nodiscard]] core::Vec2 selection_size() const noexcept {
        return {selection_w_.load(std::memory_order_relaxed), selection_h_.load(std::memory_order_relaxed)};
    }
    [[nodiscard]] std::uint32_t selection_kinds() const noexcept {
        return selection_kinds_.load(std::memory_order_relaxed);
    }

    /// Latest engine command-result message and its monotonically-rising version
    /// (so the command line can echo each new result once). Honest feedback from
    /// the geometry thread via the snapshot.
    [[nodiscard]] std::uint64_t status_version() const noexcept {
        return status_version_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::string last_status() const {
        std::scoped_lock lock(status_mutex_);
        return status_;
    }

    /// Number of line-segment vertices in the last consumed snapshot (test hook:
    /// proves geometry edits actually reach the rendered snapshot).
    [[nodiscard]] int line_vertex_count() const noexcept {
        return line_vertex_count_.load(std::memory_order_relaxed);
    }
    /// World AABB of the current geometry (for self-tests). Returns false if empty.
    [[nodiscard]] bool content_bounds(core::Vec2& mn, core::Vec2& mx) const override {
        std::scoped_lock lock(grips_mutex_);
        mn = bounds_min_;
        mx = bounds_max_;
        return has_bounds_;
    }

    /// Number of grips published for the selected set (test hook: proves grips show).
    [[nodiscard]] int grip_count() const {
        std::scoped_lock lock(grips_mutex_);
        return static_cast<int>(grips_cache_.size());
    std::vector<core::VisibilityMenu> visibility_menus_; ///< under grips_mutex_
    }
    /// The i-th cached grip (test hook for the real-window grip self-test).
    [[nodiscard]] core::GripInfo grip_info(int i) const {
        std::scoped_lock lock(grips_mutex_);
        return (i >= 0 && i < static_cast<int>(grips_cache_.size()))
                   ? grips_cache_[static_cast<std::size_t>(i)]
                   : core::GripInfo{};
    }

    /// The kind of entity under the cursor in the last snapshot, encoded as its
    /// EntityKind value + 1 (0 = nothing hovered). The smart DIM command reads this
    /// (via the processor) to preview the dimension type it will create.
    /// The object under the cursor is a closed polyline.
    [[nodiscard]] bool hovered_closed() const noexcept { return hovered_closed_.load(std::memory_order_relaxed); }
    [[nodiscard]] int hovered_block() const noexcept { return hovered_block_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::optional<core::EntityKind> hovered_kind() const noexcept {
        const int v = hovered_kind_.load(std::memory_order_relaxed);
        return v == 0 ? std::nullopt
                      : std::optional<core::EntityKind>{static_cast<core::EntityKind>(v - 1)};
    }

    /// Unsaved-changes flag and the document version (bumps on save/open/new),
    /// from the published snapshot -- drives the title bar and dirty prompts.
    [[nodiscard]] bool dirty() const noexcept { return dirty_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t document_version() const noexcept {
        return document_version_.load(std::memory_order_relaxed);
    }

    /// Multi-document: the open-document list (tab strip) + the active document id, as of
    /// the latest consumed snapshot. The GUI thread reads these to render the tabs/title.
    [[nodiscard]] std::vector<core::DocumentInfo> documents() const {
        std::scoped_lock lock(docs_mutex_);
        return docs_cache_;
    }
    /// How many saves the engine had run when documents() was as it is.
    [[nodiscard]] std::uint64_t saves_handled() const {
        std::scoped_lock lock(docs_mutex_);
        return saves_handled_cache_;
    }
    [[nodiscard]] std::uint64_t active_document_id() const {
        std::scoped_lock lock(docs_mutex_);
        return active_doc_id_cache_;
    }

    /// The published layer table + current layer (for the Layer Manager / combo).
    /// The current entity properties (colour / linetype / lineweight of new objects), as
    /// last published.
    [[nodiscard]] core::EntityProps current_props() const {
        std::scoped_lock lock(layers_mutex_);
        return current_props_;
    }
    [[nodiscard]] std::vector<core::Layer> layers() const {
        std::scoped_lock lock(layers_mutex_);
        return layers_;
    }
    /// Per layer: 1 when an entity is on it (All Used Layers).
    [[nodiscard]] std::vector<std::uint8_t> layer_used() const {
        std::scoped_lock lock(layers_mutex_);
        return layer_used_;
    }
    [[nodiscard]] std::uint16_t current_layer() const noexcept {
        return current_layer_.load(std::memory_order_relaxed);
    }
    /// VPLAYER: the layers frozen in the viewport being edited through (MSPACE), or
    /// nullopt when no viewport is current (the layer manager's "VP Freeze" column).
    [[nodiscard]] std::optional<std::vector<std::uint16_t>> mspace_frozen_layers() const {
        std::scoped_lock lock(layers_mutex_);
        if (!mspace_.active) {
            return std::nullopt;
        }
        return mspace_.frozen_layers;
    }

    /// Requests the camera frame this world-space AABB once the viewport size is
    /// known (applied on the first rendered frame).
    void set_initial_view(render::Vec2 min_world, render::Vec2 max_world) noexcept;

    void set_processor(command::CommandProcessor* processor) noexcept { processor_ = processor; }
    /// Push the latest published selection count into the processor (see the .cpp).
    void sync_selection_to_processor();
    /// Test hooks for the real-mouse capture harnesses: where a world point sits in this
    /// window's LOGICAL coordinates (what a synthetic QMouseEvent takes), and how many
    /// vertices the published grip/stretch preview currently holds.
    [[nodiscard]] core::Vec2 world_to_widget(core::Vec2 world);
    [[nodiscard]] int grip_preview_vertex_count() const noexcept {
        return grip_preview_count_.load(std::memory_order_relaxed);
    }
    /// The largest x of the published band (-inf when there is none): the self-test's
    /// check that a SCALE band sits where the factor puts it.
    [[nodiscard]] double grip_preview_max_x() const noexcept {
        return grip_preview_max_x_.load(std::memory_order_relaxed);
    }
    void set_modes(ViewportModes* modes) noexcept { modes_ = modes; }

    /// A double-click on a text-bearing entity (TEXT/MTEXT/QLEADER label): where it
    /// was hit (world), the pick aperture, the current content, and whether the
    /// editor should be multi-line. The host opens a (dark-themed) editor and, on
    /// confirm, submits an EditTextContentCommand at `at`.
    int mtext_editor(core::Vec2 at, std::string& content, double height, const std::string& font,
                     int& attach) override {
        return mtext_editor_callback_ ? mtext_editor_callback_(at, content, height, font, attach) : -1;
    }
    void set_mtext_editor_callback(std::function<int(core::Vec2, std::string&, double, const std::string&, int&)> cb) {
        mtext_editor_callback_ = std::move(cb);
    }
    struct TextEditRequest {
        render::Vec2 at;
        double pick_radius = 0.0;
        std::string content;
        bool multiline = false;
        double height = 2.5;
        std::string font;
        bool table_cell = false;
        int attach = -1; ///< an MTEXT's attachment, else -1
    };
    void set_text_edit_callback(std::function<void(const TextEditRequest&)> cb) {
        text_edit_callback_ = std::move(cb);
    }
    /// EATTEDIT / a double-click on a block reference with attributes: the host opens
    /// the attribute editor for `handle` with the live `values` (attdef order).
    struct AttribEditRequest {
        core::EntityHandle handle;
        std::uint16_t block = 0;
        std::vector<std::string> values;
        std::optional<core::Vec2> clicked; ///< where it was double-clicked; nothing for EATTEDIT
    };
    void set_attribute_edit_callback(std::function<void(const AttribEditRequest&)> cb) {
        attribute_edit_callback_ = std::move(cb);
    }
    void set_battman_callback(std::function<void()> cb) { battman_callback_ = std::move(cb); }
    /// The published block references with attributes (BATTMAN's reference counts).
    [[nodiscard]] std::vector<core::AttribEditTarget> attrib_targets() const {
        std::scoped_lock lock(grips_mutex_);
        return attrib_targets_;
    }

    /// Tab-to-tab drag: invoked on release of a selection-drag at the global drop point.
    /// The host maps it to a document tab and, if it lands on a different document,
    /// transfers the selection there and returns true (the drag is then consumed instead
    /// of performing a normal window-select).
    void set_selection_drop_callback(std::function<bool(QPoint)> cb) {
        selection_drop_cb_ = std::move(cb);
    }

    /// The aggregated property view of the current selection (PR palette). Copied
    /// lock-free under the cache lock; the UI never queries the store.
    [[nodiscard]] core::SelectionSummary selection_summary() const {
        std::scoped_lock lock(grips_mutex_);
        return selection_summary_;
    }
    /// PR command -> toggle the palette. The MainWindow (which owns the dock) sets
    /// this; ViewControl::open_properties() forwards to it on the GUI thread.
    void set_properties_toggle_callback(std::function<void()> cb) {
        properties_toggle_callback_ = std::move(cb);
    }
    /// DYNMODE turned Dynamic Input on or off: the MainWindow (which owns the F12 toggle)
    /// follows.
    void set_dyn_toggle_callback(std::function<void(bool)> cb) { dyn_toggle_callback_ = std::move(cb); }
    /// DWGIN/DWGOUT command -> the MainWindow (which owns the file dialogs + converter)
    /// runs the import/export. ViewControl::import_dwg/export_dwg forward to these.
    void set_dwg_import_callback(std::function<void()> cb) { dwg_import_callback_ = std::move(cb); }
    void set_dwg_export_callback(std::function<void()> cb) { dwg_export_callback_ = std::move(cb); }
    /// PLOT command -> the MainWindow opens the plot dialog. ViewControl::plot_dialog()
    /// forwards here on the GUI thread.
    void set_plot_dialog_callback(std::function<void()> cb) { plot_dialog_callback_ = std::move(cb); }
    /// OPTIONS command -> the MainWindow opens its Options dialog.
    void set_options_dialog_callback(std::function<void()> cb) { options_dialog_callback_ = std::move(cb); }
    /// The frame rate / frame time readout in the viewport corner (off by default; the
    /// Options dialog turns it on). Thread-safe: the render thread reads it every frame.
    void set_performance_overlay(bool on) {
        perf_overlay_.store(on, std::memory_order_relaxed);
        note_activity();
    }
    /// MATCHPROP: the MainWindow supplies the current Settings filter (from QSettings) and
    /// owns the modal Settings dialog. ViewControl::match_filter/match_settings_dialog
    /// forward here on the GUI thread.
    void set_match_filter_callback(std::function<core::MatchPropFilter()> cb) {
        match_filter_callback_ = std::move(cb);
    }
    void set_match_settings_callback(std::function<void()> cb) {
        match_settings_callback_ = std::move(cb);
    }
    /// Arm "pick a plot window": the next left-drag rectangle is delivered to `cb`
    /// instead of selecting. `cb(true, mn, mx)` for a real drag; `cb(false, …)` for a
    /// click-without-drag or Esc (cancel). The callback ALWAYS fires exactly once so the
    /// host can re-open the dialog either way (the user is never left with no dialog).
    void begin_plot_window_pick(std::function<void(bool, core::Vec2, core::Vec2)> cb) {
        plot_pick_callback_ = std::move(cb);
        plot_picking_ = true;
        selecting_ = false;
    }
    /// Cancel an armed plot-window pick (Esc) -- fires the callback with ok=false.
    void cancel_plot_window_pick() {
        if (plot_picking_) {
            plot_picking_ = false;
            selecting_ = false;
            if (auto cb = std::move(plot_pick_callback_)) {
                plot_pick_callback_ = nullptr;
                cb(false, {}, {});
            }
            rebuild_overlay();
        }
    }
    /// The current view's world-space rectangle (for the "Display" plot area).
    void view_world_rect(core::Vec2& out_min, core::Vec2& out_max) {
        std::scoped_lock lock(camera_mutex_);
        out_min = camera_.visible_min();
        out_max = camera_.visible_max();
    }

    [[nodiscard]] QPoint world_to_global(core::Vec2 world) const;
    /// Project a world point to active-tile-local device pixels, for
    /// anchoring on-geometry overlays such as the Dynamic-Input field tooltips.
    [[nodiscard]] core::Vec2 world_to_screen_px(core::Vec2 world) {
        std::scoped_lock lock(camera_mutex_);
        return camera_.world_to_screen(world);
    }
    /// Dynamic Input (F12): enable the on-canvas value fields. When on and a
    /// dimensional rubber-band is active, the viewport draws the value boxes ON the
    /// geometry (overlay-rendered, never an OS window) and captures dimension
    /// keystrokes (type without a click; Tab/Enter/Esc).
    void set_dyn_enabled(bool on);
    /// An answer of a command (the command line's echo): with Dynamic Input on, the canvas
    /// shows it for a few seconds, where the command line would have (it is hidden then).
    void add_canvas_message(const std::string& line);
    /// What the canvas shows of those answers now (tests).
    [[nodiscard]] std::vector<command::CanvasMessageLine> canvas_messages_shown() const;
    /// True while DYN is on AND a tip-driven rubber-band is active -- the viewport is
    /// capturing dimension keystrokes for the on-canvas fields.
    [[nodiscard]] bool dyn_capturing() const;
    /// Route one key into the on-canvas fields (digits/'.'/'-' edit, Tab/Shift-Tab
    /// switch, Enter commit, Backspace delete, letters -> option keyword). Returns true
    /// if consumed. Called from the app-wide event filter so dimension keystrokes reach
    /// the canvas fields regardless of which widget holds focus (the command line does
    /// by default). Enter/Backspace on an empty field return false so normal handling
    /// (e.g. Enter ends a LINE) still works.
    bool dyn_handle_key(int key, const QString& text);

    /// Command-control Enter/Space while a command is active (AutoCAD two-step): commit a
    /// pending typed value (dimensional rubber-band or sub-prompt) if there is one, else end
    /// the current step (which ends LINE at a next-point prompt). Called from the app-wide
    /// event filter's command-control carve-out so these keys are never swallowed by DYN.
    void dyn_end_step();

    /// The (UI-thread) font engine used to lay out TTF glyphs for the on-canvas
    /// command UI. A DEDICATED instance (not the geometry engine's) so the UI thread
    /// never shares a font face with the geometry thread.
    void set_font_engine(core::IFontEngine* fe) noexcept { font_engine_ = fe; }
    /// True while the on-canvas command-entry box is showing (idle command input).
    [[nodiscard]] bool cmd_entry_active() const noexcept { return cmd_active_; }
    /// Route one key into the idle command-entry box (letters/digits type, Down/Up/Tab
    /// navigate the autocomplete, Enter runs, Esc closes, Backspace edits). Returns true
    /// if consumed. Called from the app-wide event filter when idle + canvas mode.
    bool cmd_entry_handle_key(int key, const QString& text);
    bool cycle_lasso_mode();

    /// True while a command is active but NOT in a dimensional rubber-band -- the
    /// on-canvas sub-prompt cell (FILLET radius, CHAMFER distances, option keywords) is
    /// the input surface for this step.
    [[nodiscard]] bool sub_prompt_active() const;
    /// Route one key into the on-canvas sub-prompt field (printable edits, Enter commits
    /// to the next step, Backspace edits). Returns true if consumed. Esc returns false
    /// (the caller cancels). Called from the app-wide event filter.
    bool sub_prompt_handle_key(int key, const QString& text);

    // --- test / diagnostic accessors (real-window verification) ---
    [[nodiscard]] int cmd_suggestion_count() const noexcept {
        return static_cast<int>(cmd_suggestions_.size());
    }
    [[nodiscard]] std::string cmd_entry_text() const { return cmd_entry_; }
    [[nodiscard]] std::string sub_prompt_value() const { return sub_entry_; }
    [[nodiscard]] int dyn_field_count() const;           ///< 2 (rect/line), 1 (circle), else 0
    [[nodiscard]] int dyn_active_slot() const noexcept { return dyn_active_slot_; }
    [[nodiscard]] std::string dyn_value(int slot) const; ///< typed-or-live shown value
    [[nodiscard]] bool dyn_typing() const;               ///< capturing AND a buffer non-empty
    void dyn_test_type(const std::string& chars);        ///< tests: type into the active field
    void dyn_test_tab();                                 ///< tests: Tab to the next field
    bool dyn_test_commit();                              ///< tests: Enter (compose + submit)
    /// Project a world point to viewport screen pixels (device) -- used by tests to
    /// check a label sits on the rendered geometry.
    [[nodiscard]] core::Vec2 dyn_project(core::Vec2 world) {
        std::scoped_lock lock(camera_mutex_);
        return camera_.world_to_screen(world);
    }


    /// Snapshot of the editable text contents (for self-tests / observed-outcome
    /// checks). Copied under the cache lock.
    [[nodiscard]] std::vector<std::string> text_contents() const {
        std::scoped_lock lock(grips_mutex_);
        std::vector<std::string> out;
        out.reserve(text_targets_.size());
        for (const core::TextEditTarget& t : text_targets_) {
            out.push_back(t.content);
        }
        return out;
    }

protected:
    bool event(QEvent* event) override; // the surface going away stops the render thread
    void exposeEvent(QExposeEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    void start_render_thread();
    void stop_render_thread() noexcept;
    void render_loop(core::threading::stop_token token);
    struct RenderSession;
    std::unique_ptr<RenderSession> create_render_session();
    bool render_frame(RenderSession& state);
    /// Copies what the window and the commands read out of a snapshot.
    void publish_state(const core::RenderSnapshot& snap);
    void update_viewport_size() noexcept;
    void rebuild_overlay();
    /// Index of the cached grip within `radius_world` of `world`, or -1 (hit-test).
    [[nodiscard]] int grip_at(core::Vec2 world, double radius_world) const;

    core::GeometryEngine& engine_;

    mutable std::mutex camera_mutex_;
    render::Camera2D camera_; // guarded by camera_mutex_ -- the ACTIVE tile's camera when split
    // VPORTS: the model window's tiles (fewer than two = one whole-window view, and
    // `tiles_` is empty). The active tile's camera is `camera_`; the others keep theirs
    // here. `framed` says the tile has been fitted to the drawing once (a tile restored
    // with no view). All under camera_mutex_.
    struct Tile {
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 1.0;
        double y1 = 1.0;
        render::Camera2D camera;
        bool framed = false;
    };
    std::vector<Tile> tiles_;
    std::size_t active_tile_ = 0;
    std::uint32_t tiles_version_seen_ = 0; // the snapshot's vports_version last applied
    std::uint64_t tiles_doc_id_ = 0;       // the document `tiles_` belongs to
    struct TileState {
        std::vector<Tile> tiles;
        std::size_t active = 0;
        std::uint32_t version = 0;
    };
    std::unordered_map<std::uint64_t, TileState> doc_tiles_; // per-document tiles (tab switch)
    std::atomic<bool> tiles_split_{false}; // GUI-thread fast check: more than one tile in model space
    /// The active tile's framebuffer rectangle: origin (x, top) in window pixels (y down) and size.
    void active_tile_rect(int w, int h, double& x, double& top, double& tw, double& th) const;
    /// A window position in device pixels relative to the active tile (identity when not split).
    [[nodiscard]] core::Vec2 local_px(QPointF pos, double dpr) const;
    /// The tile under a window position, or the active one when not split.
    [[nodiscard]] std::size_t tile_at(QPointF pos, double dpr) const;
    void activate_tile(std::size_t index);
    /// Render thread: follow the store's tiled configuration (vports_version / a tab switch).
    void apply_tiles_from_snapshot(const core::RenderSnapshot& snap, int w, int h);
    // Per-document camera: each tab's view (zoom/pan) is remembered and restored on
    // switch. Render-thread-only (touched solely in the render loop), under camera_mutex_.
    std::unordered_map<std::uint64_t, render::Camera2D> doc_cameras_;
    std::uint64_t cam_doc_id_ = 0; // active document the camera currently reflects

    std::mutex overlay_mutex_;
    mutable std::mutex grid_mutex_;
    core::GridSettings grid_settings_{}; ///< GRID (guarded by grid_mutex_; read by the render thread)
    /// The overlay is published as an immutable shared object: the render thread takes
    /// a reference under the lock, never a copy. A rubber band or prompt with tens of
    /// thousands of glyph vertices used to be deep-copied on every frame.
    std::shared_ptr<const render::RenderOverlay> overlay_; // guarded by overlay_mutex_

    // On-canvas Dynamic Input (UI thread). The viewport owns the dimension input:
    // per-slot typed buffers (Length/Width or Length/Angle or Radius), the active
    // slot, and the last constrained cursor (for composing on Enter). Labels are
    // rebuilt into the overlay each frame; a typed value also pins that DOF in the
    // rubber-band (apply_dyn_lock) so the preview reflects it.
    bool dyn_enabled_ = false;
    /// DYNMODE's parts (1 pointer input, 2 dimensional input), DYNPROMPT (the prompt shown at
    /// the cursor) and DYNPIFORMAT (a next point's coordinates shown polar 0, Cartesian 1).
    std::atomic<int> dyn_bits_{3};
    std::atomic<int> dynprompt_{1};
    std::atomic<int> dynpiformat_{0};
    /// The cursor where the next point would go, in world (snaps and constraints applied).
    [[nodiscard]] core::Vec2 cursor_world_now();
    int dyn_active_slot_ = 0;
    std::array<std::string, 4> dyn_buf_{}; ///< by field slot (a hot grip's stretch has up to four)
    core::Vec2 dyn_cursor_{}; // last constrained cursor (world)
    [[nodiscard]] bool dyn_dimensional() const; ///< the live preview has on-canvas fields
    bool dyn_commit();                          ///< Enter: compose + submit; false if nothing typed
    void dyn_reset() noexcept {
        for (std::string& b : dyn_buf_) {
            b.clear();
        }
        dyn_active_slot_ = 0;
    }
    [[nodiscard]] bool dyn_any_typed() const noexcept {
        for (const std::string& b : dyn_buf_) {
            if (!b.empty()) {
                return true;
            }
        }
        return false;
    }
    /// The anchor a hot grip's stretch is measured from (command::grip_dyn_anchor), from the
    /// selection's grips.
    [[nodiscard]] std::optional<core::Vec2> grip_anchor_of(const core::GripInfo& grip, bool& radius);

    // On-canvas command entry (idle): the typed command text + autocomplete state. Built
    // into overlay_.command_ui each frame; keystrokes routed via the app-wide filter.
    core::IFontEngine* font_engine_ = nullptr; // UI-thread font face for TTF glyph fills
    std::string cmd_font_name_;                // a resolved outline face name (cached)
    /// Laid-out glyph runs and advances for the on-canvas command UI, keyed by (face,
    /// cap height, text), in LOCAL baseline coordinates. Prompt text does not change as
    /// the cursor moves -- only its anchor does -- so the per-move work is a translate of
    /// cached vertices rather than a re-walk of the font engine, which for a 50-character
    /// prompt was the whole of the "lag at the base point" (20 ms per mouse move).
    std::unordered_map<std::string, std::vector<render::CanvasGlyphVertex>> glyph_run_cache_;
    std::unordered_map<std::string, double> advance_cache_;
    [[nodiscard]] double cmd_advance(const std::string& text, double h);
    std::string cmd_entry_;                    // typed command text
    bool cmd_active_ = false;                  // entry box showing
    bool form_open_ = false;                   // a module's form is in its window: no prompt on the canvas
    core::Vec2 cmd_anchor_px_{};               // device-px anchor (fixed when it appears)
    int cmd_sel_ = 0;                          // highlighted suggestion
    std::vector<command::CommandSuggestion> cmd_suggestions_;
    void cmd_clear() noexcept;
    void cmd_recompute();                       ///< refresh suggestions + reset selection
    [[nodiscard]] std::string cmd_font() ;      ///< the resolved outline face (lazy)
    /// Append cached antialiased UI-font coverage at (ox, baseline_y), device pixels.
    void append_glyphs(const std::string& text, double ox, double baseline_y, double h,
                       std::vector<render::CanvasGlyphVertex>& out);
    void build_command_ui(render::CanvasCommandUI& ui); ///< lay out box + dropdown near cursor
    void build_message_ui(render::CanvasCommandUI& ui, render::CanvasCommandUI& entry); ///< the answers, at the bottom
    void canvas_message_tick();                         ///< repaint while an answer fades, then stop
    command::CanvasMessages canvas_messages_;
    QTimer* canvas_message_timer_ = nullptr;

    // On-canvas mid-command sub-prompt (FILLET radius, CHAMFER distances, option
    // keywords): the prompt label + an editable value/keyword field at the cursor,
    // shown whenever a command is active but NOT in a dimensional rubber-band.
    std::string sub_entry_; // typed value/keyword for the current sub-prompt
    std::string typed_text_; // the command line's input field, as typed
    void build_sub_prompt_ui(render::CanvasCommandUI& ui);
    [[nodiscard]] core::Vec2 dyn_viewport_size() const;
    void prepare_dyn_label(render::DynLabel& label, const std::string& caption = {});
    std::string fit_ui_text(const std::string& text, double h, double max_width, bool keep_end = false);

    // Selection drag state (UI thread).
    bool selecting_ = false;
    bool sel_additive_ = false;
    bool sel_toggle_ = false; ///< Shift held: a selected object comes out (PICKADD 2)
    core::Vec2 sel_start_screen_{};
    core::Vec2 sel_start_world_{};
    core::Vec2 sel_cur_world_{};
    /// Click-click box (PICKAUTO): an empty click started a window / crossing box that
    /// the next click finishes; `box_pending_` while it follows the cursor.
    bool box_pending_ = false;
    /// Lasso (PICKDRAG 2): press-and-drag draws a polygon; 1 window, 2 crossing, 3 fence.
    bool lasso_active_ = false;
    int lasso_mode_ = 1;
    std::vector<core::Vec2> lasso_world_;
    // The selection system variables.
    int pickbox_ = 10;
    int pickfirst_ = 1;
    int pickadd_ = 2;
    int pickauto_ = 1;
    int pickdrag_ = 2;
    int highlight_ = 1;
    int selectionpreview_ = 3;
    int selectioncycling_ = 2;
    // The grip variables: GRIPS (0 none, 1 shown), GRIPSIZE (half a grip in pixels), and
    // GRIPCOLOR / GRIPHOT as ACI numbers (0 here: the theme's own colours until set).
    std::atomic<int> grips_on_{1};
    std::atomic<int> gripsize_{5}; // AutoCAD's default
    std::atomic<int> gripcolor_{0};
    std::atomic<int> griphot_{0};
    std::atomic<int> griphover_{0};      ///< GRIPHOVER (0: the hot colour)
    int autosave_elapsed_ = -1; ///< minutes since the last automatic save (-1: none are made); GUI thread
    int savetime_ = 10; ///< SAVETIME: minutes between automatic saves (0: none); GUI thread
    std::atomic<int> gripobjlimit_{100}; ///< GRIPOBJLIMIT: no grips with more selected (0: no limit)
    std::atomic<int> transparencydisplay_{1}; ///< TRANSPARENCYDISPLAY / TPY: layer transparency shown
    std::atomic<int> ucsicon_{3};             ///< UCSICON: bit 1 on, bit 2 at the origin
    std::atomic<int> lwdisplay_{1};           ///< LWDISPLAY as the drawing has it (from the snapshot)
    std::uint64_t pick_candidates_seen_ = 0;
    std::vector<core::RenderSnapshot::PickCandidate> pick_candidates_; ///< under layers_mutex_
    core::RenderSnapshot::PurgeCandidates purge_;                      ///< under layers_mutex_
    std::vector<std::pair<std::string, bool>> groups_;                 ///< each group and whether it is selectable; under layers_mutex_
    double ltscale_ = 1.0;
    double celtscale_ = 1.0;
    std::string annotation_scale_ = "1:1";
    double annotation_factor_ = 1.0;
    bool psltscale_ = true;
    bool fillmode_ = true;
    std::uint8_t image_frame_ = 1;
    bool msltscale_ = true;
    std::uint8_t pickstyle_ = 1;
    bool object_isolation_ = false;
    std::function<void(bool)> quick_select_callback_;
    std::function<void()> purge_dialog_callback_;
    std::function<void()> find_dialog_callback_;
    std::function<void()> layer_walk_callback_;
    std::function<void()> text_style_callback_;
    std::function<void()> plot_preview_callback_;
    std::function<void()> export_pdf_callback_;
    std::function<void()> publish_callback_;
    std::function<void()> page_setup_callback_;
    std::function<void()> plot_style_callback_;
    std::function<void()> parameters_callback_;
    std::function<void(bool)> navbar_callback_;
    std::function<bool(const std::string&)> window_action_callback_;
    command::ScriptHost* script_host_ = nullptr;
    std::atomic<std::uint64_t> sync_id_{0};
    std::atomic<std::uint64_t> file_errors_{0};
    std::function<std::pair<std::vector<std::string>, std::string>()> workspace_list_callback_;
    std::function<int(std::vector<std::string>&)> tolerance_dialog_callback_;
    std::function<int(command::Form&)> form_dialog_callback_;
    std::function<std::shared_ptr<const core::GeometryStore>(std::uint64_t&, std::vector<core::EntityHandle>*)> drawing_copy_callback_;
    std::function<int(const std::string&, const std::vector<std::string>&, std::string&)> choose_dialog_callback_;
    std::function<int(std::string&)> field_dialog_callback_;
    std::function<bool(const std::string&, const std::string&, const std::string&)> workspace_op_callback_;
    std::function<int(command::InsertTableSettings&)> insert_table_callback_;
    std::function<int(command::DataExtractionSettings&)> data_extraction_callback_;
    std::function<int(command::QLeaderSettings&)> qleader_settings_callback_;
    std::function<int(bool&, core::Rgb&)> color_dialog_callback_;
    std::function<int(bool&, std::uint8_t&)> lineweight_dialog_callback_;
    std::function<void()> linetype_manager_callback_;
    /// The text or table cell nearest `world` within `pad` (what a double-click edits).
    bool text_target_at(core::Vec2 world, double pad, TextEditRequest& out);
    void retry_edit_text(core::Vec2 at, int tries); ///< edit_text_soon's later tries
    std::function<void()> view_manager_callback_;
    std::function<void()> layer_states_callback_;
    std::function<int(core::DimInspectCommand&)> dim_inspect_callback_;
    std::function<void()> table_style_dialog_callback_;
    std::function<void()> units_dialog_callback_;
    std::function<void()> quickcalc_callback_;
    std::function<void()> dwgprops_callback_;
    core::DrawingProps drawing_props_; ///< under layers_mutex_
    std::shared_ptr<const core::FieldObject> field_object_; ///< under layers_mutex_
    core::DrawingTimes times_;         ///< under layers_mutex_
    std::atomic<int> selection_count_{0};
    std::atomic<std::uint32_t> selection_kinds_{0};
    std::atomic<double> selection_w_{0.0};
    std::atomic<bool> block_editor_{false};
    std::atomic<bool> block_test_{false};
    std::atomic<double> selection_h_{0.0};
    std::atomic<int> line_vertex_count_{0};
    std::atomic<int> grip_preview_count_{0};
    std::atomic<double> grip_preview_max_x_{0.0};
    std::atomic<int> hovered_kind_{0}; // EntityKind+1, or 0 for nothing hovered
    std::atomic<bool> hovered_closed_{false};
    std::atomic<int> hovered_block_{-1};
    std::atomic<bool> dirty_{false};
    std::atomic<std::uint64_t> document_version_{0};

    // Multi-document tab list, cached from the snapshot for the GUI thread.
    mutable std::mutex docs_mutex_;
    std::vector<core::DocumentInfo> docs_cache_;
    std::uint64_t saves_handled_cache_ = 0;
    std::uint64_t active_doc_id_cache_ = 0;

    // Resolved object-dimension def points + the Standard style, cached from the
    // snapshot for the GUI-thread placement preview (Phase 16 Part C).
    mutable std::mutex pending_dim_mutex_;
    bool pending_dim_valid_ = false;
    core::Vec2 pdim_a_{};
    core::Vec2 pdim_b_{};
    core::Vec2 pdim_line_pt_{};
    std::uint8_t pdim_type_ = 0;
    double pdim_aux_ = 0.0;
    core::DimStyle pdim_style_{};

    // Grips of the selected set, cached from the snapshot for GUI-thread hit-testing,
    // plus the active grip-drag state (direct manipulation, Phase 17).
    mutable std::mutex grips_mutex_;
    std::vector<core::GripInfo> grips_cache_;
    std::vector<core::VisibilityMenu> visibility_menus_; ///< of the dynamic blocks selected
    std::vector<core::TextEditTarget> text_targets_; // for double-click-to-edit (same mutex)
    std::vector<core::AttribEditTarget> attrib_targets_; // EATTEDIT / double-click (same mutex)
    std::function<int(core::Vec2, std::string&, double, const std::string&, int&)> mtext_editor_callback_;
    std::function<void(const TextEditRequest&)> text_edit_callback_;
    std::function<void(const AttribEditRequest&)> attribute_edit_callback_;
    std::function<void()> battman_callback_;
    std::function<bool(QPoint)> selection_drop_cb_; // tab-to-tab drag (host maps to a tab)
    bool had_selection_at_press_ = false;           // a selection existed when a drag began
    core::SelectionSummary selection_summary_; // PR palette (same mutex)
    core::Vec2 bounds_min_{}; // content AABB (same mutex; for self-tests)
    core::Vec2 bounds_max_{};
    bool has_bounds_ = false;
    std::function<void()> properties_toggle_callback_;
    std::function<void(bool)> dyn_toggle_callback_;
    std::function<void()> dwg_import_callback_;
    std::function<void()> dwg_export_callback_;
    std::function<void()> plot_dialog_callback_;
    std::function<void()> options_dialog_callback_;
    std::function<void()> dimstyle_dialog_callback_;
    std::function<void(bool)> ortho_mode_callback_;
    std::function<void(bool)> snap_mode_callback_;
    std::function<void(bool)> grid_mode_callback_;
    std::function<bool()> grid_on_callback_;
    std::function<void()> layer_dialog_callback_;
    std::function<std::string()> prepare_paste_;
    std::function<bool(core::Vec2, bool)> paste_at_;
    // FILLET / CHAMFER's hover band, streamed only on change.
    bool fillet_preview_sent_ = false;
    core::Vec2 last_fillet_at_{};
    bool last_fillet_sharp_ = false;
    // TRIM / EXTEND's hover band, streamed only on change.
    bool trim_preview_sent_ = false;
    bool hatch_preview_sent_ = false;
    core::Vec2 last_trim_at_{};
    bool last_trim_extend_ = false;
    // PASTECLIP's band (the clip at the cursor), streamed only on change.
    bool paste_preview_sent_ = false;
    core::Vec2 last_paste_at_{};
    // TRIM / EXTEND Quick mode: a press on empty canvas, a drag from it the freehand path.
    bool freehand_pending_ = false;
    bool freehand_active_ = false;
    core::Vec2 freehand_start_screen_{};
    std::vector<core::Vec2> freehand_world_;
    std::function<core::MatchPropFilter()> match_filter_callback_;
    std::function<void()> match_settings_callback_;
    std::function<void(bool, core::Vec2, core::Vec2)> plot_pick_callback_; // armed window pick
    bool plot_picking_ = false;
    bool dragging_grip_ = false;
    /// Live STRETCH: the last cursor delta streamed to the engine's preview, so a
    /// redraw that did not move the cursor does not resubmit an identical preview.
    core::Vec2 last_stretch_delta_{};
    bool stretch_preview_sent_ = false;
    /// The live ROTATE / SCALE band streamed to the engine (TransformPreviewCommand) and
    /// the value it shows at the cursor: 1 = a scale factor, 2 = an angle in radians.
    core::TransformPreviewCommand last_transform_{};
    bool transform_preview_sent_ = false;
    double live_value_ = 0.0;
    int live_kind_ = 0;
    core::Vec2 grip_origin_{};
    core::Vec2 grip_press_screen_{};  ///< where the grip was pressed: a release there makes it hot
    core::GripInfo grip_pressed_{};   ///< the grip pressed
    std::vector<core::GripInfo> hot_grips_; ///< grips made hot with Shift + click
    core::GripDragCommand grip_begin_{};    ///< how the grip drag under way began
    core::Vec2 last_hot_grip_target_{}; ///< the last position streamed to a hot grip

    // Published layer table + current layer (for the Layer Manager / ribbon combo).
    mutable std::mutex layers_mutex_;
    std::vector<core::Layer> layers_;
    core::EntityProps current_props_{};
    std::atomic<std::uint16_t> current_layer_{0};

    // Engine command-result status, copied from the published snapshot.
    mutable std::mutex status_mutex_;
    std::string status_;
    std::atomic<std::uint64_t> status_version_{0};

    std::atomic<int> fb_width_{1};
    std::atomic<int> fb_height_{1};
    std::atomic<double> fps_{0.0};
    std::atomic<int> frames_rendered_{0};
    std::atomic<bool> zoom_extents_requested_{false};
    std::atomic<bool> capture_requested_{false}; ///< request_frame_capture pending
    std::mutex capture_mutex_;
    std::string capture_path_;
    std::atomic<bool> view_requested_{false}; ///< VIEW Restore: apply pending_view_* next frame
    core::Vec2 pending_view_center_{};
    double pending_view_scale_ = 1.0;
    std::vector<core::NamedView> named_views_; ///< under layers_mutex_
    std::vector<std::string> custom_patterns_; ///< under layers_mutex_
    std::vector<core::LayerGroupFilter> layer_filters_; ///< under layers_mutex_
    std::vector<std::string> layer_state_names_; ///< under layers_mutex_
    core::DrawingUnits units_{};                ///< under layers_mutex_
    std::uint8_t pdmode_ = 0;                   ///< under layers_mutex_
    double pdsize_ = 0.0;
    core::Vec2 limits_min_{0.0, 0.0};
    core::Vec2 limits_max_{420.0, 297.0};
    bool limits_on_ = false;
    core::Vec2 insbase_{0.0, 0.0};              ///< INSBASE, under layers_mutex_
    core::Ucs ucs_{};                           ///< the same
    std::vector<core::NamedUcs> named_ucs_;     ///< the same
    std::vector<core::ParameterInfo> parameters_;
    bool constraint_bars_ = true;
    std::vector<core::DataLink> data_links_;    ///< DATALINK, under layers_mutex_
    std::vector<std::uint8_t> layer_used_;      ///< under layers_mutex_
    std::vector<core::TextStyle> text_styles_;  ///< under layers_mutex_
    std::uint16_t current_text_style_ = 0;
    std::vector<core::DimStyle> dim_styles_;    ///< under layers_mutex_
    std::uint16_t current_dim_style_ = 0;
    std::vector<core::TableStyle> table_styles_; ///< under layers_mutex_
    std::vector<core::MLeaderStyle> mleader_styles_; ///< under layers_mutex_
    core::MLineSettings mline_settings_;              ///< under layers_mutex_
    std::uint16_t current_mleader_style_ = 0;
    std::uint16_t current_table_style_ = 0;
    std::vector<std::string> block_names_;      ///< under layers_mutex_
    core::EditedBlock edited_block_;            ///< under layers_mutex_
    std::vector<core::SelectedDim> selected_dims_; ///< under layers_mutex_ (written on the render thread)
    core::SelectedArray selected_array_;           ///< the same
    std::vector<std::vector<core::BlockAttDefInfo>> block_attdefs_; ///< under layers_mutex_
    std::shared_ptr<const std::vector<std::vector<core::Vec2>>> block_previews_; ///< under layers_mutex_
    StylePreviews style_previews_; ///< under layers_mutex_
    std::vector<core::LinetypeDef> linetypes_; ///< under layers_mutex_
    std::vector<core::LayoutInfo> layouts_;   ///< under layers_mutex_
    std::uint8_t active_space_ = 0;           ///< under layers_mutex_
    std::size_t embedded_images_ = 0;         ///< under layers_mutex_
    core::MspaceInfo mspace_;                 ///< under layers_mutex_
    std::vector<core::ViewportRect> viewport_rects_; ///< under layers_mutex_
    bool mspace_seen_ = false;                ///< render thread: last published MSPACE state
    core::Vec2 paper_cam_center_{};           ///< render thread: the sheet camera kept across MSPACE
    double paper_cam_scale_ = 0.0;
    std::function<void()> osnap_settings_callback_;
    std::function<std::string()> image_file_dialog_;
    std::function<std::string(const std::string&)> open_file_dialog_;
    std::function<std::string(const std::string&, const std::string&)> save_file_dialog_;
    QtImageDecoder image_decoder_; ///< raster decoding for the renderer's texture cache
    int dialog_ghost_mode_ = 0;
    core::Vec2 dialog_ghost_a_{};
    double dialog_ghost_param_ = 0.0;
    bool has_sel_bounds_ = false;               ///< under grips_mutex_
    core::Vec2 sel_bounds_min_{};
    core::Vec2 sel_bounds_max_{};

    // Cursor (device px) shared GUI->render for the crosshair.
    std::atomic<bool> cursor_inside_{false};
    std::atomic<bool> presentation_{false};
    std::atomic<bool> perf_overlay_{false};
    std::atomic<bool> presentation_cursor_{false};
    /// steady_clock nanoseconds of the mouse event that last set cursor_px_*: the render
    /// thread reads it when it samples the cursor and, after the swap, reports the
    /// input-to-present latency (MUSACAD_TIMING). Zero-cost otherwise.
    std::atomic<std::int64_t> cursor_stamp_ns_{0};
    std::atomic<double> cursor_px_x_{0.0};
    std::atomic<double> cursor_px_y_{0.0};
    // Latest snap (from the snapshot) shared render->GUI for click-time picking.
    std::atomic<bool> snap_has_{false};
    std::atomic<double> snap_x_{0.0};
    std::atomic<double> snap_y_{0.0};

    command::CommandProcessor* processor_ = nullptr;
    ViewportModes* modes_ = nullptr;

    bool panning_ = false;
    std::atomic<bool> pan_mode_{false};
    Qt::MouseButton pan_button_ = Qt::NoButton;
    double last_x_ = 0.0;
    double last_y_ = 0.0;
    bool camera_initialized_ = false;
    bool has_initial_view_ = false;
    render::Vec2 init_min_{};
    render::Vec2 init_max_{};

    // While the window is hidden the render thread is parked, its context released from the
    // surface, which the platform may destroy (#97). GUI thread: `park_requested_`; render
    // thread: `parked_` and `render_running_`. All under park_mutex_.
    void park_render_thread() noexcept;
    void unpark_render_thread() noexcept;
    std::mutex park_mutex_;
    std::condition_variable park_cv_;
    bool park_requested_ = false;
    // At rest (#110): every event on the window and every overlay or view change counts as
    // activity. The render thread draws at the display's rate while it comes and for half a
    // second after; otherwise only when the engine publishes a new drawing, and once a second
    // for anything that is not announced.
    std::atomic<std::uint64_t> activity_{0};
    void note_activity() noexcept { activity_.fetch_add(1, std::memory_order_relaxed); }
    bool parked_ = false;
    bool render_running_ = false;

    std::unique_ptr<QOffscreenSurface> cleanup_surface_;
    bool render_on_gui_ = false;
    std::unique_ptr<RenderSession> gui_render_;
    QTimer* gui_render_timer_ = nullptr;
    core::threading::jthread render_thread_;
};

} // namespace musacad::ui
