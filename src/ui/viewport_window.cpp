// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/viewport_window.hpp"
#include "musacad/core/crash_report.hpp"
#include "musacad/core/polyline_width.hpp"

#include "musacad/core/grips.hpp"

#include <QTextBoundaryFinder>

#include <array>
#include <vector>
#include <cctype>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

#include "musacad/command/command_processor.hpp"
#include "musacad/command/dyn_fields.hpp"
#include "musacad/core/font_engine.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/math/arc_construct.hpp"
#include "musacad/core/math/tangent_circle.hpp"
#include "musacad/core/polyline_ops.hpp"
#include "musacad/core/dimension.hpp"
#include "musacad/core/ellipse.hpp"
#include "musacad/core/polygon.hpp"
#include "musacad/core/spline_eval.hpp"
#include "musacad/core/text/stroke_font.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/text/text_frame.hpp"

#include <QDesktopServices>
#include <QUrl>
#include <QTimer>
#include <QCursor>
#include <QExposeEvent>
#include <QGuiApplication>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPolygon>
#include <QMenu>
#include <QOpenGLContext>
#include <QOffscreenSurface>
#include <QPlatformSurfaceEvent>
#include <QResizeEvent>
#include <QScreen>
#include <QImage>
#include <QOpenGLFunctions>
#include <QSurfaceFormat>
#include <QKeyEvent>
#include <QWheelEvent>

#include "musacad/render/frame_stats.hpp"
#include "musacad/render/gl_backend.hpp"
#include "musacad/render/prompt_tip.hpp"
#include "musacad/render/viewport_renderer.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {


namespace {
std::string overlay_text(double fps, double ms) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "FPS %d  %d MS", static_cast<int>(fps + 0.5),
                  static_cast<int>(ms + 0.5));
    return std::string(buf);
}

// Parse a Dynamic-Input field buffer to a number (nullopt if empty/invalid).
std::optional<double> dyn_parse(const std::string& s) {
    if (s.empty() || s == "-" || s == ".") {
        return std::nullopt;
    }
    try {
        std::size_t used = 0;
        const double v = std::stod(s, &used);
        return used == s.size() ? std::optional<double>(v) : std::nullopt;
    } catch (...) {
        return std::nullopt;
    }
}

// Compact decimal values in the same locale-independent grammar the input parser uses.
std::string dyn_format(double v) {
    QString value = QString::number(v, 'f', 4);
    while (value.endsWith(QLatin1Char('0'))) value.chop(1);
    if (value.endsWith(QLatin1Char('.'))) value.chop(1);
    return value == QLatin1String("-0") ? "0" : value.toStdString();
}

// Screen-space box helpers for the on-canvas command surfaces (filled quad / outline).
void ui_quad(std::vector<core::Vec2>& v, double x, double y, double w, double h) {
    v.push_back({x, y});     v.push_back({x + w, y});     v.push_back({x + w, y + h});
    v.push_back({x, y});     v.push_back({x + w, y + h}); v.push_back({x, y + h});
}
void ui_outline(std::vector<core::Vec2>& v, double x, double y, double w, double h) {
    v.push_back({x, y});        v.push_back({x + w, y});
    v.push_back({x + w, y});    v.push_back({x + w, y + h});
    v.push_back({x + w, y + h});v.push_back({x, y + h});
    v.push_back({x, y + h});    v.push_back({x, y});
}
} // namespace

// A render session owns its context and resources on one thread for its entire life.
// Cocoa runs sessions on the GUI thread; Linux and Windows run them on the worker.
struct ViewportWindow::RenderSession {
    QOpenGLContext context;
    QOffscreenSurface* cleanup_surface = nullptr; // created/destroyed on the GUI thread
    std::unique_ptr<render::GpuDevice> device;
    std::unique_ptr<render::GpuRenderTarget> target;
    std::unique_ptr<render::ViewportRenderer> renderer;
    render::FrameStats stats;
    bool smoke = std::getenv("MUSACAD_SMOKE") != nullptr;
    int smoke_frames = 0;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    double last_world_per_px = 0.0;
    bool pacing_enabled = false;
    bool timing = std::getenv("MUSACAD_TIMING") != nullptr;
    double period_ms = 0.0, render_max_ms = 0.0, slept_ms = 0.0, touch_ms = 0.0;
    bool paced = false;
    std::chrono::steady_clock::time_point refresh_anchor = std::chrono::steady_clock::now();
    std::int64_t last_stamp = 0;
    double lat_sum = 0.0, lat_max = 0.0;
    int lat_n = 0;

    ~RenderSession() {
        // The window may be hidden or its native surface gone. The offscreen surface
        // lets teardown release GL resources without binding a destroyed window.
        if (context.isValid() && cleanup_surface != nullptr) {
            context.makeCurrent(cleanup_surface);
        }
        renderer.reset();
        target.reset();
        device.reset();
        context.doneCurrent();
    }
};

ViewportWindow::ViewportWindow(core::GeometryEngine& engine, QWindow* parent)
    : QWindow(parent), engine_(engine) {
    setSurfaceType(QWindow::OpenGLSurface);
    QSurfaceFormat fmt;
    // Desktop OpenGL, said outright: left to its default, Qt asks NVIDIA's EGL (Wayland) for
    // OpenGL ES (QTBUG-105921), and there is no ES 4.1 to be had (#82).
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setVersion(4, 1);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setDepthBufferSize(24); // the scene's draw order (DRAWORDER) is drawn by depth
    fmt.setSwapInterval(1); // vsync
    setFormat(fmt);
#ifdef Q_OS_MACOS
    render_on_gui_ = true;
#else
    // Exercise the Cocoa scheduling/lifecycle path in Linux regression tests.
    render_on_gui_ = qEnvironmentVariableIsSet("MUSACAD_GUI_RENDER");
#endif
}

ViewportWindow::~ViewportWindow() { stop_render_thread(); }

void ViewportWindow::set_initial_view(render::Vec2 min_world, render::Vec2 max_world) noexcept {
    std::scoped_lock lock(camera_mutex_);
    init_min_ = min_world;
    init_max_ = max_world;
    has_initial_view_ = true;
}

void ViewportWindow::zoom_extents() {
    // Deferred to the render thread, which has the snapshot bounds.
    zoom_extents_requested_.store(true, std::memory_order_relaxed);
    note_activity();
}

void ViewportWindow::request_frame_capture(std::string png_path) {
    {
        std::scoped_lock lock(capture_mutex_);
        capture_path_ = std::move(png_path);
    }
    capture_requested_.store(true, std::memory_order_release);
    note_activity(); // make sure a frame is rendered
}

bool ViewportWindow::current_view(core::Vec2& center, double& scale) {
    std::scoped_lock lock(camera_mutex_);
    center = camera_.center();
    scale = camera_.scale();
    return scale > 0.0;
}

void ViewportWindow::set_view(core::Vec2 center, double scale) {
    {
        std::scoped_lock lock(camera_mutex_);
        pending_view_center_ = center;
        pending_view_scale_ = scale;
    }
    view_requested_.store(true, std::memory_order_relaxed); // applied on the render thread
    note_activity();
}

bool ViewportWindow::viewport_size(int& w, int& h) const {
    // Use the active tile's device pixels, matching the units of camera scale.
    std::scoped_lock lock(camera_mutex_);
    w = camera_.viewport_width();
    h = camera_.viewport_height();
    return w > 0 && h > 0;
}

std::vector<core::NamedView> ViewportWindow::named_views() {
    std::scoped_lock lock(layers_mutex_);
    return named_views_;
}

std::vector<std::string> ViewportWindow::custom_patterns() {
    std::scoped_lock lock(layers_mutex_);
    return custom_patterns_;
}

std::vector<core::LayerGroupFilter> ViewportWindow::layer_filters() {
    std::scoped_lock lock(layers_mutex_);
    return layer_filters_;
}

std::vector<std::string> ViewportWindow::layer_state_names() {
    std::scoped_lock lock(layers_mutex_);
    return layer_state_names_;
}

core::DrawingUnits ViewportWindow::units() {
    std::scoped_lock lock(layers_mutex_);
    return units_;
}

std::pair<std::uint8_t, double> ViewportWindow::point_display() {
    std::scoped_lock lock(layers_mutex_);
    return {pdmode_, pdsize_};
}

std::tuple<core::Vec2, core::Vec2, bool> ViewportWindow::limits() {
    std::scoped_lock lock(layers_mutex_);
    return {limits_min_, limits_max_, limits_on_};
}

std::pair<core::Ucs, std::vector<core::NamedUcs>> ViewportWindow::coordinate_systems() {
    std::scoped_lock lock(layers_mutex_);
    return {ucs_, named_ucs_};
}

std::vector<core::ParameterInfo> ViewportWindow::parameters() {
    std::scoped_lock lock(layers_mutex_);
    return parameters_;
}

bool ViewportWindow::constraint_bars() {
    std::scoped_lock lock(layers_mutex_);
    return constraint_bars_;
}

core::Vec2 ViewportWindow::insbase() {
    std::scoped_lock lock(layers_mutex_);
    return insbase_;
}

std::vector<core::DataLink> ViewportWindow::data_links() {
    std::scoped_lock lock(layers_mutex_);
    return data_links_;
}

std::vector<core::TextStyle> ViewportWindow::text_styles() {
    std::scoped_lock lock(layers_mutex_);
    return text_styles_;
}

std::uint16_t ViewportWindow::current_text_style() {
    std::scoped_lock lock(layers_mutex_);
    return current_text_style_;
}

std::vector<core::DimStyle> ViewportWindow::dim_styles() {
    std::scoped_lock lock(layers_mutex_);
    return dim_styles_;
}

std::uint16_t ViewportWindow::current_dim_style() {
    std::scoped_lock lock(layers_mutex_);
    return current_dim_style_;
}

std::vector<core::TableStyle> ViewportWindow::table_styles() {
    std::scoped_lock lock(layers_mutex_);
    return table_styles_;
}

std::uint16_t ViewportWindow::current_table_style() {
    std::scoped_lock lock(layers_mutex_);
    return current_table_style_;
}

core::MLineSettings ViewportWindow::mline_settings() {
    std::scoped_lock lock(layers_mutex_);
    return mline_settings_;
}

std::vector<core::MLeaderStyle> ViewportWindow::mleader_styles() {
    std::scoped_lock lock(layers_mutex_);
    return mleader_styles_;
}

std::uint16_t ViewportWindow::current_mleader_style() {
    std::scoped_lock lock(layers_mutex_);
    return current_mleader_style_;
}

core::SelectedArray ViewportWindow::selected_array() {
    std::scoped_lock lock(layers_mutex_);
    return selected_array_;
}

std::vector<core::SelectedDim> ViewportWindow::selected_dims() {
    std::scoped_lock lock(layers_mutex_);
    return selected_dims_;
}

core::EditedBlock ViewportWindow::edited_block() {
    std::scoped_lock lock(layers_mutex_);
    return edited_block_;
}

std::vector<std::string> ViewportWindow::block_names() {
    std::scoped_lock lock(layers_mutex_);
    return block_names_;
}

std::shared_ptr<const std::vector<std::vector<core::Vec2>>> ViewportWindow::block_previews() {
    std::scoped_lock lock(layers_mutex_);
    return block_previews_;
}

ViewportWindow::StylePreviews ViewportWindow::style_previews() {
    std::scoped_lock lock(layers_mutex_);
    return style_previews_;
}

std::vector<core::LinetypeDef> ViewportWindow::linetypes() {
    std::scoped_lock lock(layers_mutex_);
    return linetypes_;
}

std::vector<std::vector<core::BlockAttDefInfo>> ViewportWindow::block_attdefs() {
    std::scoped_lock lock(layers_mutex_);
    return block_attdefs_;
}

std::vector<core::LayoutInfo> ViewportWindow::layouts() {
    std::scoped_lock lock(layers_mutex_);
    return layouts_;
}

std::uint8_t ViewportWindow::active_space() {
    std::scoped_lock lock(layers_mutex_);
    return active_space_;
}

std::size_t ViewportWindow::embedded_image_count() {
    std::scoped_lock lock(layers_mutex_);
    return embedded_images_;
}

bool ViewportWindow::mspace_active() {
    std::scoped_lock lock(layers_mutex_);
    return mspace_.active;
}

void ViewportWindow::zoom_scale(double factor) {
    std::scoped_lock lock(camera_mutex_);
    const double cx = static_cast<double>(camera_.viewport_width()) * 0.5;
    const double cy = static_cast<double>(camera_.viewport_height()) * 0.5;
    camera_.zoom_about({cx, cy}, factor);
}

void ViewportWindow::open_properties() {
    // The processor runs on the GUI thread, so forwarding directly is safe.
    if (properties_toggle_callback_) {
        properties_toggle_callback_();
    }
}

int ViewportWindow::selection_setting(const std::string& name) const {
    if (name == "PICKBOX") return pickbox_;
    if (name == "PICKFIRST") return pickfirst_;
    if (name == "PICKADD") return pickadd_;
    if (name == "PICKAUTO") return pickauto_;
    if (name == "PICKDRAG") return pickdrag_;
    if (name == "HIGHLIGHT") return highlight_;
    if (name == "SELECTIONPREVIEW") return selectionpreview_;
    if (name == "SELECTIONCYCLING") return selectioncycling_;
    if (name == "GRIPS") return grips_on_.load();
    if (name == "GRIPSIZE") return gripsize_.load();
    if (name == "GRIPCOLOR") return gripcolor_.load() == 0 ? 150 : gripcolor_.load();
    if (name == "GRIPHOT") return griphot_.load() == 0 ? 12 : griphot_.load();
    if (name == "GRIPHOVER") return griphover_.load() == 0 ? 11 : griphover_.load();
    if (name == "DYNMODE") return dyn_enabled_ ? dyn_bits_.load() : -dyn_bits_.load();
    if (name == "DYNPROMPT") return dynprompt_.load();
    if (name == "DYNPIFORMAT") return dynpiformat_.load();
    if (name == "GRIPOBJLIMIT") return gripobjlimit_.load();
    if (name == "TRANSPARENCYDISPLAY") return transparencydisplay_.load();
    if (name == "UCSICON") return ucsicon_.load();
    if (name == "LWDISPLAY") return lwdisplay_.load();
    if (name == "SAVETIME") return savetime_;
    return 0;
}

int ViewportWindow::autosave_seconds_left() const {
    if (savetime_ == 0 || autosave_elapsed_ < 0) {
        return -1;
    }
    return std::max(0, savetime_ - autosave_elapsed_) * 60;
}

std::optional<bool> ViewportWindow::group_selectable(const std::string& name) const {
    const auto same = [&](const std::string& other) {
        return other.size() == name.size() &&
               std::equal(other.begin(), other.end(), name.begin(), [](char a, char b) {
                   return std::toupper(static_cast<unsigned char>(a)) == std::toupper(static_cast<unsigned char>(b));
               });
    };
    std::scoped_lock lock(layers_mutex_);
    for (const auto& [group, selectable] : groups_) {
        if (same(group)) {
            return selectable;
        }
    }
    return std::nullopt;
}

bool ViewportWindow::set_selection_setting(const std::string& name, int value) {
    note_activity(); // grips, highlight, UCS icon ...: drawn by the next frame
    const auto in = [value](int lo, int hi) { return value >= lo && value <= hi; };
    if (name == "PICKBOX" && in(0, 50)) {
        pickbox_ = value;
    } else if (name == "SAVETIME" && in(0, 600)) {
        savetime_ = value;
    } else if (name == "PICKFIRST" && in(0, 1)) {
        pickfirst_ = value;
    } else if (name == "PICKADD" && in(0, 2)) {
        pickadd_ = value;
    } else if (name == "PICKAUTO" && in(0, 1)) {
        pickauto_ = value;
    } else if (name == "PICKDRAG" && in(0, 2)) {
        pickdrag_ = value;
    } else if (name == "HIGHLIGHT" && in(0, 1)) {
        highlight_ = value;
    } else if (name == "SELECTIONPREVIEW" && in(0, 3)) {
        selectionpreview_ = value;
    } else if (name == "SELECTIONCYCLING" && (value == 0 || value == 2)) {
        selectioncycling_ = value;
    } else if (name == "GRIPS" && in(0, 1)) {
        grips_on_ = value;
    } else if (name == "GRIPSIZE" && in(1, 255)) {
        gripsize_ = value;
    } else if (name == "GRIPCOLOR" && in(1, 255)) {
        gripcolor_ = value;
    } else if (name == "GRIPHOT" && in(1, 255)) {
        griphot_ = value;
    } else if (name == "GRIPHOVER" && in(1, 255)) {
        griphover_ = value;
    } else if (name == "DYNMODE" && in(-3, 3)) {
        // 1 pointer input, 2 dimensional input, 3 both; 0 off; negative: off, the parts kept
        // for F12 to turn back on.
        if (value != 0) {
            dyn_bits_ = value < 0 ? -value : value;
        }
        const bool on = value > 0;
        if (on != dyn_enabled_) {
            if (dyn_toggle_callback_) {
                dyn_toggle_callback_(on);
            } else {
                set_dyn_enabled(on);
            }
        }
    } else if (name == "DYNPROMPT" && in(0, 1)) {
        dynprompt_ = value;
    } else if (name == "DYNPIFORMAT" && in(0, 1)) {
        dynpiformat_ = value;
    } else if (name == "GRIPOBJLIMIT" && in(0, 32767)) {
        gripobjlimit_ = value;
    } else if (name == "TRANSPARENCYDISPLAY" && in(0, 1)) {
        transparencydisplay_ = value;
    } else if (name == "UCSICON" && in(0, 3)) {
        ucsicon_ = value;
    } else if (name == "LWDISPLAY" && in(0, 1)) {
        lwdisplay_ = value;
        engine_.submit(core::SetLineweightDisplayCommand{value != 0});
    } else {
        return false;
    }
    rebuild_overlay();
    return true;
}

bool ViewportWindow::quick_select_dialog(bool filter) {
    if (!quick_select_callback_) {
        return false;
    }
    quick_select_callback_(filter);
    return true;
}

bool ViewportWindow::view_manager() {
    if (!view_manager_callback_) {
        return false;
    }
    view_manager_callback_();
    return true;
}

bool ViewportWindow::table_style_dialog() {
    if (!table_style_dialog_callback_) {
        return false;
    }
    table_style_dialog_callback_();
    return true;
}

int ViewportWindow::dim_inspect_dialog(core::DimInspectCommand& io) {
    return dim_inspect_callback_ ? dim_inspect_callback_(io) : -1;
}

bool ViewportWindow::layer_states_manager() {
    if (!layer_states_callback_) {
        return false;
    }
    layer_states_callback_();
    return true;
}

bool ViewportWindow::plot_preview() {
    if (!plot_preview_callback_) {
        return false;
    }
    plot_preview_callback_();
    return true;
}

bool ViewportWindow::export_pdf() {
    if (!export_pdf_callback_) {
        return false;
    }
    export_pdf_callback_();
    return true;
}

bool ViewportWindow::publish() {
    if (!publish_callback_) {
        return false;
    }
    publish_callback_();
    return true;
}

bool ViewportWindow::text_target_at(core::Vec2 world, double pad, TextEditRequest& out) {
    std::scoped_lock lock(grips_mutex_);
    const core::TextEditTarget* target = core::text_edit_target_at(text_targets_, world, pad);
    if (target == nullptr) return false;
    out = TextEditRequest{world, pad, target->content, target->multiline, target->height, target->font,
                          target->handle.kind == core::EntityKind::Table, target->attach};
    return true;
}

bool ViewportWindow::edit_text_at(core::Vec2 at) {
    if (!text_edit_callback_) {
        return false;
    }
    double scale = 1.0;
    {
        std::scoped_lock lock(camera_mutex_);
        scale = camera_.scale();
    }
    const double pad = pick_aperture(devicePixelRatio(), scale);
    TextEditRequest request;
    if (!text_target_at(at, pad, request)) {
        return false;
    }
    text_edit_callback_(request);
    return true;
}

bool ViewportWindow::edit_text_soon(core::Vec2 at) {
    if (!text_edit_callback_) {
        return false;
    }
    QTimer::singleShot(50, this, [this, at] { retry_edit_text(at, 1); });
    return true;
}

void ViewportWindow::retry_edit_text(core::Vec2 at, int tries) {
    // Tried every 50 ms for up to two seconds: the table appears once the engine has
    // added it and the snapshot carries its cells.
    if (edit_text_at(at) || tries >= 40) {
        return;
    }
    QTimer::singleShot(50, this, [this, at, tries] { retry_edit_text(at, tries + 1); });
}

int ViewportWindow::select_color_dialog(bool& by_layer, core::Rgb& color) {
    return color_dialog_callback_ ? color_dialog_callback_(by_layer, color) : -1;
}

int ViewportWindow::lineweight_dialog(bool& by_layer, std::uint8_t& lineweight) {
    return lineweight_dialog_callback_ ? lineweight_dialog_callback_(by_layer, lineweight) : -1;
}

bool ViewportWindow::linetype_manager() {
    if (!linetype_manager_callback_) {
        return false;
    }
    linetype_manager_callback_();
    return true;
}

int ViewportWindow::qleader_settings_dialog(command::QLeaderSettings& io) {
    return qleader_settings_callback_ ? qleader_settings_callback_(io) : -1;
}

int ViewportWindow::data_extraction_dialog(command::DataExtractionSettings& io) {
    return data_extraction_callback_ ? data_extraction_callback_(io) : -1;
}

int ViewportWindow::insert_table_dialog(command::InsertTableSettings& io) {
    return insert_table_callback_ ? insert_table_callback_(io) : -1;
}

bool ViewportWindow::window_action(const std::string& action) {
    return window_action_callback_ && window_action_callback_(action);
}

bool ViewportWindow::set_navbar(bool on) {
    if (!navbar_callback_) {
        return false;
    }
    navbar_callback_(on);
    return true;
}

bool ViewportWindow::parameters_manager() {
    if (!parameters_callback_) {
        return false;
    }
    parameters_callback_();
    return true;
}

bool ViewportWindow::plot_style_manager() {
    if (!plot_style_callback_) {
        return false;
    }
    plot_style_callback_();
    return true;
}

bool ViewportWindow::page_setup_manager() {
    if (!page_setup_callback_) {
        return false;
    }
    page_setup_callback_();
    return true;
}

bool ViewportWindow::text_style_dialog() {
    if (!text_style_callback_) {
        return false;
    }
    text_style_callback_();
    return true;
}

bool ViewportWindow::layer_walk_dialog() {
    if (!layer_walk_callback_) {
        return false;
    }
    layer_walk_callback_();
    return true;
}

std::shared_ptr<const core::FieldObject> ViewportWindow::field_object() {
    const std::scoped_lock lock(layers_mutex_);
    return field_object_;
}

bool ViewportWindow::find_dialog() {
    if (!find_dialog_callback_) {
        return false;
    }
    find_dialog_callback_();
    return true;
}

bool ViewportWindow::purge_dialog() {
    if (!purge_dialog_callback_) {
        return false;
    }
    purge_dialog_callback_();
    return true;
}

bool ViewportWindow::units_dialog() {
    if (!units_dialog_callback_) {
        return false;
    }
    units_dialog_callback_();
    return true;
}

bool ViewportWindow::quickcalc_dialog() {
    if (!quickcalc_callback_) {
        return false;
    }
    quickcalc_callback_();
    return true;
}

bool ViewportWindow::dwgprops_dialog() {
    if (!dwgprops_callback_) {
        return false;
    }
    dwgprops_callback_();
    return true;
}

void ViewportWindow::finish_gesture() {
    submit_selection_preview(true);
    if (processor_ != nullptr && processor_->in_selection_phase()) {
        processor_->notify_selection_gesture();
    }
}

void ViewportWindow::submit_selection_preview(bool clear) {
    // SELECTIONPREVIEW bit 1: idle; bit 2: at a command's Select objects prompt.
    const bool at_prompt = processor_ != nullptr && processor_->in_selection_phase();
    const bool allowed = (selectionpreview_ & (at_prompt ? 2 : 1)) != 0;
    if (clear || !allowed) {
        if (!clear) {
            return;
        }
        engine_.submit(core::SelectPreviewCommand{});
        return;
    }
    core::SelectPreviewCommand pv;
    if (lasso_active_) {
        pv.polygon = lasso_world_;
        pv.crossing = lasso_mode_ == 2;
        pv.fence = lasso_mode_ == 3;
    } else {
        const double cx = cursor_px_x_.load(std::memory_order_relaxed);
        pv.min = {std::min(sel_start_world_.x, sel_cur_world_.x), std::min(sel_start_world_.y, sel_cur_world_.y)};
        pv.max = {std::max(sel_start_world_.x, sel_cur_world_.x), std::max(sel_start_world_.y, sel_cur_world_.y)};
        pv.crossing = cx < sel_start_screen_.x;
    }
    engine_.submit(std::move(pv));
}

void ViewportWindow::show_cycle_menu() {
    std::vector<core::RenderSnapshot::PickCandidate> cands;
    {
        std::scoped_lock lock(layers_mutex_);
        cands = pick_candidates_;
    }
    if (cands.size() < 2 || processor_ == nullptr) {
        return;
    }
    QMenu menu;
    menu.setObjectName(QStringLiteral("SelectionCycling"));
    std::vector<QAction*> acts;
    for (const auto& c : cands) {
        acts.push_back(menu.addAction(QString::fromStdString(c.name)));
    }
    QAction* chosen = menu.exec(QCursor::pos());
    for (std::size_t i = 0; i < acts.size(); ++i) {
        if (acts[i] == chosen) {
            const bool at_prompt = processor_->in_selection_phase();
            engine_.submit(core::SelectHandleCommand{cands[i].handle, at_prompt, at_prompt});
            if (at_prompt) {
                processor_->notify_selection_gesture();
            }
            break;
        }
    }
    rebuild_overlay();
}

void ViewportWindow::show_context_menu(QPoint global, core::Vec2 /*world*/) {
    if (processor_ == nullptr) {
        return;
    }
    const bool has_sel = selection_count_.load(std::memory_order_relaxed) > 0;
    QMenu menu;
    menu.setObjectName(QStringLiteral("ViewportContextMenu"));
    const std::string last = processor_->last_command();
    QAction* repeat = nullptr;
    if (!last.empty()) {
        repeat = menu.addAction(Text::tr("Repeat %1").arg(QString::fromStdString(last).toUpper()));
    }
    QMenu* recent = menu.addMenu(Text::tr("Recent Input"));
    recent->setObjectName(QStringLiteral("RecentCommandsMenu"));
    std::vector<std::pair<QAction*, std::string>> recents;
    const auto& hist = processor_->recent_commands();
    for (auto it = hist.rbegin(); it != hist.rend() && recents.size() < 10; ++it) {
        recents.emplace_back(recent->addAction(QString::fromStdString(*it)), *it);
    }
    recent->setEnabled(!recents.empty());
    menu.addSeparator();
    QMenu* clip = menu.addMenu(Text::tr("Clipboard"));
    QAction* cut = clip->addAction(Text::tr("Cut"));
    QAction* copy = clip->addAction(Text::tr("Copy"));
    QAction* paste = clip->addAction(Text::tr("Paste"));
    cut->setEnabled(has_sel);
    copy->setEnabled(has_sel);
    QMenu* iso = menu.addMenu(Text::tr("Isolate"));
    QAction* isolate = iso->addAction(Text::tr("Isolate Objects"));
    QAction* hide = iso->addAction(Text::tr("Hide Objects"));
    QAction* end_iso = iso->addAction(Text::tr("End Object Isolation"));
    isolate->setEnabled(has_sel);
    hide->setEnabled(has_sel);
    end_iso->setEnabled(object_isolation());
    menu.addSeparator();
    QAction* erase = has_sel ? menu.addAction(Text::tr("Erase")) : nullptr;
    QAction* similar = menu.addAction(Text::tr("Select Similar"));
    similar->setEnabled(has_sel);
    QAction* qselect = menu.addAction(Text::tr("Quick Select\u2026"));
    QAction* deselect = menu.addAction(Text::tr("Deselect All"));
    deselect->setEnabled(has_sel);
    menu.addSeparator();
    QAction* undo = menu.addAction(Text::tr("Undo"));
    QAction* redo = menu.addAction(Text::tr("Redo"));
    menu.addSeparator();
    QAction* props = menu.addAction(Text::tr("Properties"));
    QAction* chosen = menu.exec(global);
    if (chosen == nullptr) {
        return;
    }
    const auto run = [this](const char* alias) { processor_->start_command(alias); };
    if (chosen == repeat) {
        run(last.c_str());
    } else if (chosen == cut) {
        run("CUTCLIP");
    } else if (chosen == copy) {
        run("COPYCLIP");
    } else if (chosen == paste) {
        run("PASTECLIP");
    } else if (chosen == isolate) {
        run("ISOLATEOBJECTS");
    } else if (chosen == hide) {
        run("HIDEOBJECTS");
    } else if (chosen == end_iso) {
        run("UNISOLATEOBJECTS");
    } else if (chosen == erase) {
        run("ERASE");
    } else if (chosen == similar) {
        run("SELECTSIMILAR");
    } else if (chosen == qselect) {
        run("QSELECT");
    } else if (chosen == deselect) {
        engine_.submit(core::ClearSelectionCommand{});
    } else if (chosen == undo) {
        processor_->undo();
    } else if (chosen == redo) {
        processor_->redo();
    } else if (chosen == props) {
        open_properties();
    } else {
        for (const auto& [a, text] : recents) {
            if (a == chosen) {
                processor_->start_command(text);
                break;
            }
        }
    }
    rebuild_overlay();
}

void ViewportWindow::import_dwg() {
    if (dwg_import_callback_) {
        dwg_import_callback_();
    }
}

void ViewportWindow::export_dwg() {
    if (dwg_export_callback_) {
        dwg_export_callback_();
    }
}

void ViewportWindow::plot_dialog() {
    if (plot_dialog_callback_) {
        plot_dialog_callback_();
    }
}

bool ViewportWindow::dimstyle_dialog() {
    if (!dimstyle_dialog_callback_) {
        return false;
    }
    dimstyle_dialog_callback_();
    return true;
}

void ViewportWindow::options_dialog() {
    if (options_dialog_callback_) {
        options_dialog_callback_();
    }
}

core::MatchPropFilter ViewportWindow::match_filter() const {
    return match_filter_callback_ ? match_filter_callback_() : core::MatchPropFilter{};
}

void ViewportWindow::match_settings_dialog() {
    if (match_settings_callback_) {
        match_settings_callback_(); // MainWindow owns the modal dialog (GUI thread)
    }
}

std::uint32_t ViewportWindow::snap_mask() const {
    return modes_ ? modes_->snap_mask.load(std::memory_order_relaxed) : core::kAllSnaps;
}

void ViewportWindow::set_snap_mask(std::uint32_t mask) {
    if (modes_) {
        modes_->snap_mask.store(mask, std::memory_order_relaxed);
    }
}

std::string ViewportWindow::image_file_dialog() {
    return image_file_dialog_ ? image_file_dialog_() : std::string();
}

std::string ViewportWindow::open_file_dialog(const std::string& filter) {
    return open_file_dialog_ ? open_file_dialog_(filter) : std::string();
}

std::string ViewportWindow::save_file_dialog(const std::string& filter, const std::string& suggested) {
    return save_file_dialog_ ? save_file_dialog_(filter, suggested) : std::string();
}

void ViewportWindow::set_typed_text(std::string text) {
    if (text == typed_text_) {
        return;
    }
    typed_text_ = std::move(text);
    if (processor_ != nullptr && processor_->preview().kind == command::PreviewKind::Text) {
        rebuild_overlay();
    }
}

void ViewportWindow::submit_cursor(core::Vec2 world, double aperture) {
    last_cursor_world_ = world;
    last_cursor_aperture_ = aperture;
    bool osnap = modes_ == nullptr || modes_->osnap.load(std::memory_order_relaxed);
    std::uint32_t mask =
        modes_ ? modes_->snap_mask.load(std::memory_order_relaxed) : core::kAllSnaps;
    if (processor_ != nullptr) {
        osnap = processor_->effective_osnap(osnap); // Shift + A, Shift + D
        // A snap typed for the next pick stands in for the running ones (and works with
        // OSNAP off); NON switches them all off for it.
        if (const auto once = processor_->snap_override()) {
            mask = *once;
            osnap = mask != 0;
        }
    }
    // The pick aperture is always sent (it drives the rollover hover-pick too);
    // the `osnap` flag gates only the snap-point computation.
    core::SetCursorCommand cmd{world, aperture, osnap, mask, {}, false};
    if (processor_ != nullptr) {
        if (const auto from = processor_->active_from()) {
            cmd.from = *from;
            cmd.has_from = true;
        }
    }
    engine_.submit(cmd);
}

void ViewportWindow::set_presentation_cursor(core::Vec2 world) {
    core::Vec2 px;
    double scale = 1.0;
    {
        std::scoped_lock lock(camera_mutex_);
        px = camera_.world_to_screen(world);
        scale = camera_.scale();
    }
    cursor_px_x_.store(px.x, std::memory_order_relaxed);
    cursor_px_y_.store(px.y, std::memory_order_relaxed);
    cursor_inside_.store(true, std::memory_order_relaxed);
    presentation_cursor_.store(true, std::memory_order_relaxed);
    constexpr double kApertonPx = 10.0;
    const double aperture = kApertonPx * devicePixelRatio() / std::max(scale, 1e-12);
    if (processor_ != nullptr) {
        processor_->set_pick_radius(aperture);
        std::optional<core::Vec2> snap;
        if (snap_has_.load(std::memory_order_relaxed)) {
            snap = core::Vec2{snap_x_.load(std::memory_order_relaxed), snap_y_.load(std::memory_order_relaxed)};
        }
        processor_->set_cursor_world(processor_->resolve_pick(world, snap));
    }
    submit_cursor(world, aperture);
    rebuild_overlay();
}

void ViewportWindow::set_ortho_mode(bool on) {
    if (ortho_mode_callback_) {
        ortho_mode_callback_(on);
    }
}

void ViewportWindow::set_snap_mode(bool on) {
    if (snap_mode_callback_) {
        snap_mode_callback_(on);
    }
}

void ViewportWindow::set_grid_mode(bool on) {
    if (grid_mode_callback_) {
        grid_mode_callback_(on);
    }
}

bool ViewportWindow::grid_mode() const { return grid_on_callback_ ? grid_on_callback_() : false; }

void ViewportWindow::set_grid_settings(const core::GridSettings& g) {
    {
        std::scoped_lock lock(grid_mutex_);
        grid_settings_ = g;
    }
    note_activity();
}

bool ViewportWindow::layer_dialog() {
    if (!layer_dialog_callback_) {
        return false;
    }
    layer_dialog_callback_();
    return true;
}

void ViewportWindow::set_polar_mode(bool on) {
    if (polar_mode_callback_) {
        polar_mode_callback_(on);
    }
}

void ViewportWindow::set_otrack_mode(bool on) {
    if (otrack_mode_callback_) {
        otrack_mode_callback_(on);
    }
}

void ViewportWindow::note_snap_for_tracking() {
    if (processor_ == nullptr) {
        return;
    }
    std::optional<core::Vec2> snap;
    if (snap_has_.load(std::memory_order_relaxed)) {
        snap = core::Vec2{snap_x_.load(std::memory_order_relaxed), snap_y_.load(std::memory_order_relaxed)};
    }
    std::string label;
    switch (static_cast<core::SnapType>(snap_type_.load(std::memory_order_relaxed))) {
    case core::SnapType::Endpoint:
        label = "Endpoint";
        break;
    case core::SnapType::Midpoint:
        label = "Midpoint";
        break;
    case core::SnapType::Center:
        label = "Center";
        break;
    case core::SnapType::Node:
        label = "Node";
        break;
    case core::SnapType::Quadrant:
        label = "Quadrant";
        break;
    case core::SnapType::Intersection:
        label = "Intersection";
        break;
    case core::SnapType::GeometricCenter:
        label = "Geometric Center";
        break;
    case core::SnapType::Insertion:
        label = "Insertion";
        break;
    default:
        snap.reset(); // a point on no object, or relative to the last one: not tracked from
        break;
    }
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const std::size_t before = processor_->acquired_points().size();
    processor_->note_snap(snap, label, now);
    if (processor_->acquired_points().size() != before) {
        rebuild_overlay();
    }
}

bool ViewportWindow::override_key(int key, Qt::KeyboardModifiers modifiers, bool pressed, bool repeat) {
    using Override = command::CommandProcessor::Override;
    if (processor_ == nullptr || repeat) {
        return false;
    }
    // At a point prompt only: Shift is also how objects leave a selection, a name or a
    // text being typed needs its capitals, and with no command running the keys are
    // ordinary typing.
    const bool asking = processor_->asking_for_point();
    if (key == Qt::Key_Shift) {
        if (pressed && asking) {
            processor_->set_override(Override::Ortho, true); // ORTHO the other way while held
        } else {
            processor_->clear_overrides(); // Shift up ends every override
        }
        rebuild_overlay();
        return false; // Shift itself is never swallowed
    }
    const bool shift_only = (modifiers & Qt::ShiftModifier) != 0 &&
                            (modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == 0;
    if (!shift_only || !asking) {
        return false;
    }
    Override which = Override::Count;
    switch (key) {
    case Qt::Key_A:
        which = Override::Osnap;
        break;
    case Qt::Key_X:
        which = Override::Polar;
        break;
    case Qt::Key_Q:
        which = Override::Otrack;
        break;
    case Qt::Key_D:
    case Qt::Key_L:
        which = Override::DisableAll;
        break;
    case Qt::Key_E:
    case Qt::Key_P:
        which = Override::Endpoint;
        break;
    case Qt::Key_V:
    case Qt::Key_M:
        which = Override::Midpoint;
        break;
    case Qt::Key_C:
        which = Override::Center;
        break;
    default:
        return false;
    }
    // Shift with a letter is that letter's override, not ORTHO's.
    processor_->set_override(Override::Ortho, false);
    processor_->set_override(which, pressed);
    rebuild_overlay();
    return true;
}

void ViewportWindow::append_tracking(render::RenderOverlay& ov, core::Vec2 cursor) {
    if (processor_ == nullptr) {
        return;
    }
    double px = 1.0;       // world units per device pixel
    double reach = 1000.0; // far enough to leave the window
    {
        std::scoped_lock lock(camera_mutex_);
        const double scale = std::max(camera_.scale(), 1e-12);
        px = devicePixelRatio() / scale;
        reach = (static_cast<double>(width()) + static_cast<double>(height())) * devicePixelRatio() / scale;
    }
    auto& seg = ov.preview_segments;
    const auto cross = [&](core::Vec2 at) {
        const double arm = 4.0 * px;
        seg.push_back({at.x - arm, at.y});
        seg.push_back({at.x + arm, at.y});
        seg.push_back({at.x, at.y - arm});
        seg.push_back({at.x, at.y + arm});
    };
    for (const core::Vec2& tp : processor_->track_points()) {
        cross(tp);
    }
    for (const command::TrackPoint& tp : processor_->acquired_points()) {
        cross(tp.at);
    }
    const command::TrackResult& tracked = processor_->tracked();
    for (const command::TrackHit& hit : tracked.hits) {
        // From the point the path runs from, through the cursor, off the window.
        const core::Vec2 u{std::cos(hit.angle), std::sin(hit.angle)};
        // Dashed only where the window can show it, however far off the path begins.
        const double at = core::distance(hit.from, tracked.point);
        const double len = at + reach;
        const double step = 10.0 * px;
        for (double t = std::floor(std::max(0.0, at - reach) / step) * step; t < len; t += step) {
            seg.push_back(hit.from + u * t);
            seg.push_back(hit.from + u * std::min(t + 5.0 * px, len));
        }
    }
    const std::string tip = processor_->tracking_tooltip();
    if (!tip.empty()) {
        render::DynLabel label;
        label.anchor = cursor;
        const double k = std::sqrt(0.5);
        label.out = {k, -k}; // below and to the right of the cursor
        label.text = tip;
        label.prose = true;
        prepare_dyn_label(label);
        ov.dyn_labels.push_back(std::move(label));
    }
}

void ViewportWindow::snap_override_changed() {
    if (last_cursor_aperture_ > 0.0) {
        submit_cursor(last_cursor_world_, last_cursor_aperture_);
    }
}

void ViewportWindow::show_osnap_menu(QPoint global) {
    if (processor_ == nullptr) {
        return;
    }
    const bool active = processor_->has_active_command();
    QMenu menu;
    menu.setObjectName(QStringLiteral("ObjectSnapMenu"));
    struct Item {
        const char* label; // nullptr = separator
        const char* keyword;
    };
    const Item items[] = {
        {"Temporary track point", "TT"}, {"From", "FROM"}, {"Mid Between 2 Points", "M2P"},
        {nullptr, nullptr},
        {"Endpoint", "END"}, {"Midpoint", "MID"}, {"Intersection", "INT"},
        {"Apparent Intersect", "APP"}, {"Extension", "EXT"},
        {nullptr, nullptr},
        {"Center", "CEN"}, {"Geometric Center", "GCEN"}, {"Quadrant", "QUA"}, {"Tangent", "TAN"},
        {nullptr, nullptr},
        {"Perpendicular", "PER"}, {"Parallel", "PAR"}, {"Node", "NOD"}, {"Insert", "INS"},
        {"Nearest", "NEA"}, {"None", "NON"},
    };
    std::vector<std::pair<QAction*, std::string>> actions;
    for (const Item& it : items) {
        if (it.label == nullptr) {
            menu.addSeparator();
            continue;
        }
        QAction* a = menu.addAction(shown(it.label));
        a->setEnabled(active); // a snap is for a pick a command is asking for
        actions.emplace_back(a, it.keyword);
    }
    menu.addSeparator();
    QAction* settings = menu.addAction(Text::tr("Osnap Settings\u2026"));
    const QAction* chosen = menu.exec(global);
    if (chosen == nullptr) {
        return;
    }
    if (chosen == settings) {
        osnap_settings_dialog();
        return;
    }
    for (const auto& [action, keyword] : actions) {
        if (action == chosen) {
            processor_->submit_line(keyword);
            rebuild_overlay();
            return;
        }
    }
}

bool ViewportWindow::open_help() {
    return QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/MusaCAD/MusaCAD/blob/main/docs/COMMANDS.md")));
}

void ViewportWindow::osnap_settings_dialog() {
    if (osnap_settings_callback_) {
        osnap_settings_callback_(); // MainWindow owns the dialog (GUI thread)
    }
}

void ViewportWindow::edit_attributes_at(core::Vec2 pick, double pick_radius, bool double_click) {
    // The reference whose extent (plus the aperture) contains the point; nearest centre
    // wins when references overlap.
    bool found = false;
    AttribEditRequest req;
    {
        std::scoped_lock lock(grips_mutex_);
        double best = 0.0;
        for (const core::AttribEditTarget& t : attrib_targets_) {
            if (pick.x < t.min.x - pick_radius || pick.x > t.max.x + pick_radius ||
                pick.y < t.min.y - pick_radius || pick.y > t.max.y + pick_radius) {
                continue;
            }
            const core::Vec2 c{(t.min.x + t.max.x) * 0.5, (t.min.y + t.max.y) * 0.5};
            const double d2 = core::length_squared(pick - c);
            if (!found || d2 < best) {
                found = true;
                best = d2;
                req = AttribEditRequest{t.handle, t.block, t.values, double_click ? std::optional(pick) : std::nullopt};
            }
        }
    }
    if (!found) {
        if (processor_ != nullptr) {
            processor_->echo("No block reference with attributes there.");
        }
        return;
    }
    if (attribute_edit_callback_) {
        attribute_edit_callback_(req); // MainWindow owns the dialog (GUI thread)
    }
}

void ViewportWindow::block_attribute_manager() {
    if (battman_callback_) {
        battman_callback_();
    }
}

// ---------------------------------------------------------------------------
// VPORTS: tiled model-space viewports
// ---------------------------------------------------------------------------
void ViewportWindow::active_tile_rect(int w, int h, double& x, double& top, double& tw,
                                      double& th) const {
    // Caller holds camera_mutex_. Tiles apply in model space only (tiles_split_).
    if (tiles_.size() < 2 || active_tile_ >= tiles_.size() ||
        !tiles_split_.load(std::memory_order_relaxed)) {
        x = 0.0;
        top = 0.0;
        tw = static_cast<double>(w);
        th = static_cast<double>(h);
        return;
    }
    const Tile& t = tiles_[active_tile_];
    x = std::floor(t.x0 * w);
    top = std::floor((1.0 - t.y1) * h);
    tw = std::max(1.0, std::floor(t.x1 * w) - x);
    th = std::max(1.0, std::floor((1.0 - t.y0) * h) - top);
}

QPoint ViewportWindow::world_to_global(core::Vec2 world) const {
    std::scoped_lock lock(camera_mutex_);
    double x = 0, y = 0, w = 0, h = 0;
    active_tile_rect(fb_width_.load(), fb_height_.load(), x, y, w, h);
    const core::Vec2 px = camera_.world_to_screen(world);
    const double dpr = devicePixelRatio();
    return mapToGlobal(QPoint(qRound((px.x + x) / dpr), qRound((px.y + y) / dpr)));
}

core::Vec2 ViewportWindow::local_px(QPointF pos, double dpr) const {
    core::Vec2 p{pos.x() * dpr, pos.y() * dpr};
    if (!tiles_split_.load(std::memory_order_relaxed)) {
        return p;
    }
    std::scoped_lock lock(camera_mutex_);
    double x = 0.0;
    double top = 0.0;
    double tw = 0.0;
    double th = 0.0;
    active_tile_rect(fb_width_.load(std::memory_order_relaxed), fb_height_.load(std::memory_order_relaxed), x,
                     top, tw, th);
    return {p.x - x, p.y - top};
}

std::size_t ViewportWindow::tile_at(QPointF pos, double dpr) const {
    if (!tiles_split_.load(std::memory_order_relaxed)) {
        return 0;
    }
    std::scoped_lock lock(camera_mutex_);
    const double fx = pos.x() * dpr / std::max(1, fb_width_.load(std::memory_order_relaxed));
    const double fy = 1.0 - pos.y() * dpr / std::max(1, fb_height_.load(std::memory_order_relaxed));
    for (std::size_t i = 0; i < tiles_.size(); ++i) {
        const Tile& t = tiles_[i];
        if (fx >= t.x0 && fx <= t.x1 && fy >= t.y0 && fy <= t.y1) {
            return i;
        }
    }
    return active_tile_;
}

void ViewportWindow::activate_tile(std::size_t index) {
    std::scoped_lock lock(camera_mutex_);
    if (tiles_.size() < 2 || index >= tiles_.size() || index == active_tile_) {
        return;
    }
    tiles_[active_tile_].camera = camera_; // park the outgoing tile's view
    active_tile_ = index;
    camera_ = tiles_[index].camera;
    double x = 0.0;
    double top = 0.0;
    double tw = 0.0;
    double th = 0.0;
    active_tile_rect(fb_width_.load(std::memory_order_relaxed), fb_height_.load(std::memory_order_relaxed), x,
                     top, tw, th);
    camera_.set_viewport(static_cast<int>(tw), static_cast<int>(th));
}

std::vector<core::TiledViewport> ViewportWindow::tiled_viewports() const {
    std::scoped_lock lock(camera_mutex_);
    const auto view_of = [](const render::Camera2D& c) {
        core::TiledViewport t;
        t.center = c.center();
        t.height = c.scale() > 0.0 ? static_cast<double>(c.viewport_height()) / c.scale() : 0.0;
        return t;
    };
    std::vector<core::TiledViewport> out;
    if (tiles_.size() < 2) {
        out.push_back(view_of(camera_)); // the whole window
        return out;
    }
    for (std::size_t i = 0; i < tiles_.size(); ++i) {
        core::TiledViewport t = view_of(i == active_tile_ ? camera_ : tiles_[i].camera);
        t.x0 = tiles_[i].x0;
        t.y0 = tiles_[i].y0;
        t.x1 = tiles_[i].x1;
        t.y1 = tiles_[i].y1;
        out.push_back(t);
    }
    return out;
}

int ViewportWindow::active_tile() const {
    std::scoped_lock lock(camera_mutex_);
    return tiles_.size() < 2 ? 0 : static_cast<int>(active_tile_);
}

void ViewportWindow::apply_tiles_from_snapshot(const core::RenderSnapshot& snap, int w, int h) {
    // Render thread. A tab switch first: park this document's tiles and take the new
    // document's (or rebuild them from its store below).
    if (snap.active_document_id != 0 && snap.active_document_id != tiles_doc_id_) {
        std::scoped_lock lock(camera_mutex_);
        if (tiles_doc_id_ != 0) {
            doc_tiles_[tiles_doc_id_] = TileState{tiles_, active_tile_, tiles_version_seen_};
        }
        tiles_doc_id_ = snap.active_document_id;
        const auto it = doc_tiles_.find(tiles_doc_id_);
        if (it != doc_tiles_.end() && it->second.version == snap.vports_version) {
            tiles_ = it->second.tiles;
            active_tile_ = it->second.active;
            tiles_version_seen_ = it->second.version;
            tiles_split_.store(tiles_.size() > 1 && snap.active_space == 0, std::memory_order_relaxed);
            return; // camera_ is the tab's active-tile view, restored by the per-document camera
        }
        tiles_version_seen_ = snap.vports_version + 1; // force the rebuild below
    }
    if (snap.vports_version == tiles_version_seen_) {
        tiles_split_.store(tiles_.size() > 1 && snap.active_space == 0, std::memory_order_relaxed);
        return;
    }
    std::scoped_lock lock(camera_mutex_);
    tiles_version_seen_ = snap.vports_version;
    tiles_.clear();
    active_tile_ = 0;
    if (snap.vports.size() < 2) {
        // Single: keep the view (a SIngle from the command carries the current one).
        camera_.set_viewport(w, h);
        if (!snap.vports.empty() && snap.vports[0].height > 0.0) {
            camera_.set_center(snap.vports[0].center);
            camera_.set_scale(static_cast<double>(h) / snap.vports[0].height);
        }
        tiles_split_.store(false, std::memory_order_relaxed);
        return;
    }
    for (const core::TiledViewport& v : snap.vports) {
        Tile t;
        t.x0 = std::clamp(v.x0, 0.0, 1.0);
        t.y0 = std::clamp(v.y0, 0.0, 1.0);
        t.x1 = std::clamp(v.x1, t.x0, 1.0);
        t.y1 = std::clamp(v.y1, t.y0, 1.0);
        const int tw = std::max(1, static_cast<int>((t.x1 - t.x0) * w));
        const int th = std::max(1, static_cast<int>((t.y1 - t.y0) * h));
        t.camera = camera_;
        t.camera.set_viewport(tw, th);
        if (v.height > 0.0) {
            t.camera.set_center(v.center);
            t.camera.set_scale(static_cast<double>(th) / v.height);
            t.framed = true;
        }
        tiles_.push_back(t);
    }
    active_tile_ = std::min(static_cast<std::size_t>(std::max(0, snap.vports_active)), tiles_.size() - 1);
    camera_ = tiles_[active_tile_].camera;
    tiles_split_.store(snap.active_space == 0, std::memory_order_relaxed);
}

void ViewportWindow::set_dialog_ghost(int mode, core::Vec2 a, double param) {
    dialog_ghost_mode_ = mode;
    dialog_ghost_a_ = a;
    dialog_ghost_param_ = param;
    rebuild_overlay();
}

bool ViewportWindow::selection_bounds(core::Vec2& mn, core::Vec2& mx) {
    std::scoped_lock lock(grips_mutex_);
    mn = sel_bounds_min_;
    mx = sel_bounds_max_;
    return has_sel_bounds_;
}

void ViewportWindow::set_pan_mode(bool on) {
    pan_mode_ = on;
    panning_ = false;
    pan_button_ = Qt::NoButton;
    if (on) setCursor(Qt::OpenHandCursor);
    else unsetCursor();
    rebuild_overlay();
}

void ViewportWindow::set_match_cursor(bool on) {
    if (on) {
        // A simple drawn paintbrush (Qt has no built-in one): a wooden handle, a metal
        // ferrule, and a blue paint tip; hotspot at the tip so it marks the pick point.
        // The AutoCAD "match mode" signal. Built once.
        static const QCursor brush = [] {
            QPixmap pm(32, 32);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(QColor(170, 120, 60), 3)); // handle
            p.drawLine(29, 29, 12, 12);
            p.setPen(QPen(QColor(185, 185, 195), 4)); // ferrule
            p.drawLine(12, 12, 8, 8);
            p.setPen(Qt::NoPen); // paint tip
            p.setBrush(QColor(60, 140, 230));
            QPolygon tip;
            tip << QPoint(9, 9) << QPoint(1, 7) << QPoint(7, 1);
            p.drawPolygon(tip);
            p.end();
            return QCursor(pm, 3, 3);
        }();
        setCursor(brush);
    } else {
        unsetCursor();
    }
}

void ViewportWindow::update_viewport_size() noexcept {
    const double dpr = devicePixelRatio();
    fb_width_.store(std::max(1, static_cast<int>(static_cast<double>(width()) * dpr)),
                    std::memory_order_relaxed);
    fb_height_.store(std::max(1, static_cast<int>(static_cast<double>(height()) * dpr)),
                     std::memory_order_relaxed);
}

void ViewportWindow::exposeEvent(QExposeEvent*) {
    if (isExposed()) {
        update_viewport_size();
        unpark_render_thread();
        start_render_thread();
    } else {
        // Hidden -- the window closing, minimized: the platform may take the surface away as
        // soon as this returns (Wayland destroys it on hide), and a frame swapped into it then
        // crashed in the driver (#97). The render thread finishes its frame and waits.
        park_render_thread();
    }
}

bool ViewportWindow::event(QEvent* e) {
    note_activity(); // input, resize, expose ...: something may need drawing (#110)
    if (e->type() == QEvent::PlatformSurface &&
        static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType() ==
            QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
        if (render_on_gui_) {
            stop_render_thread();
        } else {
            park_render_thread(); // never render into a surface that is going away (#97)
        }
    }
    return QWindow::event(e);
}

void ViewportWindow::park_render_thread() noexcept {
    if (render_on_gui_) {
        if (gui_render_timer_ != nullptr) gui_render_timer_->stop();
        if (gui_render_ != nullptr) gui_render_->context.doneCurrent();
        return;
    }
    std::unique_lock lock(park_mutex_);
    park_requested_ = true;
    park_cv_.notify_all();
    // The frame in hand is finished first. A driver that blocks a swap while the window is
    // hidden must not hang the interface: after a second it goes on without the thread.
    park_cv_.wait_for(lock, std::chrono::seconds(1), [this] { return parked_ || !render_running_; });
}

void ViewportWindow::unpark_render_thread() noexcept {
    if (render_on_gui_) {
        if (gui_render_ != nullptr && gui_render_timer_ != nullptr) gui_render_timer_->start();
        return;
    }
    {
        std::scoped_lock lock(park_mutex_);
        park_requested_ = false;
    }
    park_cv_.notify_all();
}

void ViewportWindow::resizeEvent(QResizeEvent*) { update_viewport_size(); }

void ViewportWindow::start_render_thread() {
    if (!cleanup_surface_) {
        cleanup_surface_ = std::make_unique<QOffscreenSurface>();
        cleanup_surface_->setFormat(format());
        cleanup_surface_->create();
    }
    if (render_on_gui_) {
        if (gui_render_) return;
        gui_render_ = create_render_session();
        if (!gui_render_) return;
        if (gui_render_timer_ == nullptr) {
            gui_render_timer_ = new QTimer(this);
            gui_render_timer_->setTimerType(Qt::PreciseTimer);
            connect(gui_render_timer_, &QTimer::timeout, this, [this] {
                if (!isExposed() || !gui_render_ || !render_frame(*gui_render_)) {
                    gui_render_timer_->stop();
                }
            });
        }
        const double hz = screen() != nullptr ? screen()->refreshRate() : 60.0;
        gui_render_timer_->start(std::max(1, static_cast<int>(std::lround(1000.0 / std::max(1.0, hz)))));
        return;
    }
    if (render_thread_.joinable()) {
        return;
    }
    render_thread_ =
        core::threading::jthread([this](core::threading::stop_token token) { render_loop(std::move(token)); });
}

void ViewportWindow::stop_render_thread() noexcept {
    if (render_on_gui_) {
        if (gui_render_timer_ != nullptr) gui_render_timer_->stop();
        gui_render_.reset();
        return;
    }
    if (render_thread_.joinable()) {
        render_thread_.request_stop();
        {
            std::scoped_lock lock(park_mutex_); // a parked thread sees the stop as it wakes
        }
        park_cv_.notify_all();
        render_thread_.join();
    }
}

QString ViewportWindow::gl_requirement_message(int major, int minor, const QString& renderer,
                                               bool on_macos) {
    QString m = Text::tr(
        "Musa CAD's viewport needs OpenGL 4.1 Core, and this system provides OpenGL %1.%2");
    m = m.arg(major).arg(minor);
    if (!renderer.isEmpty()) {
        m += QStringLiteral(" (%1)").arg(renderer);
    }
    m += QStringLiteral(".\n\n");
    if (on_macos) {
        m += Text::tr(
            "Musa CAD supports the OpenGL 4.1 Core profile provided by macOS. "
            "This session could not provide a compatible context; try a local desktop session "
            "and check for macOS updates.\n\n");
    } else {
        m += Text::tr(
            "A current graphics driver, or a GPU that supports OpenGL 4.1, is what it takes; "
            "on a virtual machine, enable 3D acceleration.\n\n");
    }
    m += Text::tr(
        "The command line works without the viewport: `musacad --check <drawing>` and "
        "`musacad --plot <drawing> <out.pdf>`.\n\nMusa CAD will close now.");
    return m;
}

std::unique_ptr<ViewportWindow::RenderSession> ViewportWindow::create_render_session() {
    auto state = std::make_unique<RenderSession>();
    state->cleanup_surface = cleanup_surface_.get();
    auto& context = state->context;
    context.setFormat(format());
    if (!context.create() || !context.makeCurrent(this)) {
        std::fprintf(stderr, "[musacad_ui] could not create/make-current GL context for viewport; viewport disabled\n");
        Q_EMIT viewportUnavailable(gl_requirement_message(0, 0, Text::tr("no OpenGL context")));
        return nullptr;
    }
    // Reject contexts below the shared 4.1 Core baseline before loading GL functions.
    // MUSACAD_FORCE_GL_PROMPT=1 walks this path on a capable system (the self-test).
    {
        const QSurfaceFormat got = context.format();
        const bool forced = std::getenv("MUSACAD_FORCE_GL_PROMPT") != nullptr;
        const int major = forced ? 3 : got.majorVersion();
        const int minor = forced ? 3 : got.minorVersion();
        if (major < 4 || (major == 4 && minor < 1) || context.isOpenGLES() ||
            got.profile() != QSurfaceFormat::CoreProfile) {
            QString renderer;
            if (QOpenGLFunctions* f0 = context.functions(); f0 != nullptr) {
                const GLubyte* r = f0->glGetString(GL_RENDERER);
                renderer = r != nullptr ? QString::fromUtf8(reinterpret_cast<const char*>(r)) : QString();
            }
            std::fprintf(stderr, "[musacad_ui] OpenGL %d.%d found, 4.1 Core required; viewport disabled\n",
                         major, minor);
            context.doneCurrent();
            Q_EMIT viewportUnavailable(gl_requirement_message(major, minor, renderer));
            return nullptr;
        }
    }

    auto& device = state->device;
    device = render::create_gl_device();
    auto& target = state->target;
    target = render::create_gl_default_target(fb_width_.load(), fb_height_.load());
    if (!device || !target) {
        std::fprintf(stderr, "[musacad_ui] GL device creation failed; viewport disabled\n");
        context.doneCurrent();
        Q_EMIT viewportUnavailable(gl_requirement_message(context.format().majorVersion(),
            context.format().minorVersion(), Text::tr("OpenGL functions unavailable")));
        return nullptr;
    }
    state->renderer = std::make_unique<render::ViewportRenderer>(*device);
    auto& renderer = *state->renderer;
    renderer.set_image_decoder(&image_decoder_); // textures decode on this thread, on a miss

    // Say once what is actually drawing: the answer to "is the GPU being used?".
    if (QOpenGLFunctions* f = context.functions(); f != nullptr) {
        const GLubyte* r = f->glGetString(GL_RENDERER);
        const GLubyte* v = f->glGetString(GL_VERSION);
        std::fprintf(stderr, "[musacad_ui] GL renderer: %s | %s\n",
                     r != nullptr ? reinterpret_cast<const char*>(r) : "?",
                     v != nullptr ? reinterpret_cast<const char*>(v) : "?");
        core::crash::set_graphics(std::string(r != nullptr ? reinterpret_cast<const char*>(r) : "?") + " | " +
                                  (v != nullptr ? reinterpret_cast<const char*>(v) : "?"));
    }

    state->pacing_enabled = !render_on_gui_ && std::getenv("MUSACAD_NO_PACING") == nullptr;
    return state;
}

void ViewportWindow::take_snapshot_without_rendering() {
    if (engine_.consume_snapshot()) {
        publish_state(engine_.snapshot());
    }
}

void ViewportWindow::publish_state(const core::RenderSnapshot& snap) {
    // Share the latest snap point back to the GUI thread for click-time picks.
    snap_has_.store(snap.has_snap, std::memory_order_relaxed);
    snap_type_.store(static_cast<int>(snap.snap_type), std::memory_order_relaxed);
    if (snap.has_snap) {
        snap_x_.store(snap.snap_point.x, std::memory_order_relaxed);
        snap_y_.store(snap.snap_point.y, std::memory_order_relaxed);
    }
    selection_count_.store(static_cast<int>(snap.selection.size()), std::memory_order_relaxed);
    {
        std::uint32_t kinds = 0;
        for (const core::EntityHandle h : snap.selection) {
            kinds |= 1u << (static_cast<unsigned>(h.kind) & 31u);
        }
        selection_kinds_.store(kinds, std::memory_order_relaxed);
        if ((kinds & (1u << static_cast<unsigned>(core::EntityKind::Dimension))) != 0 || !selected_dims_.empty()) {
            std::scoped_lock dims_lock(layers_mutex_);
            selected_dims_ = snap.selected_dims;
        }
        if (selected_array_.kind != core::BlockArray::Kind::None ||
            snap.selected_array.kind != core::BlockArray::Kind::None) {
            std::scoped_lock array_lock(layers_mutex_);
            selected_array_ = snap.selected_array;
        }
        selection_w_.store(snap.selection_size.x, std::memory_order_relaxed);
        block_editor_.store(snap.block_editor, std::memory_order_relaxed);
        block_test_.store(snap.block_test, std::memory_order_relaxed);
        selection_h_.store(snap.selection_size.y, std::memory_order_relaxed);
    }
    grip_preview_count_.store(static_cast<int>(snap.grip_preview_segments.size()),
                              std::memory_order_relaxed);
    double band_max_x = -std::numeric_limits<double>::infinity();
    for (const core::Vec2& v : snap.grip_preview_segments) {
        band_max_x = std::max(band_max_x, v.x);
    }
    grip_preview_max_x_.store(band_max_x, std::memory_order_relaxed);
    line_vertex_count_.store(static_cast<int>(snap.line_vertices.size()),
                             std::memory_order_relaxed);
    hovered_kind_.store(snap.has_hover ? static_cast<int>(snap.hover.kind) + 1 : 0,
                        std::memory_order_relaxed);
    hovered_closed_.store(snap.has_hover && snap.hover_closed, std::memory_order_relaxed);
    hovered_block_.store(snap.has_hover ? snap.hover_block : -1, std::memory_order_relaxed);
    dirty_.store(snap.dirty, std::memory_order_relaxed);
    document_version_.store(snap.document_version, std::memory_order_relaxed);
    current_layer_.store(snap.current_layer, std::memory_order_relaxed);
    {
        // Multi-document tab list, for the GUI thread to render the tab strip + title.
        std::scoped_lock lock(docs_mutex_);
        docs_cache_ = snap.documents;
        saves_handled_cache_ = snap.saves_handled;
        active_doc_id_cache_ = snap.active_document_id;
    }
    {
        // Cache resolved object-dimension def points + Standard style for the
        // GUI-thread placement preview (read in rebuild_overlay).
        std::scoped_lock lock(pending_dim_mutex_);
        pending_dim_valid_ = snap.has_pending_dim;
        pdim_a_ = snap.pending_dim_a;
        pdim_b_ = snap.pending_dim_b;
        pdim_line_pt_ = snap.pending_dim_line_pt;
        pdim_type_ = snap.pending_dim_type;
        pdim_aux_ = snap.pending_dim_aux;
        // The placement preview draws in the style the dimension will have: the current one.
        pdim_style_ = snap.current_dimstyle < snap.dimstyles.size() ? snap.dimstyles[snap.current_dimstyle]
                      : snap.dimstyles.empty()                       ? core::DimStyle{}
                                                                     : snap.dimstyles[0];
    }
    {
        // Cache grips for GUI-thread hit-testing (grab on press) -- none over GRIPOBJLIMIT.
        std::scoped_lock lock(grips_mutex_);
        const int limit = gripobjlimit_.load();
        if (limit > 0 && snap.selection.size() > static_cast<std::size_t>(limit)) {
            grips_cache_.clear();
        } else {
            grips_cache_ = snap.grips;
        }
        visibility_menus_ = snap.visibility_menus;
        text_targets_ = snap.text_edit_targets; // double-click-to-edit hit-test
        attrib_targets_ = snap.attrib_edit_targets; // EATTEDIT / double-click
        selection_summary_ = snap.selection_summary; // PR palette
        has_sel_bounds_ = snap.has_selection_bounds;
        sel_bounds_min_ = snap.selection_min;
        sel_bounds_max_ = snap.selection_max;
        bounds_min_ = snap.bounds_min;
        bounds_max_ = snap.bounds_max;
        has_bounds_ = snap.has_bounds;
    }
    {
        std::scoped_lock lock(layers_mutex_);
        layers_ = snap.layers;
        current_props_ = snap.current_props;
        named_views_ = snap.named_views;
        custom_patterns_ = snap.custom_patterns;
        layer_filters_ = snap.layer_filters;
        layer_state_names_ = snap.layer_state_names;
        units_ = snap.units;
        pdmode_ = snap.pdmode;
        pdsize_ = snap.pdsize;
        limits_min_ = snap.limits_min;
        limits_max_ = snap.limits_max;
        limits_on_ = snap.limits_on;
        insbase_ = snap.insbase;
        ucs_ = snap.ucs;
        named_ucs_ = snap.named_ucs;
        parameters_ = snap.parameters;
        constraint_bars_ = snap.constraint_bars;
        data_links_ = snap.data_links;
        layer_used_ = snap.layer_used;
        text_styles_ = snap.text_styles;
        current_text_style_ = snap.current_text_style;
        lwdisplay_ = snap.lineweight_display ? 1 : 0;
        dim_styles_ = snap.dimstyles;
        current_dim_style_ = snap.current_dimstyle;
        table_styles_ = snap.table_styles;
        current_table_style_ = snap.current_table_style;
        mleader_styles_ = snap.mleader_styles;
        mline_settings_ = snap.mline;
        current_mleader_style_ = snap.current_mleader_style;
        block_names_ = snap.block_names;
        edited_block_ = snap.edited_block;
        block_attdefs_ = snap.block_attdefs;
        block_previews_ = snap.block_previews;
        style_previews_ = StylePreviews{snap.dimstyle_previews, snap.mleaderstyle_previews, snap.tablestyle_previews};
        linetypes_ = snap.linetypes;
        layouts_ = snap.layouts;
        purge_ = snap.purge;
        groups_.clear();
        for (std::size_t i = 0; i < snap.group_names.size() && i < snap.group_selectable.size(); ++i) {
            groups_.emplace_back(snap.group_names[i], snap.group_selectable[i] != 0);
        }
        ltscale_ = snap.ltscale;
        celtscale_ = snap.current_celtscale;
        annotation_scale_ = snap.annotation_scale;
        annotation_factor_ = snap.annotation_factor;
        psltscale_ = snap.psltscale;
        msltscale_ = snap.msltscale;
        fillmode_ = snap.fillmode;
        image_frame_ = snap.image_frame;
        pickstyle_ = snap.pickstyle;
        object_isolation_ = snap.object_isolation;
        drawing_props_ = snap.drawing_props;
        field_object_ = snap.field_object;
        times_ = snap.times;
        if (snap.pick_candidates_version != pick_candidates_seen_) {
            pick_candidates_seen_ = snap.pick_candidates_version;
            pick_candidates_ = snap.pick_candidates;
            if (pick_candidates_.size() >= 2) {
                // The list is a GUI-thread affair; this is the render thread.
                QMetaObject::invokeMethod(this, [this] { show_cycle_menu(); }, Qt::QueuedConnection);
            }
        }
        active_space_ = snap.active_space;
        embedded_images_ = static_cast<std::size_t>(
            std::count_if(snap.image_defs.begin(), snap.image_defs.end(),
                          [](const core::ImageDefView& d) { return d.bytes && !d.bytes->empty(); }));
        mspace_ = snap.mspace;
        viewport_rects_ = snap.viewport_rects;
    }
    // MSPACE hand-off: entering shows the viewport's model view at the same on-screen
    // size (the sheet camera is kept); leaving restores the sheet camera.
    if (snap.mspace.active && !mspace_seen_) {
        std::scoped_lock cl(camera_mutex_);
        paper_cam_center_ = camera_.center();
        paper_cam_scale_ = camera_.scale();
        camera_.set_center(snap.mspace.view_center);
        camera_.set_scale(snap.mspace.paper_px_per_mm * snap.mspace.scale);
    } else if (!snap.mspace.active && mspace_seen_ && paper_cam_scale_ > 0.0) {
        std::scoped_lock cl(camera_mutex_);
        camera_.set_center(paper_cam_center_);
        camera_.set_scale(paper_cam_scale_);
    }
    mspace_seen_ = snap.mspace.active;

    // Surface the engine's command-result message (honest feedback) once.
    if (snap.status_version != status_version_.load(std::memory_order_relaxed)) {
        {
            std::scoped_lock lock(status_mutex_);
            status_ = snap.status;
        }
        status_version_.store(snap.status_version, std::memory_order_relaxed);
    }
    file_errors_.store(snap.file_errors, std::memory_order_release);
    sync_id_.store(snap.sync_id, std::memory_order_release); // last: everything above is in place
}

bool ViewportWindow::render_frame(RenderSession& state) {
    auto& context = state.context;
    auto& target = state.target;
    auto& stats = state.stats;
    auto& smoke = state.smoke;
    auto& smoke_frames = state.smoke_frames;
    auto& last = state.last;
    auto& last_world_per_px = state.last_world_per_px;
    auto& pacing_enabled = state.pacing_enabled;
    auto& timing = state.timing;
    auto& period_ms = state.period_ms;
    auto& render_max_ms = state.render_max_ms;
    auto& slept_ms = state.slept_ms;
    auto& touch_ms = state.touch_ms;
    auto& paced = state.paced;
    auto& refresh_anchor = state.refresh_anchor;
    auto& last_stamp = state.last_stamp;
    auto& lat_sum = state.lat_sum;
    auto& lat_max = state.lat_max;
    auto& lat_n = state.lat_n;
    auto& renderer = *state.renderer;
    using clock = std::chrono::steady_clock;
    const auto to_ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
    // Other UI windows may have made a different context current between timer ticks.
    // Cocoa's view association and drawable updates must happen on this thread.
    if (render_on_gui_ && !context.makeCurrent(this)) {
        return true; // a recreated native surface may not be ready until the next tick
    }
    QOpenGLFunctions* const gf = context.functions();
    if (pacing_enabled && paced) {
        // Safety margin before the refresh: the recent worst render time with
        // headroom, never under 2 ms (sleep_until jitter) nor over half a period. A
        // missed refresh costs a whole period of latency, so the margin errs wide.
        const double budget = std::clamp(render_max_ms * 1.5 + 1.0, 2.0, period_ms * 0.5);
        const auto wake = refresh_anchor +
                          std::chrono::duration_cast<clock::duration>(
                              std::chrono::duration<double, std::milli>(period_ms - budget));
        const auto t0 = clock::now();
        if (wake > t0) {
            std::this_thread::sleep_until(wake);
        }
        slept_ms = to_ms(clock::now() - t0);
    } else {
        slept_ms = 0.0;
    }
    const auto t_sample = clock::now();
    // A frame capture records the frame rendered AFTER the request (a long iteration
    // under software GL can otherwise hand back a frame built before it).
    const bool capturing = capture_requested_.exchange(false, std::memory_order_acq_rel);
    const std::int64_t stamp = cursor_stamp_ns_.load(std::memory_order_relaxed);
    const int w = fb_width_.load(std::memory_order_relaxed);
    const int h = fb_height_.load(std::memory_order_relaxed);
    target->resize(w, h);

    render::Camera2D cam;
    {
        std::scoped_lock lock(camera_mutex_);
        double ax = 0.0;
        double atop = 0.0;
        double aw = w;
        double ah = h;
        active_tile_rect(w, h, ax, atop, aw, ah);
        camera_.set_viewport(static_cast<int>(aw), static_cast<int>(ah));
        if (!camera_initialized_ && has_initial_view_) {
            camera_.frame_bounds(init_min_, init_max_, 0.1);
            camera_initialized_ = true;
        }
        cam = camera_;
    }

    engine_.consume_snapshot();
    const core::RenderSnapshot& snap = engine_.snapshot();
    // Per-document camera: each tab remembers its own zoom/pan. When the active
    // document changes (the snapshot now reports a new id), save the outgoing tab's
    // view and restore the incoming tab's -- or frame a never-seen document's extents.
    if (snap.active_document_id != 0 && snap.active_document_id != cam_doc_id_) {
        std::scoped_lock lock(camera_mutex_);
        if (cam_doc_id_ != 0) {
            doc_cameras_[cam_doc_id_] = camera_; // remember the outgoing tab's view
        }
        const auto it = doc_cameras_.find(snap.active_document_id);
        if (it != doc_cameras_.end()) {
            camera_ = it->second; // restore the tab's exact view
            camera_.set_viewport(w, h);
        } else {
            camera_ = render::Camera2D{}; // first time: default, then frame content below
            camera_.set_viewport(w, h);
            camera_.frame_bounds(init_min_, init_max_, 0.1);
            zoom_extents_requested_.store(true, std::memory_order_relaxed);
        }
        cam = camera_;
        cam_doc_id_ = snap.active_document_id;
    }
    apply_tiles_from_snapshot(snap, w, h); // VPORTS: follow the store's configuration
    if (zoom_extents_requested_.exchange(false, std::memory_order_relaxed) && snap.has_bounds) {
        std::scoped_lock lock(camera_mutex_);
        camera_.frame_bounds(snap.bounds_min, snap.bounds_max, 0.1);
        cam = camera_;
    }
    if (view_requested_.exchange(false, std::memory_order_relaxed)) {
        std::scoped_lock lock(camera_mutex_);
        camera_.set_center(pending_view_center_);
        if (pending_view_scale_ > 0.0) {
            camera_.set_scale(pending_view_scale_);
        }
        cam = camera_;
    }
    // Zoom-adaptive tessellation (Part A): tell the geometry thread the view
    // scale ONLY when it actually changes (zoom/resize, never pan), so curves
    // re-tessellate to the current zoom. The engine buckets it, so tiny changes
    // are no-ops there too.
    const double wpp = cam.scale() > 0.0 ? 1.0 / cam.scale() : 1.0;
    if (std::abs(wpp - last_world_per_px) > last_world_per_px * 1e-3) {
        last_world_per_px = wpp;
        engine_.submit(core::SetViewScaleCommand{wpp});
    }
    publish_state(snap);

    {
        std::shared_ptr<const render::RenderOverlay> ov;
        {
            std::scoped_lock lock(overlay_mutex_);
            ov = overlay_; // a reference, not a copy of the overlay's vertices
        }
        renderer.set_overlay(std::move(ov));
    }

    renderer.set_grid_visible(modes_ == nullptr || modes_->grid.load(std::memory_order_relaxed));
    {
        std::scoped_lock lock(grid_mutex_);
        renderer.set_grid_settings(grid_settings_);
    }
    const bool presenting = presentation_.load(std::memory_order_relaxed);
    renderer.set_cursor(!pan_mode_.load(std::memory_order_relaxed) &&
                        cursor_inside_.load(std::memory_order_relaxed) &&
                            (!presenting || presentation_cursor_.load(std::memory_order_relaxed)),
                        static_cast<float>(cursor_px_x_.load(std::memory_order_relaxed)),
                        static_cast<float>(cursor_px_y_.load(std::memory_order_relaxed)));
    renderer.set_overlay_text(presenting || !perf_overlay_.load(std::memory_order_relaxed)
                                  ? std::string{}
                                  : overlay_text(stats.fps(), stats.average_frame_ms()));
    // AutoCAD-accurate, HiDPI-correct lineweight. physicalDotsPerInch is a
    // *logical* pixel density (Qt derives it from device-independent geometry);
    // the framebuffer is in PHYSICAL pixels, so the renderer multiplies this by
    // the device-pixel-ratio. Both are pushed every frame, so dragging the
    // window between a normal monitor and a HiDPI laptop self-corrects.
    if (const QScreen* scr = screen(); scr != nullptr) {
        renderer.set_device_pixels_per_mm(
            static_cast<float>(scr->physicalDotsPerInch() / 25.4));
    }
    renderer.set_device_pixel_ratio(static_cast<float>(devicePixelRatio()));
    {
        const auto rgb_of = [](int aci) -> std::uint32_t {
            if (aci <= 0) {
                return 0; // the theme's colour
            }
            const core::Rgb c = core::io::dxf_aci_to_rgb(aci);
            const std::uint32_t v = (std::uint32_t{c.r} << 16) | (std::uint32_t{c.g} << 8) | c.b;
            return v == 0 ? 1 : v; // black stays black, not "the theme's"
        };
        // GRIPOBJLIMIT: more objects selected than that, no grips (0: no limit).
        const int limit = gripobjlimit_.load();
        const bool over = limit > 0 && snap.selection.size() > static_cast<std::size_t>(limit);
        renderer.set_grip_style(grips_on_.load() == 0 || over ? 0.0 : static_cast<double>(gripsize_.load()),
                                rgb_of(gripcolor_.load()), rgb_of(griphot_.load()), rgb_of(griphover_.load()));
        renderer.set_transparency_display(transparencydisplay_.load() != 0);
        renderer.set_ucs_icon(ucsicon_.load(), snap.active_space != 0);
        renderer.set_ucs(snap.active_space == 0 ? snap.ucs : core::Ucs{});
    }
    // VPORTS: in model space with more than one tile, every tile draws through its own
    // camera (a tile never framed yet is fitted to the drawing first).
    std::vector<render::ViewportRenderer::TileView> tile_views;
    if (snap.active_space == 0) {
        std::scoped_lock lock(camera_mutex_);
        if (tiles_.size() > 1) {
            for (std::size_t i = 0; i < tiles_.size(); ++i) {
                Tile& t = tiles_[i];
                render::ViewportRenderer::TileView tv;
                tv.x = static_cast<int>(std::floor(t.x0 * w));
                tv.y = static_cast<int>(std::floor(t.y0 * h));
                tv.w = std::max(1, static_cast<int>(std::floor(t.x1 * w)) - tv.x);
                tv.h = std::max(1, static_cast<int>(std::floor(t.y1 * h)) - tv.y);
                tv.active = i == active_tile_;
                render::Camera2D& c = tv.active ? camera_ : t.camera;
                c.set_viewport(tv.w, tv.h);
                if (!t.framed && snap.has_bounds) {
                    c.frame_bounds(snap.bounds_min, snap.bounds_max, 0.1);
                    t.framed = true;
                }
                tv.camera = c;
                tile_views.push_back(tv);
            }
            cam = camera_;
        }
    }
    if (tile_views.empty()) {
        std::scoped_lock lock(camera_mutex_);
        if (camera_.viewport_width() != w || camera_.viewport_height() != h) {
            camera_.set_viewport(w, h); // a layout, or the frame the split was undone
            cam = camera_;
        }
    }
    if (tile_views.empty()) {
        renderer.render(*target, snap, cam);
    } else {
        renderer.render_tiles(*target, snap, tile_views);
    }
    if (capturing) {
        std::string path;
        {
            std::scoped_lock lock(capture_mutex_);
            path = capture_path_;
        }
        const int cw = target->width();
        const int ch = target->height();
        bool ok = false;
        if (gf != nullptr && cw > 0 && ch > 0) {
            std::vector<unsigned char> px(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch) * 4);
            gf->glReadPixels(0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            QImage img(cw, ch, QImage::Format_RGBA8888);
            const std::size_t row = static_cast<std::size_t>(cw) * 4;
            for (int y = 0; y < ch; ++y) { // GL rows run bottom-up
                std::memcpy(img.scanLine(y), px.data() + static_cast<std::size_t>(ch - 1 - y) * row, row);
            }
            ok = img.save(QString::fromStdString(path), "PNG");
        }
        std::printf("[viewport_capture] %s -> %s\n", path.c_str(), ok ? "saved" : "FAILED");
        std::fflush(stdout);
    }
    const auto t_before_swap = clock::now();
    context.swapBuffers(this);
    const auto t_after_swap = clock::now();
    // Where the display throttle actually sits differs by driver. NVIDIA blocks in
    // swapBuffers; Mesa returns at once and blocks on the NEXT frame's first
    // back-buffer write instead -- which, left alone, lands AFTER the cursor was
    // sampled and silently adds a whole refresh to every frame's input age. So the
    // back buffer is acquired here, deliberately, with a one-pixel clear: whichever
    // call blocks, the loop is now pinned to the refresh before it samples input.
    if (gf != nullptr) {
        gf->glEnable(GL_SCISSOR_TEST);
        gf->glScissor(0, 0, 1, 1);
        gf->glClear(GL_COLOR_BUFFER_BIT);
        gf->glDisable(GL_SCISSOR_TEST);
    }
    const auto now = clock::now();

    // Pacing statistics from this frame.
    const double render_ms = to_ms(t_before_swap - t_sample);
    const double swap_ms = to_ms(t_after_swap - t_before_swap);
    touch_ms = to_ms(now - t_after_swap);
    const double interval_ms = to_ms(now - refresh_anchor);
    refresh_anchor = now;
    render_max_ms = std::max(render_ms, render_max_ms * 0.9);
    // A paced frame whose acquire did not wait at all arrived AFTER the refresh: it
    // slipped a period. Widen the margin so the next frames make it comfortably.
    if (paced && slept_ms > 0.0 && touch_ms < 0.2) {
        render_max_ms += 1.0;
    }
    period_ms = period_ms <= 0.0 ? interval_ms : period_ms * 0.9 + interval_ms * 0.1;
    // vsync is pacing us when the frame's idle time (blocking swap, the throttled
    // acquire, and our own sleep) fills most of a plausible refresh interval.
    paced = period_ms >= 6.0 && period_ms <= 40.0 &&
            (swap_ms + touch_ms + slept_ms) >= interval_ms * 0.5;
    if (timing && stamp != 0 && stamp != last_stamp) {
        last_stamp = stamp;
        const double lat = to_ms(now.time_since_epoch()) - static_cast<double>(stamp) / 1e6;
        lat_sum += lat;
        lat_max = std::max(lat_max, lat);
        if (++lat_n == 20) {
            std::fprintf(stderr,
                         "[timing] input->present %.1f ms avg, %.1f max | refresh %.1f ms, "
                         "render %.2f, swap %.1f, acquire %.1f, slept %.1f, paced=%d\n",
                         lat_sum / lat_n, lat_max, period_ms, render_ms, swap_ms, touch_ms,
                         slept_ms, paced ? 1 : 0);
            lat_sum = lat_max = 0.0;
            lat_n = 0;
        }
    }

    const double dt = std::chrono::duration<double>(now - last).count();
    last = now;
    stats.add_frame(dt);
    fps_.store(stats.fps(), std::memory_order_relaxed);
    frames_rendered_.fetch_add(1, std::memory_order_relaxed);

    if (smoke && ++smoke_frames >= 30) {
        return false; // headless/CI: render a few frames then stop
    }
    return true;
}

void ViewportWindow::render_loop(core::threading::stop_token token) {
    // Running, for park_render_thread(): false again, and whoever waits told, however this
    // thread ends.
    {
        std::scoped_lock lock(park_mutex_);
        render_running_ = true;
    }
    struct Running {
        ViewportWindow* w;
        explicit Running(ViewportWindow* win) : w(win) {}
        Running(const Running&) = delete;
        Running& operator=(const Running&) = delete;
        ~Running() {
            {
                std::scoped_lock lock(w->park_mutex_);
                w->render_running_ = false;
                w->parked_ = false;
            }
            w->park_cv_.notify_all();
        }
    } running{this};

    auto state = create_render_session();
    if (!state) return;
    auto& context = state->context;
    bool current = true;
    // Under the developer hooks every frame is drawn, as the captures and tests expect.
    const bool always_draw = std::getenv("MUSACAD_SMOKE") != nullptr || std::getenv("MUSACAD_SELFTEST") != nullptr ||
                             std::getenv("MUSACAD_NO_IDLE") != nullptr;
    std::uint64_t seen_activity = activity_.load(std::memory_order_relaxed);
    auto last_active = std::chrono::steady_clock::now();
    auto last_frame = last_active;
    while (!token.stop_requested()) {
        {
            std::unique_lock lock(park_mutex_);
            if (park_requested_) {
                context.doneCurrent();
                current = false;
                parked_ = true;
                park_cv_.notify_all();
                park_cv_.wait(lock, [&] { return !park_requested_ || token.stop_requested(); });
                parked_ = false;
            }
        }
        if (token.stop_requested()) break;
        if (!current) {
            if (!context.makeCurrent(this)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            current = true;
            state->paced = false;
            state->refresh_anchor = std::chrono::steady_clock::now();
        }
        // At rest (#110): nothing has happened for half a second, so no frame is drawn until
        // something does -- an event on the window, an overlay or view change, a new drawing
        // from the engine -- or a second has passed. Before, a still window was drawn sixty
        // times a second.
        if (!always_draw) {
            using namespace std::chrono_literals;
            auto now = std::chrono::steady_clock::now();
            if (const std::uint64_t a = activity_.load(std::memory_order_relaxed); a != seen_activity) {
                seen_activity = a;
                last_active = now;
            }
            if (now - last_active > 500ms) {
                bool woke = false;
                bool parking = false;
                while (!woke && now - last_frame < 1s && !token.stop_requested()) {
                    {
                        std::scoped_lock lock(park_mutex_);
                        parking = park_requested_;
                    }
                    if (parking) {
                        break; // parked at the top of the loop, with no frame drawn first
                    }
                    // A new drawing is taken here; the frame below draws it.
                    woke = activity_.load(std::memory_order_relaxed) != seen_activity || engine_.consume_snapshot();
                    if (!woke) {
                        std::this_thread::sleep_for(16ms);
                        now = std::chrono::steady_clock::now();
                    }
                }
                if (woke) {
                    last_active = std::chrono::steady_clock::now();
                }
                state->paced = false; // the refresh is measured again
                state->refresh_anchor = std::chrono::steady_clock::now();
                if (parking) {
                    continue;
                }
            }
        }
        if (token.stop_requested()) break;
        if (!render_frame(*state)) break;
        last_frame = std::chrono::steady_clock::now();
    }
    // RenderSession destroys GPU resources while its context is current.
}

namespace {
/// A dynamic block's flip and visibility grips answer a click; the others are dragged.
bool is_click_grip(const core::GripInfo& g) {
    return g.kind == static_cast<std::uint8_t>(core::GripKind::Flip) ||
           g.kind == static_cast<std::uint8_t>(core::GripKind::Visibility);
}
} // namespace

void ViewportWindow::mousePressEvent(QMouseEvent* event) {
    // VPORTS: a press in another tile makes it the current viewport (AutoCAD: the click
    // that activates a viewport is not a pick; a running command simply continues there).
    if (tiles_split_.load(std::memory_order_relaxed)) {
        const std::size_t t = tile_at(event->position(), devicePixelRatio());
        if (t != static_cast<std::size_t>(active_tile())) {
            activate_tile(t);
            if (event->button() == Qt::LeftButton) {
                rebuild_overlay();
                Q_EMIT pickerInteracted();
                return;
            }
        }
    }
    if (event->button() == Qt::RightButton && (event->modifiers() & Qt::ShiftModifier) != 0) {
        show_osnap_menu(event->globalPosition().toPoint());
        return;
    }
    if (event->button() == Qt::RightButton && pan_mode_ && processor_ != nullptr) {
        QMenu menu;
        menu.setObjectName(QStringLiteral("PanMenu"));
        menu.addAction(Text::tr("Exit"));
        menu.addSeparator();
        QAction* extents = menu.addAction(Text::tr("Zoom Extents"));
        QAction* window = menu.addAction(Text::tr("Zoom Window"));
        QAction* previous = menu.addAction(Text::tr("Zoom Previous"));
        QAction* chosen = menu.exec(event->globalPosition().toPoint());
        if (chosen != nullptr) {
            processor_->cancel();
            if (chosen == extents || chosen == window || chosen == previous) {
                processor_->start_macro("ZOOM", {chosen == extents ? "E" : chosen == window ? "W" : "P"});
            }
        }
        rebuild_overlay();
        Q_EMIT pickerInteracted();
        return;
    }
    if (event->button() == Qt::RightButton) {
        // AutoCAD: right-click is Enter while a command is running -- it ends "Select
        // objects:" and accepts a prompt's default. Idle right-click on a polyline grip
        // opens the grip's menu (AutoCAD's multi-functional grips); elsewhere it is
        // left alone.
        if (processor_ != nullptr && processor_->has_active_command()) {
            sync_selection_to_processor();
            processor_->submit_line("");
            rebuild_overlay();
        } else if (processor_ != nullptr) {
            const double dpr = devicePixelRatio();
            const core::Vec2 screen_px = local_px(event->position(), dpr);
            core::Vec2 world;
            double scale = 1.0;
            {
                std::scoped_lock lock(camera_mutex_);
                world = camera_.screen_to_world(screen_px);
                scale = camera_.scale();
            }
            if (const int gi = grip_at(world, pick_aperture(dpr, scale)); gi >= 0) {
                core::GripInfo ginfo;
                {
                    std::scoped_lock lock(grips_mutex_);
                    ginfo = grips_cache_[static_cast<std::size_t>(gi)];
                }
                if (is_click_grip(ginfo)) {
                    click_dynamic_grip(ginfo, event->globalPosition().toPoint());
                } else {
                    show_grip_menu(ginfo, event->globalPosition().toPoint());
                }
            } else if (box_pending_ || lasso_active_) {
                box_pending_ = false; // right-click abandons a box in progress
                lasso_active_ = false;
                lasso_world_.clear();
                submit_selection_preview(true);
                rebuild_overlay();
            } else {
                show_context_menu(event->globalPosition().toPoint(), world);
            }
        }
        return;
    }
    if (event->button() == Qt::MiddleButton ||
        (event->button() == Qt::LeftButton && pan_mode_)) {
        panning_ = true;
        pan_button_ = event->button();
        if (pan_mode_) setCursor(Qt::ClosedHandCursor);
        last_x_ = event->position().x();
        last_y_ = event->position().y();
        return;
    }
    if (event->button() == Qt::LeftButton && processor_ != nullptr) {
        const double dpr = devicePixelRatio();
        const core::Vec2 screen_px = local_px(event->position(), dpr);
        core::Vec2 world;
        double scale = 1.0;
        {
            std::scoped_lock lock(camera_mutex_);
            world = camera_.screen_to_world(screen_px);
            scale = camera_.scale();
        }
        if (plot_picking_) {
            // Picking a plot window: begin a plain rubber-band drag, ignoring grips/commands.
            selecting_ = true;
            sel_additive_ = false;
            sel_start_screen_ = screen_px;
            sel_start_world_ = world;
            sel_cur_world_ = world;
        } else if (box_pending_) {
            // The second click of a click-click box (PICKAUTO): window left-to-right,
            // crossing right-to-left, as a drag would be.
            box_pending_ = false;
            const bool at_prompt = processor_->in_selection_phase();
            const bool crossing = screen_px.x < sel_start_screen_.x;
            const core::Vec2 mn{std::min(sel_start_world_.x, world.x), std::min(sel_start_world_.y, world.y)};
            const core::Vec2 mx{std::max(sel_start_world_.x, world.x), std::max(sel_start_world_.y, world.y)};
            core::SelectWindowCommand w{mn, mx, crossing, sel_additive_ || at_prompt, at_prompt};
            w.remove = at_prompt && processor_->selection_phase_removing();
            engine_.submit(w);
            finish_gesture();
            rebuild_overlay();
            Q_EMIT pickerInteracted();
            return;
        } else if (processor_->in_selection_phase()) {
            // "Select objects:" -- the same drag the idle canvas uses (a pick, a window
            // left-to-right, a crossing window right-to-left), on the RAW cursor, but
            // always accumulating and announced as "N found". Never a tab-to-tab drop.
            selecting_ = true;
            sel_additive_ = true;
            sel_toggle_ = (event->modifiers() & Qt::ShiftModifier) != 0;
            sel_start_screen_ = screen_px;
            sel_start_world_ = world;
            sel_cur_world_ = world;
            lasso_world_.clear();
            lasso_active_ = false;
            lasso_mode_ = 1;
            had_selection_at_press_ = false;
        } else if (processor_->has_active_command() && processor_->wants_freehand() && !hovered_kind().has_value()) {
            // TRIM / EXTEND Quick mode on empty canvas: a drag draws the freehand path; a
            // click (no drag) is delivered on release, where it starts a fence.
            processor_->set_pick_radius(pick_aperture(dpr, scale));
            freehand_pending_ = true;
            freehand_active_ = false;
            freehand_start_screen_ = screen_px;
            freehand_world_ = {world};
        } else if (processor_->has_active_command()) {
            std::optional<core::Vec2> snap;
            if (snap_has_.load(std::memory_order_relaxed)) {
                snap = core::Vec2{snap_x_.load(std::memory_order_relaxed),
                                  snap_y_.load(std::memory_order_relaxed)};
            }
            processor_->set_pick_radius(pick_aperture(dpr, scale));
            processor_->set_ctrl_held((event->modifiers() & Qt::ControlModifier) != 0);
            processor_->set_shift_held((event->modifiers() & Qt::ShiftModifier) != 0);
            processor_->pick_point(world, snap);
            processor_->set_ctrl_held(false);
            processor_->set_shift_held(false);
            rebuild_overlay();
        } else if (const int gi = grip_at(world, pick_aperture(dpr, scale)); gi >= 0 &&
                                                                             (event->modifiers() & Qt::ShiftModifier) != 0) {
            // Shift + click on a grip: one more hot grip (or, on a hot one, one less). A click
            // on a grip then drags them all with it.
            core::GripInfo ginfo;
            {
                std::scoped_lock lock(grips_mutex_);
                ginfo = grips_cache_[static_cast<std::size_t>(gi)];
            }
            const auto it = std::find_if(hot_grips_.begin(), hot_grips_.end(), [&](const core::GripInfo& g) {
                return g.handle == ginfo.handle && g.index == ginfo.index;
            });
            if (it != hot_grips_.end()) {
                hot_grips_.erase(it);
            } else {
                hot_grips_.push_back(ginfo);
            }
            rebuild_overlay();
        } else if (gi >= 0) {
            // Idle press on a grip of a selected entity: begin a direct-manipulation
            // drag. ORTHO/POLAR resolve relative to the grip's origin.
            core::GripInfo ginfo;
            {
                std::scoped_lock lock(grips_mutex_);
                ginfo = grips_cache_[static_cast<std::size_t>(gi)];
            }
            if (is_click_grip(ginfo)) {
                click_dynamic_grip(ginfo, event->globalPosition().toPoint());
                return;
            }
            core::GripDragCommand begin{core::GripDragCommand::Phase::Begin, ginfo.handle, ginfo.index, {}, 0};
            for (const core::GripInfo& g : hot_grips_) {
                if (!(g.handle == ginfo.handle && g.index == ginfo.index)) {
                    begin.also.emplace_back(g.handle, g.index);
                }
            }
            hot_grips_.clear();
            dragging_grip_ = true;
            grip_origin_ = ginfo.pos;
            grip_press_screen_ = screen_px;
            grip_pressed_ = ginfo;
            processor_->set_pick_radius(pick_aperture(dpr, scale));
            processor_->set_last_point(ginfo.pos);
            grip_begin_ = begin;
            engine_.submit(std::move(begin));
        } else if (pickfirst_ != 0) {
            // Idle: begin a selection drag (single click or window/crossing box). If a
            // selection already exists, this drag may instead be a tab-to-tab transfer
            // (resolved on release if it ends over a document tab). PICKADD 2: a click
            // (and so does PICKADD 1) adds and Shift + click takes a selected object out;
            // PICKADD 0: a click replaces the set and Shift adds.
            selecting_ = true;
            const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
            sel_additive_ = pickadd_ != 0 || shift;
            sel_toggle_ = shift && pickadd_ != 0;
            sel_start_screen_ = screen_px;
            sel_start_world_ = world;
            sel_cur_world_ = world;
            lasso_world_.clear();
            lasso_active_ = false;
            lasso_mode_ = 1;
            had_selection_at_press_ = selection_count_.load(std::memory_order_relaxed) > 0;
        }
    }
    if (event->button() == Qt::LeftButton) {
        Q_EMIT pickerInteracted(); // host re-acquires DYN focus after a viewport pick
    }
}

void ViewportWindow::mouseDoubleClickEvent(QMouseEvent* event) {
    // Double-click a text-bearing entity -> request the in-window editor. Idle only
    // (an active command keeps its own click semantics). Hit-test the cached text
    // targets (already gated to editable/unlocked layers geometry-side).
    if (event->button() == Qt::LeftButton && processor_ != nullptr && !processor_->has_active_command()) {
        // On a layout, a double-click inside a viewport starts editing the model through
        // it (AutoCAD's MSPACE gesture).
        const double dpr0 = devicePixelRatio();
        const core::Vec2 lp0 = local_px(event->position(), dpr0);
        core::Vec2 w0;
        double sc0 = 1.0;
        {
            std::scoped_lock lock(camera_mutex_);
            w0 = camera_.screen_to_world(lp0);
            sc0 = camera_.scale();
        }
        bool in_layout = false;
        bool in_mspace = false;
        core::EntityHandle hit = core::EntityHandle::null();
        {
            std::scoped_lock lock(layers_mutex_);
            in_layout = active_space_ != 0;
            in_mspace = mspace_.active;
            for (const core::ViewportRect& r : viewport_rects_) {
                if (core::viewport::holds(r.center, r.width, r.height, r.shape, w0)) {
                    hit = r.handle;
                }
            }
        }
        if (in_layout && !in_mspace && !hit.is_null()) {
            engine_.submit(core::EnterMspaceCommand{w0, 10.0 * dpr0 / sc0, sc0});
            return;
        }
    }
    if (event->button() != Qt::LeftButton || processor_ == nullptr ||
        processor_->has_active_command() || !text_edit_callback_) {
        return;
    }
    const double dpr = devicePixelRatio();
    const core::Vec2 screen_px = local_px(event->position(), dpr);
    core::Vec2 world;
    double scale = 1.0;
    {
        std::scoped_lock lock(camera_mutex_);
        world = camera_.screen_to_world(screen_px);
        scale = camera_.scale();
    }
    const double pad = pick_aperture(dpr, scale); // pick aperture in world units (DPR-aware)
    TextEditRequest request;
    // Open the editor OUTSIDE the lock (it runs a modal dialog).
    if (text_target_at(world, pad, request)) {
        text_edit_callback_(request);
        return;
    }
    // A block reference with attributes: the attribute editor (AutoCAD's double-click).
    if (attribute_edit_callback_) {
        bool hit = false;
        {
            std::scoped_lock lock(grips_mutex_);
            for (const core::AttribEditTarget& t : attrib_targets_) {
                hit = hit || (world.x >= t.min.x - pad && world.x <= t.max.x + pad &&
                              world.y >= t.min.y - pad && world.y <= t.max.y + pad);
            }
        }
        if (hit) {
            edit_attributes_at(world, pad, true);
            return;
        }
    }
    // A double-click on nothing while editing through a viewport returns to the sheet
    // (AutoCAD's double-click outside the viewport), the view left becoming its view.
    bool in_mspace = false;
    {
        std::scoped_lock lock(layers_mutex_);
        in_mspace = mspace_.active;
    }
    if (in_mspace) {
        core::Vec2 c;
        double s = 0.0;
        {
            std::scoped_lock lock(camera_mutex_);
            c = camera_.center();
            s = camera_.scale();
        }
        engine_.submit(core::LeaveMspaceCommand{c, s});
    }
}

void ViewportWindow::mouseMoveEvent(QMouseEvent* event) {
    if (presentation_.load(std::memory_order_relaxed)) {
        return; // the pointer is not part of the picture: no hover, no snap, no crosshair
    }
    const double dpr = devicePixelRatio();
    const core::Vec2 screen_px = local_px(event->position(), dpr);

    cursor_inside_.store(true, std::memory_order_relaxed);
    cursor_px_x_.store(screen_px.x, std::memory_order_relaxed);
    cursor_px_y_.store(screen_px.y, std::memory_order_relaxed);
    cursor_stamp_ns_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count(),
                           std::memory_order_relaxed);

    double scale = 1.0;
    core::Vec2 world;
    {
        std::scoped_lock lock(camera_mutex_);
        world = camera_.screen_to_world(screen_px);
        scale = camera_.scale();
    }
    if (processor_ != nullptr && processor_->has_active_command()) {
        // Direct distance entry: the constrained cursor's bearing from the last point,
        // kept current at every point prompt (the preview path covers only those with a
        // rubber band).
        std::optional<core::Vec2> snap;
        if (snap_has_.load(std::memory_order_relaxed)) {
            snap = core::Vec2{snap_x_.load(std::memory_order_relaxed), snap_y_.load(std::memory_order_relaxed)};
        }
        processor_->set_cursor_world(processor_->resolve_pick(world, snap));
    }
    Q_EMIT cursorWorldMoved(world.x, world.y);
    Q_EMIT cursorScreenMoved(event->position().x(), event->position().y());

    // Push the cursor to the geometry thread so it can compute the snap candidate
    // and publish it via the snapshot. Coalesced and non-blocking -- no per-move
    // synchronous query.
    constexpr double kApertonPx = 10.0;
    if (processor_ != nullptr) {
        processor_->set_pick_radius(kApertonPx * dpr / scale); // tracking paths lock within it
    }
    submit_cursor(world, kApertonPx * dpr / scale);
    // Object snap tracking: the point under the cursor now, and again in a moment in
    // case the cursor has come to rest on it (no further move would say so).
    note_snap_for_tracking();
    if (rest_timer_ == nullptr) {
        rest_timer_ = new QTimer(this);
        rest_timer_->setSingleShot(true);
        rest_timer_->setInterval(250);
        connect(rest_timer_, &QTimer::timeout, this, [this] { note_snap_for_tracking(); });
    }
    rest_timer_->start(); // restarted by every move: it fires once the cursor rests

    // HATCH's pick (#41): once the cursor rests, the area a pick there would fill is outlined.
    // Asked for only then, so tracing areas never trails the cursor on a large drawing.
    if (processor_ != nullptr && processor_->has_active_command() && processor_->preview().hatch_hover) {
        if (hatch_hover_timer_ == nullptr) {
            hatch_hover_timer_ = new QTimer(this);
            hatch_hover_timer_->setSingleShot(true);
            hatch_hover_timer_->setInterval(150);
            connect(hatch_hover_timer_, &QTimer::timeout, this, [this] {
                if (processor_ == nullptr || !processor_->has_active_command() || !processor_->preview().hatch_hover ||
                    !cursor_inside_.load(std::memory_order_relaxed)) {
                    return;
                }
                core::Vec2 at;
                {
                    std::scoped_lock lock(camera_mutex_);
                    at = camera_.screen_to_world(core::Vec2{cursor_px_x_.load(std::memory_order_relaxed),
                                                            cursor_px_y_.load(std::memory_order_relaxed)});
                }
                engine_.submit(core::HatchPreviewCommand{at, true});
                hatch_preview_sent_ = true;
            });
        }
        hatch_hover_timer_->start();
    }

    // Multi-functional grips: resting on a grip whose object has a menu opens it there.
    if (processor_ != nullptr && !processor_->has_active_command() && !dragging_grip_ && !selecting_ &&
        event->buttons() == Qt::NoButton) {
        const int gi = grip_at(world, pick_aperture(dpr, scale));
        core::GripInfo g{};
        if (gi >= 0) {
            std::scoped_lock lock(grips_mutex_);
            g = grips_cache_[static_cast<std::size_t>(gi)];
        }
        if (gi < 0 || !has_grip_menu(g)) {
            grip_hovering_ = false;
            if (grip_hover_timer_ != nullptr) {
                grip_hover_timer_->stop();
            }
        } else if (!grip_hovering_ || !(g.handle == grip_hover_.handle && g.index == grip_hover_.index)) {
            grip_hovering_ = false;
            grip_hover_ = g;
            if (grip_hover_timer_ == nullptr) {
                grip_hover_timer_ = new QTimer(this);
                grip_hover_timer_->setSingleShot(true);
                grip_hover_timer_->setInterval(600);
                connect(grip_hover_timer_, &QTimer::timeout, this, [this] {
                    if (processor_ == nullptr || processor_->has_active_command() || dragging_grip_ || selecting_ ||
                        grip_hovering_ || !cursor_inside_.load(std::memory_order_relaxed)) {
                        return;
                    }
                    show_grip_menu(grip_hover_, QCursor::pos());
                });
            }
            grip_hover_timer_->start();
        }
    }

    if (panning_) {
        const double dx = event->position().x() - last_x_;
        const double dy = event->position().y() - last_y_;
        last_x_ = event->position().x();
        last_y_ = event->position().y();
        std::scoped_lock lock(camera_mutex_);
        camera_.pan_pixels(core::Vec2{dx * dpr, dy * dpr});
    }
    if (dragging_grip_ && processor_ != nullptr) {
        // Resolve the dragged point (OSNAP wins, else ORTHO/POLAR/grid vs the grip
        // origin) and push it to the geometry thread for the transient preview.
        std::optional<core::Vec2> snap;
        if (snap_has_.load(std::memory_order_relaxed)) {
            snap = core::Vec2{snap_x_.load(std::memory_order_relaxed),
                              snap_y_.load(std::memory_order_relaxed)};
        }
        const core::Vec2 target = processor_->resolve_pick(world, snap);
        engine_.submit(
            core::GripDragCommand{core::GripDragCommand::Phase::Move, {}, 0, target, 0});
    }
    if (freehand_pending_) {
        if (!freehand_active_ && core::length(screen_px - freehand_start_screen_) >= 4.0 * dpr) {
            freehand_active_ = true;
        }
        if (freehand_active_ && core::length(world - freehand_world_.back()) * scale >= 2.0 * dpr) {
            freehand_world_.push_back(world);
        }
    }
    if (selecting_ || box_pending_) {
        sel_cur_world_ = world;
        if (selecting_ && !plot_picking_ && pickdrag_ == 2 &&
            core::length(screen_px - sel_start_screen_) >= 4.0 * dpr) {
            // PICKDRAG 2: press-and-drag is a lasso; the polygon grows with the cursor.
            if (!lasso_active_) {
                lasso_active_ = true;
                lasso_world_ = {sel_start_world_};
                // AutoCAD: a lasso started leftwards is a crossing, rightwards a window.
                lasso_mode_ = screen_px.x < sel_start_screen_.x ? 2 : 1;
            }
            if (core::length(world - lasso_world_.back()) * scale >= 2.0 * dpr) {
                lasso_world_.push_back(world);
            }
        }
        if (!plot_picking_ && !had_selection_at_press_ && (box_pending_ || pickdrag_ != 0)) {
            submit_selection_preview(false);
        }
    }
    rebuild_overlay();
}

void ViewportWindow::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == pan_button_) {
        panning_ = false;
        pan_button_ = Qt::NoButton;
        if (pan_mode_) setCursor(Qt::OpenHandCursor);
        Q_EMIT pickerInteracted();
        return;
    }
    if (event->button() == Qt::LeftButton && freehand_pending_ && processor_ != nullptr) {
        freehand_pending_ = false;
        const double dpr = devicePixelRatio();
        const core::Vec2 rel_screen = local_px(event->position(), dpr);
        core::Vec2 world;
        {
            std::scoped_lock lock(camera_mutex_);
            world = camera_.screen_to_world(rel_screen);
        }
        processor_->set_shift_held((event->modifiers() & Qt::ShiftModifier) != 0);
        if (freehand_active_) {
            freehand_active_ = false;
            std::vector<core::Vec2> path = std::move(freehand_world_);
            freehand_world_.clear();
            if (core::length(world - path.back()) > 0.0) {
                path.push_back(world);
            }
            processor_->submit_freehand(path);
        } else {
            freehand_world_.clear();
            processor_->pick_point(world, std::nullopt); // a click on empty space
        }
        processor_->set_shift_held(false);
        rebuild_overlay();
        Q_EMIT pickerInteracted();
        return;
    }
    if (event->button() == Qt::LeftButton && dragging_grip_ && processor_ != nullptr) {
        dragging_grip_ = false;
        const double dpr = devicePixelRatio();
        const core::Vec2 rel_screen = local_px(event->position(), dpr);
        if (core::length(rel_screen - grip_press_screen_) < 4.0 * dpr) {
            // A click, not a drag: the grip is hot and the grip modes take over (the
            // engine's drag stays under way for STRETCH).
            bool radius = false;
            const std::optional<core::Vec2> anchor = grip_anchor_of(grip_pressed_, radius);
            processor_->start_grip_mode(grip_begin_, grip_pressed_.pos, anchor, radius);
            rebuild_overlay();
            return;
        }
        core::Vec2 world;
        {
            std::scoped_lock lock(camera_mutex_);
            world = camera_.screen_to_world(rel_screen);
        }
        std::optional<core::Vec2> snap;
        if (snap_has_.load(std::memory_order_relaxed)) {
            snap = core::Vec2{snap_x_.load(std::memory_order_relaxed),
                              snap_y_.load(std::memory_order_relaxed)};
        }
        const core::Vec2 target = processor_->resolve_pick(world, snap);
        const std::uint64_t group = processor_->begin_group();
        // Ctrl as the drag ends: a copy, the original staying (as STRETCH's Copy).
        const bool copy = (event->modifiers() & Qt::ControlModifier) != 0;
        engine_.submit(
            core::GripDragCommand{core::GripDragCommand::Phase::Commit, {}, 0, target, group, copy});
        processor_->clear_last_point();
        rebuild_overlay();
        return;
    }
    if (event->button() == Qt::LeftButton && selecting_) {
        selecting_ = false;
        const double dpr = devicePixelRatio();
        const core::Vec2 rel_screen = local_px(event->position(), dpr);
        double scale = 1.0;
        core::Vec2 world;
        {
            std::scoped_lock lock(camera_mutex_);
            world = camera_.screen_to_world(rel_screen);
            scale = camera_.scale();
        }
        if (plot_picking_) {
            // Deliver the picked plot window (two world corners) and disarm. A real drag
            // delivers ok=true; a click-without-drag delivers ok=false (cancel). Either
            // way the callback fires exactly once so the host re-opens the dialog.
            plot_picking_ = false;
            const double drag = core::length(rel_screen - sel_start_screen_);
            if (auto cb = std::move(plot_pick_callback_)) {
                plot_pick_callback_ = nullptr;
                if (drag >= 4.0 * dpr) {
                    const core::Vec2 mn{std::min(sel_start_world_.x, world.x),
                                        std::min(sel_start_world_.y, world.y)};
                    const core::Vec2 mx{std::max(sel_start_world_.x, world.x),
                                        std::max(sel_start_world_.y, world.y)};
                    cb(true, mn, mx);
                } else {
                    cb(false, {}, {});
                }
            }
            rebuild_overlay();
            return;
        }
        const double drag_px = core::length(rel_screen - sel_start_screen_);
        // Tab-to-tab drag: a selection existed at press and the user dragged it onto a
        // different document's tab. The host maps the drop position to a tab and performs
        // the cross-document transfer (copy -> switch -> paste). Selection is still the
        // press-time set here (the window-select below has not run yet).
        if (had_selection_at_press_ && drag_px >= 4.0 * dpr && selection_drop_cb_ &&
            selection_drop_cb_(event->globalPosition().toPoint())) {
            had_selection_at_press_ = false;
            rebuild_overlay();
            return;
        }
        had_selection_at_press_ = false;
        // At a command's "Select objects:" prompt the engine echoes AutoCAD's "N found".
        const bool announce = processor_ != nullptr && processor_->in_selection_phase();
        const bool removing = announce && processor_->selection_phase_removing();
        if (lasso_active_) {
            // PICKDRAG 2: the lasso closes (or, as a fence, ends) where the button went up.
            lasso_active_ = false;
            std::vector<core::Vec2> pts = std::move(lasso_world_);
            lasso_world_.clear();
            if (lasso_mode_ == 3 ? pts.size() >= 2 : pts.size() >= 3) {
                if (lasso_mode_ == 3) {
                    engine_.submit(core::SelectFenceCommand{std::move(pts), removing, announce});
                } else {
                    if (!sel_additive_ && !announce) {
                        engine_.submit(core::ClearSelectionCommand{});
                    }
                    engine_.submit(core::SelectPolygonCommand{std::move(pts), lasso_mode_ == 2, removing, announce});
                }
            }
            finish_gesture();
        } else if (drag_px < 4.0 * dpr) {
            const bool over_object = hovered_kind().has_value();
            if (over_object || !(pickauto_ != 0 && (pickdrag_ != 1))) {
                // Single-click pick; Shift + click toggles (PICKADD 2); cycling offers the
                // list when several objects sit under the aperture.
                core::SelectPickCommand pk{world, pick_aperture(dpr, scale), sel_additive_, announce};
                pk.remove = removing;
                pk.toggle = sel_toggle_ && !removing;
                pk.cycle = selectioncycling_ != 0;
                engine_.submit(pk);
                finish_gesture();
            } else {
                // An empty click starts a click-click box (PICKAUTO); idle, it also
                // drops the selection, as AutoCAD's does.
                if (!sel_additive_ && !announce) {
                    engine_.submit(core::ClearSelectionCommand{});
                }
                box_pending_ = true;
                sel_cur_world_ = world;
            }
        } else if (pickdrag_ == 0) {
            // PICKDRAG 0: a box takes two clicks; pressing and dragging does nothing.
            rebuild_overlay();
            return;
        } else {
            // Window (left->right) vs crossing (right->left), per AutoCAD.
            const bool crossing = rel_screen.x < sel_start_screen_.x;
            const core::Vec2 mn{std::min(sel_start_world_.x, world.x),
                                std::min(sel_start_world_.y, world.y)};
            const core::Vec2 mx{std::max(sel_start_world_.x, world.x),
                                std::max(sel_start_world_.y, world.y)};
            core::SelectWindowCommand w{mn, mx, crossing, sel_additive_, announce};
            w.remove = removing;
            engine_.submit(w);
            finish_gesture();
        }
        rebuild_overlay();
        Q_EMIT pickerInteracted();
    }
}

namespace {
// A polyline segment with a bulge (an arc) as line segments, or the straight segment.
void append_bulge_segment(std::vector<core::Vec2>& seg, core::Vec2 p0, core::Vec2 p1, double bulge) {
    if (std::abs(bulge) <= 1e-12) {
        seg.push_back(p0);
        seg.push_back(p1);
        return;
    }
    const core::BulgeArc arc = core::arc_from_bulge(p0, p1, bulge);
    const int n = std::max(6, static_cast<int>(std::abs(arc.sweep) / core::kTwoPi * 64.0));
    for (int k = 0; k < n; ++k) {
        const double t0 = arc.a0 + arc.sweep * k / n;
        const double t1 = arc.a0 + arc.sweep * (k + 1) / n;
        seg.push_back({arc.center.x + arc.radius * std::cos(t0), arc.center.y + arc.radius * std::sin(t0)});
        seg.push_back({arc.center.x + arc.radius * std::cos(t1), arc.center.y + arc.radius * std::sin(t1)});
    }
}

// The arc a construction gives, as line segments.
void append_arc(std::vector<core::Vec2>& seg, const core::ConstructedArc& arc) {
    double sweep = arc.end - arc.start;
    while (sweep < 0.0) {
        sweep += core::kTwoPi;
    }
    const int n = std::max(8, static_cast<int>(sweep / core::kTwoPi * 96.0));
    for (int i = 0; i < n; ++i) {
        const double t0 = arc.start + sweep * static_cast<double>(i) / n;
        const double t1 = arc.start + sweep * static_cast<double>(i + 1) / n;
        seg.push_back({arc.center.x + arc.radius * std::cos(t0), arc.center.y + arc.radius * std::sin(t0)});
        seg.push_back({arc.center.x + arc.radius * std::cos(t1), arc.center.y + arc.radius * std::sin(t1)});
    }
}

void tess_circle(core::Vec2 c, double r, std::vector<core::Vec2>& out) {
    constexpr int kN = 64;
    core::Vec2 prev{c.x + r, c.y};
    for (int i = 1; i <= kN; ++i) {
        const double a = (static_cast<double>(i) / kN) * core::kTwoPi;
        const core::Vec2 cur{c.x + r * std::cos(a), c.y + r * std::sin(a)};
        out.push_back(prev);
        out.push_back(cur);
        prev = cur;
    }
}

// Flatten a dimension's computed geometry into preview line segments (ext + dim +
// arrow outlines + the live label as stroke text), for the placement rubber-band.
void dim_preview_segments(const core::DimData& d, const core::DimStyle& style,
                          std::vector<core::Vec2>& seg) {
    const core::DimGeometry g = core::compute_dim_geometry(d, style, core::Rgb{});
    const auto add = [&](const std::vector<core::Vec2>& v) {
        seg.insert(seg.end(), v.begin(), v.end());
    };
    add(g.ext_lines);
    add(g.dim_lines);
    add(g.arrow_lines);
    // Filled arrowheads -> draw their triangle outlines as preview lines.
    for (std::size_t i = 0; i + 2 < g.arrow_fills.size(); i += 3) {
        seg.push_back(g.arrow_fills[i]);
        seg.push_back(g.arrow_fills[i + 1]);
        seg.push_back(g.arrow_fills[i + 1]);
        seg.push_back(g.arrow_fills[i + 2]);
        seg.push_back(g.arrow_fills[i + 2]);
        seg.push_back(g.arrow_fills[i]);
    }
    core::append_dim_label_segments(g, seg);
}
} // namespace

void ViewportWindow::show_polyline_grip_menu(const core::GripInfo& grip, QPoint global) {
    using Op = core::PolylineVertexCommand::Op;
    const bool segment = grip.index >= core::kSegmentGripBase;
    QMenu menu;
    QAction* stretch = menu.addAction(segment ? Text::tr("Stretch") : Text::tr("Stretch Vertex"));
    QAction* add = menu.addAction(Text::tr("Add Vertex"));
    QAction* remove = segment ? nullptr : menu.addAction(Text::tr("Remove Vertex"));
    QAction* to_arc = segment ? menu.addAction(Text::tr("Convert to Arc")) : nullptr;
    QAction* to_line = segment ? menu.addAction(Text::tr("Convert to Line")) : nullptr;
    QAction* chosen = menu.exec(global);
    if (chosen == nullptr) {
        return;
    }
    if (chosen == stretch) {
        engine_.submit(core::GripDragCommand{core::GripDragCommand::Phase::Begin, grip.handle, grip.index, {}, 0});
        processor_->set_last_point(grip.pos);
        bool radius = false;
        const std::optional<core::Vec2> anchor = grip_anchor_of(grip, radius);
        processor_->start_grip_mode(core::GripDragCommand{core::GripDragCommand::Phase::Begin, grip.handle, grip.index, {}, 0},
                                    grip.pos, anchor, radius);
        rebuild_overlay();
        return;
    }
    Op op = Op::AddVertex;
    if (chosen == remove) {
        op = Op::RemoveVertex;
    } else if (chosen == to_arc) {
        op = Op::ToArc;
    } else if (chosen == to_line) {
        op = Op::ToLine;
    } else if (chosen != add) {
        return;
    }
    const std::uint64_t group = processor_->begin_group();
    engine_.submit(core::PolylineVertexCommand{grip.handle, grip.index, op, group});
    rebuild_overlay();
}

bool ViewportWindow::has_grip_menu(const core::GripInfo& grip) {
    switch (grip.handle.kind) {
    case core::EntityKind::Polyline:
    case core::EntityKind::Dimension: return true;
    case core::EntityKind::Line: return grip.index <= 1;
    case core::EntityKind::Arc: return grip.index >= 1 && grip.index <= 3;
    default: return false;
    }
}

bool ViewportWindow::show_grip_menu(const core::GripInfo& grip, QPoint global) {
    grip_hovering_ = true; // a menu shown: resting there again does not reopen it
    switch (grip.handle.kind) {
    case core::EntityKind::Polyline:
        show_polyline_grip_menu(grip, global);
        return true;
    case core::EntityKind::Dimension:
        show_dimension_grip_menu(grip, global);
        return true;
    default:
        if (has_grip_menu(grip)) {
            show_curve_grip_menu(grip, global);
            return true;
        }
        return false;
    }
}

void ViewportWindow::show_curve_grip_menu(const core::GripInfo& grip, QPoint global) {
    QMenu menu;
    QAction* stretch = menu.addAction(Text::tr("Stretch"));
    QAction* other = menu.addAction(grip.index == 3 ? Text::tr("Radius") : Text::tr("Lengthen"));
    QAction* chosen = menu.exec(global);
    if (processor_ == nullptr || (chosen != stretch && chosen != other)) {
        return;
    }
    core::GripDragCommand begin{core::GripDragCommand::Phase::Begin, grip.handle, grip.index, {}, 0};
    begin.variant = static_cast<std::uint8_t>(chosen == stretch ? 0 : grip.index == 3 ? 2 : 1);
    engine_.submit(begin);
    processor_->set_last_point(grip.pos);
    bool radius = false;
    const std::optional<core::Vec2> anchor = grip_anchor_of(grip, radius);
    processor_->start_grip_mode(begin, grip.pos, anchor, radius);
    rebuild_overlay();
}

void ViewportWindow::click_dynamic_grip(const core::GripInfo& grip, QPoint global) {
    if (processor_ == nullptr || grip.index == 0) {
        return;
    }
    core::DynamicValueCommand c;
    c.handle = grip.handle;
    c.parameter = grip.index - 1;
    if (grip.kind == static_cast<std::uint8_t>(core::GripKind::Flip)) {
        c.toggle = true;
    } else {
        core::VisibilityMenu states;
        {
            std::scoped_lock lock(grips_mutex_);
            for (const core::VisibilityMenu& m : visibility_menus_) {
                if (m.handle == grip.handle && m.parameter == c.parameter) {
                    states = m;
                }
            }
        }
        QMenu menu;
        menu.setObjectName(QStringLiteral("VisibilityMenu"));
        for (std::size_t i = 0; i < states.states.size(); ++i) {
            QAction* a = menu.addAction(QString::fromStdString(states.states[i]).replace('&', QStringLiteral("&&")));
            a->setCheckable(true);
            a->setChecked(i == states.current);
            a->setData(static_cast<int>(i));
        }
        const QAction* chosen = menu.exec(global);
        if (chosen == nullptr || chosen->data().toInt() == static_cast<int>(states.current)) {
            return;
        }
        c.value.x = chosen->data().toInt();
    }
    c.group = processor_->begin_group();
    engine_.submit(c);
    rebuild_overlay();
}

void ViewportWindow::show_dimension_grip_menu(const core::GripInfo& grip, QPoint global) {
    using Op = core::DimGripMenuCommand::Op;
    const bool text = grip.index == core::DimData::kTextGripIndex;
    QMenu menu;
    QAction* stretch = menu.addAction(Text::tr("Stretch"));
    QAction* with_line = text ? menu.addAction(Text::tr("Move with Dim Line")) : nullptr;
    QAction* text_only = text ? menu.addAction(Text::tr("Move Text Only")) : nullptr;
    QAction* with_leader = text ? menu.addAction(Text::tr("Move with Leader")) : nullptr;
    QAction* above = text ? menu.addAction(Text::tr("Above Dim Line")) : nullptr;
    QAction* center = text ? menu.addAction(Text::tr("Center Vertically")) : nullptr;
    QAction* reset = text ? menu.addAction(Text::tr("Reset Text Position")) : nullptr;
    QAction* cont = text ? nullptr : menu.addAction(Text::tr("Continue Dimension"));
    QAction* base = text ? nullptr : menu.addAction(Text::tr("Baseline Dimension"));
    QAction* flip = text ? nullptr : menu.addAction(Text::tr("Flip Arrow"));
    QAction* chosen = menu.exec(global);
    if (chosen == nullptr || processor_ == nullptr) {
        return;
    }
    if (chosen == stretch || chosen == with_line || chosen == text_only || chosen == with_leader) {
        // The grip made hot, as a click on it does; the text grip's choices drag the text
        // that way, and the dimension keeps it as its text movement.
        const std::int8_t move = chosen == with_line ? 0 : chosen == text_only ? 2 : chosen == with_leader ? 1 : -1;
        core::GripDragCommand begin{core::GripDragCommand::Phase::Begin, grip.handle, grip.index, {}, 0};
        begin.text_move = move;
        engine_.submit(begin);
        processor_->set_last_point(grip.pos);
        processor_->start_grip_mode(begin, grip.pos);
        rebuild_overlay();
        return;
    }
    if (chosen == cont || chosen == base) {
        // DIMCONTINUE / DIMBASELINE from this dimension, at the extension line of the grip.
        processor_->submit_line(chosen == cont ? "DIMCONTINUE" : "DIMBASELINE");
        processor_->submit_line("S");
        processor_->pick_point(grip.pos, grip.pos);
        rebuild_overlay();
        return;
    }
    Op op = Op::FlipArrow;
    if (chosen == above) {
        op = Op::AboveLine;
    } else if (chosen == center) {
        op = Op::CenterVertically;
    } else if (chosen == reset) {
        op = Op::ResetText;
    } else if (chosen != flip) {
        return;
    }
    engine_.submit(core::DimGripMenuCommand{op, grip.handle, grip.pos, processor_->begin_group()});
    rebuild_overlay();
}

int ViewportWindow::grip_at(core::Vec2 world, double radius_world) const {
    if (grips_on_.load() == 0) {
        return -1; // GRIPS 0: none shown, none to grab
    }
    std::scoped_lock lock(grips_mutex_);
    int best = -1;
    double best_d2 = radius_world * radius_world;
    for (std::size_t i = 0; i < grips_cache_.size(); ++i) {
        const double d2 = core::length_squared(grips_cache_[i].pos - world);
        if (d2 <= best_d2) {
            best_d2 = d2;
            best = static_cast<int>(i);
        }
    }
    return best;
}

void ViewportWindow::rebuild_overlay() {
    note_activity();
    std::optional<core::Vec2> pending_stretch; // live STRETCH delta to stream, if any
    std::optional<core::TransformPreviewCommand> pending_transform; // live ROTATE / SCALE band
    live_kind_ = 0;
    render::RenderOverlay ov;

    // Drop any typed Dynamic-Input value once the command/rubber-band ends, so a new
    // command never inherits stale field text.
    if (!dyn_capturing() && (dyn_any_typed() || dyn_active_slot_ != 0)) {
        dyn_reset();
    }

    ov.hide_selection = highlight_ == 0;
    if (!hot_grips_.empty()) {
        // Shift's hot grips, while their objects are still selected with them there.
        std::scoped_lock lock(grips_mutex_);
        std::erase_if(hot_grips_, [&](const core::GripInfo& h) {
            return std::none_of(grips_cache_.begin(), grips_cache_.end(), [&](const core::GripInfo& g) {
                return g.handle == h.handle && g.index == h.index && g.pos == h.pos;
            });
        });
        for (const core::GripInfo& h : hot_grips_) {
            ov.hot_grips.push_back(h.pos);
        }
    }
    if (freehand_active_) {
        ov.lasso = freehand_world_;
        ov.lasso_mode = 3; // drawn as a fence: an open path
    } else if (lasso_active_) {
        ov.lasso = lasso_world_;
        ov.lasso.push_back(sel_cur_world_);
        ov.lasso_mode = lasso_mode_;
    } else if ((selecting_ && (pickdrag_ != 0 || plot_picking_)) || box_pending_) { // PICKDRAG 0: no box to drag
        const double drag_px = std::abs(cursor_px_x_.load(std::memory_order_relaxed) -
                                        sel_start_screen_.x);
        ov.rect_mode = (cursor_px_x_.load(std::memory_order_relaxed) < sel_start_screen_.x) ? 2 : 1;
        ov.rect_a = sel_start_world_;
        ov.rect_b = sel_cur_world_;
        if (drag_px < 1.0) {
            ov.rect_mode = 0; // not yet a meaningful box
        }
    }

    if (processor_ != nullptr && processor_->has_active_command() &&
        processor_->preview().kind == command::PreviewKind::None && !processor_->in_selection_phase()) {
        core::Vec2 raw;
        {
            std::scoped_lock lock(camera_mutex_);
            raw = camera_.screen_to_world(core::Vec2{cursor_px_x_.load(std::memory_order_relaxed),
                                                     cursor_px_y_.load(std::memory_order_relaxed)});
        }
        std::optional<core::Vec2> snap;
        if (snap_has_.load(std::memory_order_relaxed)) {
            snap = core::Vec2{snap_x_.load(std::memory_order_relaxed),
                              snap_y_.load(std::memory_order_relaxed)};
        }
        append_tracking(ov, processor_->resolve_pick(raw, snap));
    }

    if (processor_ != nullptr && processor_->preview().kind != command::PreviewKind::None) {
        core::Vec2 raw;
        {
            std::scoped_lock lock(camera_mutex_);
            raw = camera_.screen_to_world(core::Vec2{cursor_px_x_.load(std::memory_order_relaxed),
                                                     cursor_px_y_.load(std::memory_order_relaxed)});
        }
        std::optional<core::Vec2> snap;
        if (snap_has_.load(std::memory_order_relaxed)) {
            snap = core::Vec2{snap_x_.load(std::memory_order_relaxed),
                              snap_y_.load(std::memory_order_relaxed)};
        }
        const core::Vec2 cur = processor_->resolve_pick(raw, snap);
        dyn_cursor_ = cur; // for composing a typed value on Enter
        processor_->set_cursor_world(cur); // direct distance entry follows this bearing
        Q_EMIT constrainedCursorMoved(cur.x, cur.y); // DYN live values read this
        const command::PreviewSpec& pv = processor_->preview();
        const auto& pts = pv.points;
        // On-canvas Dynamic Input: a typed field pins that dimension -- the preview
        // draws to the locked point while the cursor drives the unlocked DOF.
        const bool dim = dyn_enabled_ && (dyn_bits_.load() & 2) != 0 && dyn_dimensional();
        std::array<std::optional<double>, 4> dyn_typed{};
        if (dim) {
            for (std::size_t i = 0; i < dyn_buf_.size(); ++i) {
                dyn_typed[i] = dyn_parse(dyn_buf_[i]);
            }
        }
        // A hot grip's stretch measured from the object: its length, angle and their changes.
        const core::Vec2 cur_eff = command::dyn_point(pv, cur, dyn_typed, processor_->ucs());
        // Live STRETCH: stream the (ortho/snap/DYN-resolved) cursor delta to the geometry
        // thread, which previews the whole selection stretched by it. Only on change, so
        // a redraw that did not move the cursor does not resubmit the same preview.
        if (pv.grip_hot && core::length(cur_eff - last_hot_grip_target_) > 1e-12) {
            // A hot grip's STRETCH: the engine previews the object with the grip here.
            last_hot_grip_target_ = cur_eff;
            engine_.submit(core::GripDragCommand{core::GripDragCommand::Phase::Move, {}, 0, cur_eff, 0});
        }
        if (pv.live_stretch && !pts.empty()) {
            const core::Vec2 delta = cur_eff - pts[0];
            if (!stretch_preview_sent_ || core::length(delta - last_stretch_delta_) > 1e-12) {
                pending_stretch = delta; // submitted after the overlay hand-off below
                last_stretch_delta_ = delta;
                stretch_preview_sent_ = true;
            }
        } else {
            stretch_preview_sent_ = false;
        }
        auto& seg = ov.preview_segments;
        switch (pv.kind) {
        case command::PreviewKind::Segment:
            if (!pts.empty()) {
                seg.push_back(pts[0]);
                seg.push_back(cur_eff);
            }
            break;
        case command::PreviewKind::Polyline: {
            if (!pv.mline_offsets.empty() && !pts.empty()) {
                // MLINE: the multiline the clicks so far and the cursor would make.
                std::vector<core::Vec2> path = pts;
                if (core::length(cur_eff - path.back()) > 1e-12) {
                    path.push_back(cur_eff);
                }
                if (path.size() >= 2) {
                    const std::vector<core::Vec2> w =
                        core::mline::miters(path, false, pv.mline_start_angle, pv.mline_end_angle);
                    double hi = pv.mline_offsets.front();
                    double lo = hi;
                    for (const double d : pv.mline_offsets) {
                        hi = std::max(hi, d);
                        lo = std::min(lo, d);
                        for (std::size_t i = 1; i < path.size(); ++i) {
                            seg.push_back(path[i - 1] + w[i - 1] * d);
                            seg.push_back(path[i] + w[i] * d);
                        }
                    }
                    for (const std::size_t i : {std::size_t{0}, path.size() - 1}) {
                        seg.push_back(path[i] + w[i] * hi);
                        seg.push_back(path[i] + w[i] * lo);
                    }
                }
                break;
            }
            for (std::size_t i = 1; i < pts.size(); ++i) {
                append_bulge_segment(seg, pts[i - 1], pts[i], i - 1 < pv.bulges.size() ? pv.bulges[i - 1] : 0.0);
            }
            if (pts.empty()) {
                break;
            }
            // The segment the click would add: a line, or the arc of the step in hand.
            const core::Vec2 last = pts.back();
            const bool ctrl = (QGuiApplication::keyboardModifiers() & Qt::ControlModifier) != 0;
            std::optional<core::ConstructedArc> arc;
            switch (pv.pline_arc_mode) {
            case 1:
                arc = core::arc_start_end_direction(last, cur, pv.pline_tangent + (ctrl ? core::kPi : 0.0));
                break;
            case 2:
                arc = core::arc_start_end_angle(last, cur, pv.pline_angle, ctrl);
                break;
            case 3:
                arc = core::arc_start_center_end(last, pv.pline_center, cur, ctrl);
                break;
            case 4:
                arc = core::arc_start_end_direction(last, cur, pv.pline_tangent);
                break;
            case 5:
                arc = core::arc_start_end_radius(last, cur, pv.pline_radius, ctrl);
                break;
            case 6:
                arc = core::arc_three_points(last, pv.pline_second, cur);
                break;
            default:
                break;
            }
            // The band of every wide segment, outlined: the committed ones, then the
            // one the click would add (it tapers from pline_w0 to pline_w1).
            const auto band = [&](core::Vec2 a, core::Vec2 b, double bulge, double w0, double w1) {
                if (!(w0 > 0.0) && !(w1 > 0.0)) {
                    return;
                }
                const std::array<core::Vec2, 2> v{a, b};
                const std::array<double, 2> bl{bulge, 0.0};
                const std::array<double, 4> w{w0, w1, w0, w1};
                const double d = core::distance(a, b);
                const double r = std::abs(bulge) > 1e-12
                                     ? d * (1.0 + bulge * bulge) / (4.0 * std::abs(bulge))
                                     : d;
                core::pline::band_outline(v, bl, w, false, std::max(r * 1e-3, 1e-9), seg);
            };
            for (std::size_t i = 1; i < pts.size() && 2 * i - 1 < pv.widths.size(); ++i) {
                band(pts[i - 1], pts[i], i - 1 < pv.bulges.size() ? pv.bulges[i - 1] : 0.0,
                     pv.widths[2 * i - 2], pv.widths[2 * i - 1]);
            }
            if (arc) {
                append_arc(seg, *arc);
                band(last, arc->end_point, arc->bulge(), pv.pline_w0, pv.pline_w1);
            } else {
                // A plain next-point pick follows the Dynamic Input fields when typed.
                const core::Vec2 to = pv.pline_dyn ? cur_eff : cur;
                seg.push_back(last);
                seg.push_back(to);
                band(last, to, 0.0, pv.pline_w0, pv.pline_w1);
            }
            break;
        }
        case command::PreviewKind::Rectangle:
            if (!pts.empty()) {
                const core::Vec2 a = pts[0];
                core::Vec2 b = cur_eff;
                if (pv.fixed_w > 0.0 && pv.fixed_h > 0.0) {
                    // RECTANGLE Dimensions/Area: fixed size; the cursor's quadrant relative
                    // to `a` flips which way the rectangle extends (NE/NW/SE/SW).
                    const core::Vec2 d = core::Ucs{a, pv.rect_rotation}.to_ucs(cur);
                    b = {a.x + (d.x >= 0.0 ? pv.fixed_w : -pv.fixed_w), a.y + (d.y >= 0.0 ? pv.fixed_h : -pv.fixed_h)};
                } else if (pv.rect_rotation != 0.0) {
                    b = a + core::Ucs{a, pv.rect_rotation}.to_ucs(cur_eff); // its far corner is at the cursor
                }
                // The outline the commit will make: rotated about `a`, corners rounded or
                // chamfered as RECTANG's [Fillet] / [Chamfer] are set.
                std::vector<core::Vec2> c;
                std::vector<double> bulges;
                core::polyline_ops::rectangle_outline(a, b, pv.rect_rotation, pv.rect_fillet,
                                                      pv.rect_chamfer_d1, pv.rect_chamfer_d2, c, bulges);
                for (std::size_t i = 0; i < c.size(); ++i) {
                    append_bulge_segment(seg, c[i], c[(i + 1) % c.size()],
                                         i < bulges.size() ? bulges[i] : 0.0);
                }
                if (pv.mtext_attach >= 0) {
                    // MTEXT: an arrow the way the text flows from where it hangs -- down from a
                    // top justification, up from a bottom one, both ways from the middle.
                    const double x0 = std::min(a.x, b.x);
                    const double x1 = std::max(a.x, b.x);
                    const double y0 = std::min(a.y, b.y);
                    const double y1 = std::max(a.y, b.y);
                    const double len = std::min(x1 - x0, y1 - y0) * 0.25;
                    const double cx = (x0 + x1) * 0.5;
                    const auto arrow = [&](double from_y, double to_y) {
                        if (len <= 1e-9) {
                            return;
                        }
                        const double dir = to_y < from_y ? -1.0 : 1.0;
                        seg.push_back({cx, from_y});
                        seg.push_back({cx, to_y});
                        seg.push_back({cx, to_y});
                        seg.push_back({cx - len * 0.3, to_y - dir * len * 0.4});
                        seg.push_back({cx, to_y});
                        seg.push_back({cx + len * 0.3, to_y - dir * len * 0.4});
                    };
                    const int row = pv.mtext_attach / 3;
                    if (row != 2) {
                        arrow(y0 + len * 1.2, y0 + len * 0.2); // down, at the foot
                    }
                    if (row != 0) {
                        arrow(y1 - len * 1.2, y1 - len * 0.2); // up, at the head
                    }
                }
            }
            break;
        case command::PreviewKind::Circle:
            if (pv.circle_mode == 3 && pts.size() >= 2) {
                // 3P: the circle through the two points and the cursor (a line while
                // they are collinear).
                core::Vec2 c;
                double r = 0.0;
                if (core::circumcircle(pts[0], pts[1], cur, c, r)) {
                    tess_circle(c, r, seg);
                } else {
                    seg.push_back(pts[0]);
                    seg.push_back(cur);
                }
            } else if (!pts.empty()) {
                const double d = core::distance(pts[0], cur_eff);
                if (pv.circle_mode == 2) { // 2P: the cursor is the other end of the diameter
                    tess_circle((pts[0] + cur_eff) * 0.5, d * 0.5, seg);
                } else { // centre + radius, or centre + diameter (the drag is the diameter)
                    tess_circle(pts[0], pv.circle_mode == 1 ? d * 0.5 : d, seg);
                }
                seg.push_back(pts[0]);
                seg.push_back(cur_eff);
            }
            break;
        case command::PreviewKind::Spline:
            if (!pts.empty()) {
                std::vector<core::Vec2> through(pts.begin(), pts.end());
                std::optional<core::Vec2> start_dir = pv.spline_start_tangent;
                std::optional<core::Vec2> end_dir;
                if (pv.spline_tangent_cursor == 1) {
                    start_dir = cur_eff - pts.front();
                } else if (pv.spline_tangent_cursor == 2) {
                    end_dir = cur_eff - pts.back();
                } else {
                    through.push_back(cur_eff);
                }
                std::vector<core::Vec2> ctrl;
                if (pv.spline_fit) {
                    if (pv.spline_tolerance > 0.0 && !start_dir && !end_dir) {
                        ctrl = core::spline::fit_within(through, pv.spline_degree,
                                                        static_cast<core::spline::FitParam>(pv.spline_knots),
                                                        pv.spline_tolerance);
                    }
                    if (ctrl.empty()) {
                        ctrl = core::spline::fit_or_fallback(
                            through, pv.spline_degree,
                            static_cast<core::spline::FitParam>(pv.spline_knots), start_dir, end_dir);
                    }
                } else {
                    ctrl = std::move(through);
                }
                std::vector<core::Vec2> curve;
                core::spline::tessellate(ctrl, static_cast<std::uint32_t>(pv.spline_degree), curve);
                for (std::size_t i = 0; i + 1 < curve.size(); ++i) {
                    seg.push_back(curve[i]);
                    seg.push_back(curve[i + 1]);
                }
            }
            break;
        case command::PreviewKind::Ellipse:
            if (!pts.empty()) {
                core::EllipseData e;
                e.center = pts[0];
                e.major = pv.major;
                e.ratio = pv.ratio;
                bool draw = true;
                if (pv.ellipse_stage == 0) {
                    // The other half-axis follows the cursor; axes swap past the major.
                    const double a = core::length(pv.major);
                    const double d = core::distance(cur_eff, pts[0]);
                    if (a <= 1e-9 || d <= 1e-9) {
                        draw = false;
                    } else if (d <= a) {
                        e.ratio = d / a;
                    } else {
                        const core::Vec2 mh = pv.major * (1.0 / a);
                        e.major = core::Vec2{-mh.y, mh.x} * d;
                        e.ratio = a / d;
                    }
                } else if (pv.ellipse_stage == 3) {
                    // Rotation: the first axis's circle seen turned about it by the cursor's
                    // angle from the axis, as the command will take it (under 89.4 degrees).
                    const core::Vec2 v = cur_eff - pts[0];
                    double deg = std::abs(std::fmod(
                        core::to_degrees(std::atan2(v.y, v.x) - std::atan2(pv.major.y, pv.major.x)), 180.0));
                    if (deg > 90.0) {
                        deg = 180.0 - deg;
                    }
                    draw = core::length(pv.major) > 1e-9 && deg < 89.4;
                    e.ratio = std::max(std::cos(core::to_radians(deg)), 1e-6);
                } else if (pv.ellipse_stage == 2) {
                    e.start = pv.ellipse_start;
                    e.end = core::ellipse::param_of(e, cur);
                    if (std::abs(e.end - e.start) < 1e-9) {
                        e.end = e.start + core::kTwoPi;
                    }
                }
                if (draw) {
                    std::vector<core::Vec2> ring;
                    core::ellipse::tessellate(e, core::length(e.major) / 2000.0, ring);
                    for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
                        seg.push_back(ring[i]);
                        seg.push_back(ring[i + 1]);
                    }
                    if (pv.ellipse_stage == 1) {
                        seg.push_back(pts[0]); // rubber line: the start angle being picked
                        seg.push_back(cur);
                    }
                }
            }
            break;
        case command::PreviewKind::Text: {
            // The line being typed, where it will stand: laid out as the text will be
            // (the stroke font's measure), with a caret where the next letter goes.
            if (pts.empty()) {
                break;
            }
            const std::string& typed = !sub_entry_.empty() ? sub_entry_ : typed_text_;
            const core::Vec2 second = pts.size() > 1 ? pts[1] : pts[0];
            const core::text::TextFrame f = core::text::frame_of(
                typed.empty() ? std::string_view("M") : std::string_view(typed), pv.text_justify, pts[0],
                second, pv.text_height, pv.text_rotation, pv.text_width_factor);
            const core::Vec2 along{std::cos(f.rotation), std::sin(f.rotation)};
            const core::Vec2 up{-along.y, along.x};
            double run = 0.0;
            if (!typed.empty()) {
                std::vector<core::Vec2> glyphs;
                core::text::append_text_segments(core::text::substitute_text(typed), f.origin, f.height,
                                                 f.rotation, core::text::Justify::Left, glyphs);
                core::text::apply_text_style(glyphs, f.origin, f.rotation, f.width_factor, 0.0);
                seg.insert(seg.end(), glyphs.begin(), glyphs.end());
                run = f.width();
            }
            const core::Vec2 caret = f.origin + along * run;
            seg.push_back(caret - up * (f.height * 0.15));
            seg.push_back(caret + up * (f.height * 1.15));
            break;
        }
        case command::PreviewKind::Xline: {
            // The construction line the click would make: through the cursor, or from
            // the first point; drawn far past the view either way (a ray one way only).
            constexpr double kFar = 1.0e6;
            core::Vec2 base = cur;
            core::Vec2 dir{1.0, 0.0};
            bool ray = false;
            switch (pv.xline_mode) {
            case 0:
                if (pts.empty()) {
                    break;
                }
                base = pts[0];
                dir = cur - pts[0];
                ray = pv.xline_ray;
                break;
            case 1:
                dir = {1.0, 0.0};
                break;
            case 2:
                dir = {0.0, 1.0};
                break;
            case 3:
                dir = {std::cos(pv.xline_angle), std::sin(pv.xline_angle)};
                break;
            case 4:
                if (pts.size() < 2) {
                    break;
                }
                base = pts[0];
                dir = core::normalized(pts[1] - pts[0]) + core::normalized(cur - pts[0]);
                seg.push_back(pts[0]);
                seg.push_back(cur);
                break;
            default:
                break;
            }
            if (core::length_squared(dir) > 1e-24) {
                dir = core::normalized(dir);
                seg.push_back(ray ? base : base - dir * kFar);
                seg.push_back(base + dir * kFar);
            }
            break;
        }
        case command::PreviewKind::Polygon:
            if (pv.polygon_edge && !pts.empty()) {
                // [Edge]: the polygon standing on the edge from the first end to the cursor.
                const std::vector<core::Vec2> v = core::polygon_on_edge(pts[0], cur_eff, pv.sides);
                for (std::size_t i = 0; i < v.size(); ++i) {
                    seg.push_back(v[i]);
                    seg.push_back(v[(i + 1) % v.size()]);
                }
                seg.push_back(pts[0]);
                seg.push_back(cur_eff);
            } else if (!pts.empty() && pv.sides >= 3) {
                // Built by the SAME rule the command commits with, so what is dragged
                // out is what lands: the cursor fixes one vertex when inscribed, or the
                // midpoint of one edge when circumscribed.
                const core::Vec2 c = pts[0];
                const core::Vec2 r = cur_eff - c;
                const std::vector<core::Vec2> v = core::polygon_vertices(
                    c, core::length(r), pv.sides, pv.inscribed, std::atan2(r.y, r.x));
                for (std::size_t i = 0; i < v.size(); ++i) {
                    seg.push_back(v[i]);
                    seg.push_back(v[(i + 1) % v.size()]);
                }
            }
            break;
        case command::PreviewKind::Arc: {
            // The arc the click would make, for the step in hand (ARC's methods), through
            // the same constructions the command commits with; Ctrl flips the direction
            // where AutoCAD's prompt says so.
            const bool ctrl = (QGuiApplication::keyboardModifiers() & Qt::ControlModifier) != 0;
            const core::Vec2 a = pts.empty() ? core::Vec2{} : pts[0];
            const core::Vec2 b = pts.size() > 1 ? pts[1] : core::Vec2{};
            const auto bearing = [](core::Vec2 from, core::Vec2 to) {
                return std::atan2(to.y - from.y, to.x - from.x);
            };
            const auto turn = [](double ang) {
                ang = std::fmod(ang, core::kTwoPi);
                return ang < 0.0 ? ang + core::kTwoPi : ang;
            };
            std::optional<core::ConstructedArc> arc;
            core::Vec2 band_from = a;
            switch (pv.arc_mode) {
            case 1:
                arc = core::arc_three_points(a, b, cur);
                break;
            case 2:
                arc = core::arc_start_center_end(a, b, cur, ctrl);
                band_from = b;
                break;
            case 3:
                arc = core::arc_start_center_angle(a, b, turn(bearing(b, cur) - bearing(b, a)), ctrl);
                band_from = b;
                break;
            case 4:
                arc = core::arc_start_center_length(a, b, core::distance(a, cur), ctrl);
                break;
            case 5:
                arc = core::arc_start_center_end(a, cur, b, ctrl);
                break;
            case 6:
                arc = core::arc_start_end_angle(a, b, turn(bearing(a, cur)), ctrl);
                break;
            case 7:
                arc = core::arc_start_end_direction(a, b, bearing(a, cur) + (ctrl ? core::kPi : 0.0));
                break;
            case 8:
                arc = core::arc_start_end_radius(a, b, core::distance(b, cur), ctrl);
                band_from = b;
                break;
            case 9:
                arc = core::arc_start_end_direction(a, cur, pv.arc_tangent + (ctrl ? core::kPi : 0.0));
                break;
            default:
                break;
            }
            if (arc) {
                append_arc(seg, *arc);
            } else if (pv.arc_mode == 1) {
                seg.push_back(a);
                seg.push_back(b);
            }
            if (pv.arc_mode != 9 && !pts.empty()) {
                seg.push_back(band_from);
                seg.push_back(cur);
            }
            break;
        }
        case command::PreviewKind::Move:
        case command::PreviewKind::Mirror:
            if (!pts.empty()) {
                ov.ghost_mode = (pv.kind == command::PreviewKind::Move) ? 1 : 2;
                ov.ghost_a = pts[0];
                ov.ghost_b = cur;
                seg.push_back(pts[0]);
                seg.push_back(cur);
            }
            break;
        case command::PreviewKind::Rotate:
            if (!pts.empty()) {
                // The band is built geometry-side (TransformPreviewCommand): every entity
                // kind, re-tessellated at this zoom, placed by the code the commit runs.
                // The angle is the cursor's bearing from the base point, less the
                // Reference angle; it is shown at the cursor.
                const double ang = std::atan2(cur.y - pts[0].y, cur.x - pts[0].x) - pv.ref_angle;
                pending_transform = core::TransformPreviewCommand{
                    core::TransformPreviewCommand::Kind::Rotate, pts[0], cur, ang, true};
                live_value_ = ang;
                live_kind_ = 2;
                seg.push_back(pts[0]);
                seg.push_back(cur);
            }
            break;
        case command::PreviewKind::Scale:
            if (!pts.empty()) {
                // AutoCAD's rule: the factor is the cursor's distance from the base point
                // in drawing units (over the Reference length once one is set) -- one
                // unit away is a factor of 1. Shown at the cursor; typing replaces it.
                const double d = core::distance(pts[0], cur);
                const double f = pv.ref_length > 0.0 ? d / pv.ref_length : d;
                pending_transform = core::TransformPreviewCommand{
                    core::TransformPreviewCommand::Kind::Scale, pts[0], cur, f, true};
                live_value_ = f;
                live_kind_ = 1;
                seg.push_back(pts[0]);
                seg.push_back(cur);
            }
            break;
        case command::PreviewKind::Dimension: {
            // Rubber-band the full dimension at the cursor placement (Part C). Def
            // points come from pts (two-point dims) or the resolved pending_dim
            // (object dims). Pure render-side: no store mutation, no op-log entry.
            core::DimData d;
            d.type = static_cast<core::DimType>(pv.dim_type);
            d.style = pv.dim_style;
            core::DimStyle style;
            {
                std::scoped_lock lock(pending_dim_mutex_);
                style = pdim_style_;
            }
            bool ok = false;
            const std::optional<core::Vec2> quadrant =
                pv.dim_has_quadrant ? std::optional<core::Vec2>(pv.dim_quadrant) : std::nullopt;
            if (pts.size() == 3 && d.type == core::DimType::Angular) {
                // DIMANGULAR by three points: the arc through the cursor, in the angle it
                // stands in (or the Quadrant's).
                d.a = pts[0];
                d.b = pts[1];
                d.line_pt = pts[2];
                core::place_angular_dim(d, cur, core::AngularFrom::Points, quadrant);
                ok = true;
            } else if (pts.size() >= 2) {
                d.a = pts[0];
                d.b = pts[1];
                d.line_pt = cur; // placement follows the cursor
                if (d.type == core::DimType::Linear) {
                    // Horizontal or vertical as the cursor goes round the points, unless
                    // the author fixed the angle.
                    core::orient_linear_dim(d, pv.dim_angle_fixed ? std::optional<double>(pv.dim_angle)
                                                                  : std::nullopt,
                                            false, pv.dim_axis);
                }
                ok = true;
            } else {
                std::scoped_lock lock(pending_dim_mutex_);
                if (pending_dim_valid_ && static_cast<int>(pdim_type_) == pv.dim_type) {
                    style = pdim_style_;
                    const auto t = static_cast<core::DimType>(pdim_type_);
                    if (t == core::DimType::Radius || t == core::DimType::Diameter) {
                        // Radius line follows the cursor: edge = centre + R*dir(cursor).
                        const double r = core::distance(pdim_a_, pdim_b_);
                        core::Vec2 dir = cur - pdim_a_;
                        dir = core::length_squared(dir) > 1e-12 ? core::normalized(dir)
                                                               : core::Vec2{1.0, 0.0};
                        d.a = pdim_a_;
                        d.b = pdim_a_ + dir * r;
                        d.line_pt = cur;
                    } else if (t == core::DimType::ArcLength) {
                        d.a = pdim_a_; // the arc is fixed; the dimension arc's radius
                        d.b = pdim_b_; // follows the cursor
                        d.aux = pdim_aux_;
                        d.line_pt = cur;
                    } else if (t == core::DimType::Jogged) {
                        const double r = core::distance(pdim_a_, pdim_b_);
                        core::Vec2 dir = cur - pdim_a_;
                        dir = core::length_squared(dir) > 1e-12 ? core::normalized(dir)
                                                               : core::Vec2{1.0, 0.0};
                        d.a = pdim_a_;
                        d.b = pdim_a_ + dir * r;
                        d.line_pt = pdim_a_ + dir * (r * 0.4); // a stand-in centre override
                        d.aux = 0.5;
                    } else if (t == core::DimType::Angular) {
                        // The arc through the cursor: two lines (aux 0), an arc (-1), a
                        // circle (-2), each by its own rule.
                        d.a = pdim_a_;
                        d.b = pdim_b_;
                        d.line_pt = pdim_line_pt_;
                        core::place_angular_dim(d, cur,
                                                pdim_aux_ == -1.0   ? core::AngularFrom::Arc
                                                : pdim_aux_ == -2.0 ? core::AngularFrom::Points
                                                                    : core::AngularFrom::Lines,
                                                quadrant);
                    } else { // Linear / Aligned: endpoints fixed, placement follows cursor
                        d.a = pdim_a_;
                        d.b = pdim_b_;
                        d.line_pt = cur;
                        if (t == core::DimType::Linear) {
                            // aux -1: a circle, its diameter turning with the dimension.
                            core::orient_linear_dim(d,
                                                    pv.dim_angle_fixed ? std::optional<double>(pv.dim_angle)
                                                                       : std::nullopt,
                                                    pdim_aux_ < 0.0, pv.dim_axis);
                        }
                    }
                    ok = true;
                }
            }
            if (ok) {
                dim_preview_segments(d, style, seg);
            }
            break;
        }
        case command::PreviewKind::Outline:
            if (pv.outline_anchor) {
                // Sized by the cursor about its anchor: the distance is the factor (shown at
                // the cursor, as SCALE's), or the corner gives X and Y.
                const core::Vec2 a = *pv.outline_anchor;
                if (pv.outline_rotate) {
                    const double ang = std::atan2(cur.y - a.y, cur.x - a.x);
                    const double c = std::cos(ang);
                    const double s = std::sin(ang);
                    for (const core::Vec2& q : pts) {
                        seg.push_back(a + core::Vec2{q.x * c - q.y * s, q.x * s + q.y * c});
                    }
                    seg.push_back(a);
                    seg.push_back(cur);
                    live_value_ = ang;
                    live_kind_ = 2;
                    break;
                }
                core::Vec2 f = cur - a;
                if (!pv.outline_corner) {
                    const double d = core::distance(a, cur);
                    const double s = pv.ref_length > 0.0 ? d / pv.ref_length : d;
                    f = {s, s};
                    live_value_ = s;
                    live_kind_ = 1;
                }
                for (std::size_t i = 0; i + 1 < pts.size(); i += 2) {
                    seg.push_back(a + core::Vec2{pts[i].x * f.x, pts[i].y * f.y});
                    seg.push_back(a + core::Vec2{pts[i + 1].x * f.x, pts[i + 1].y * f.y});
                }
                seg.push_back(a);
                seg.push_back(cur);
                break;
            }
            // An outline carried at the cursor (TABLE's grid, an image or a block at its
            // insertion point).
            for (std::size_t i = 0; i + 1 < pts.size(); i += 2) {
                seg.push_back(cur + pts[i]);
                seg.push_back(cur + pts[i + 1]);
            }
            break;
        case command::PreviewKind::None:
            break;
        }

        // Tracking: the acquired and the temporary points, the paths in hand, the tooltip.
        append_tracking(ov, cur);

        // On-canvas Dynamic Input value fields: anchored to the live geometry (drawn
        // by the renderer with the same camera as the rubber-band, so they never
        // drift). The shown value is the typed buffer if any, else the live value.
        if (dim) {
            const bool seg_like = command::dyn_segment_like(pv);
            const core::Vec2 a = command::dyn_grip_measured(pv) ? *pv.grip_anchor
                                 : pts.empty()                     ? core::Vec2{0, 0}
                                 : (pv.kind == command::PreviewKind::Polyline ? pts.back() : pts[0]);
            const core::Vec2 b = cur_eff;
            const auto unit = [](core::Vec2 v) -> core::Vec2 {
                const double l = core::length(v);
                return l > 1e-9 ? core::Vec2{v.x / l, v.y / l} : core::Vec2{0, 0};
            };
            const core::Vec2 rcenter = (a + b) * 0.5;
            const std::vector<command::DynField> fields = command::dyn_fields(pv, cur_eff, processor_->ucs());
            for (const command::DynField& f : fields) {
                render::DynLabel label;
                label.anchor = f.anchor;
                // Push the box OUTWARD so fields never overlap and sit just off the edge.
                if (pv.kind == command::PreviewKind::Rectangle) {
                    label.out = unit(f.anchor - rcenter);
                } else if (seg_like) {
                    label.out = !f.is_angle ? unit({-(b.y - a.y), b.x - a.x}) // Length: aside
                                            : unit(b - a);                    // Angle: ahead
                } else { // Circle radius: beside the radius line
                    label.out = unit({-(b.y - a.y), b.x - a.x});
                }
                const std::string& buf =
                    (f.slot >= 0 && f.slot < static_cast<int>(dyn_buf_.size())) ? dyn_buf_[static_cast<std::size_t>(f.slot)]
                                                : std::string{};
                label.text = buf.empty() ? dyn_format(f.value) : buf;
                label.focused = (f.slot == dyn_active_slot_);
                label.editing = !buf.empty();
                label.locked = dyn_parse(buf).has_value();
                if (f.is_angle && buf.empty()) label.text += "°";
                prepare_dyn_label(label, f.label);
                ov.dyn_labels.push_back(std::move(label));
            }
        }
    }

    // On-canvas command input: idle entry + autocomplete, OR the mid-command sub-prompt
    // cell (FILLET radius, CHAMFER distances, option keywords) -- one primitive, two
    // anchor strategies (screen-fixed entry vs at-cursor sub-prompt).
    if (form_open_) {
        sub_entry_.clear(); // the window has the input
    } else if (cmd_active_) {
        build_command_ui(ov.command_ui);
    } else if (sub_prompt_active()) {
        build_sub_prompt_ui(ov.command_ui); // buffer is cleared on Enter (per step)
    } else {
        sub_entry_.clear(); // command ended / entered a rubber-band: drop stale text
        if (dyn_capturing() && dynprompt_.load() != 0) {
            build_sub_prompt_ui(ov.command_ui);
        }
    }
    build_message_ui(ov.message_ui, ov.command_ui);
    // A dialog-driven ghost (Rotate/Scale dialogs) shows the selection transformed by
    // the typed value, through the same ghost path the commands' rubber bands use.
    if (dialog_ghost_mode_ != 0 && ov.ghost_mode == 0) {
        ov.ghost_mode = dialog_ghost_mode_;
        ov.ghost_a = dialog_ghost_a_;
        ov.ghost_param = dialog_ghost_param_;
    }
    // Publish as an immutable shared object; the render thread references it.
    auto published = std::make_shared<const render::RenderOverlay>(std::move(ov));
    {
        std::scoped_lock lock(overlay_mutex_);
        overlay_ = std::move(published);
    }
    // Stream the live-stretch delta only AFTER the overlay is handed off: the engine
    // publishes within a millisecond and the render thread then consumes, taking the
    // same overlay/grip locks -- submitting earlier made this thread wait on them.
    if (pending_stretch) {
        engine_.submit(core::StretchPreviewCommand{*pending_stretch, true});
    }
    // The live ROTATE / SCALE band, likewise after the hand-off: only on change, and an
    // explicit end once the step is over, so the ghost never outlives its prompt.
    if (pending_transform) {
        const core::TransformPreviewCommand& t = *pending_transform;
        const bool same = transform_preview_sent_ && last_transform_.kind == t.kind &&
                          core::length(last_transform_.base - t.base) <= 1e-12 &&
                          core::length(last_transform_.to - t.to) <= 1e-12 &&
                          std::abs(last_transform_.param - t.param) <= 1e-12;
        if (!same) {
            engine_.submit(t);
            last_transform_ = t;
            transform_preview_sent_ = true;
        }
    } else if (transform_preview_sent_) {
        last_transform_.active = false;
        engine_.submit(last_transform_);
        transform_preview_sent_ = false;
    }
    // FILLET / CHAMFER: what a second pick here would make -- over an object only, Shift
    // for a sharp corner.
    if (processor_ != nullptr && processor_->has_active_command() && processor_->preview().fillet_hover &&
        hovered_kind().has_value()) {
        const command::PreviewSpec& pv = processor_->preview();
        core::Vec2 at;
        double ap = 0.0;
        {
            std::scoped_lock lock(camera_mutex_);
            at = camera_.screen_to_world(core::Vec2{cursor_px_x_.load(std::memory_order_relaxed),
                                                    cursor_px_y_.load(std::memory_order_relaxed)});
            ap = pick_aperture(devicePixelRatio(), camera_.scale());
        }
        const bool sharp = (QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier) != 0;
        if (!fillet_preview_sent_ || core::length(at - last_fillet_at_) > 1e-12 || sharp != last_fillet_sharp_) {
            core::FilletPreviewCommand c;
            c.first = pv.fillet_first;
            c.at = at;
            c.radius = sharp ? 0.0 : pv.fillet_radius;
            c.pick_radius = ap;
            c.trim = pv.fillet_trim;
            c.chamfer = pv.fillet_chamfer;
            c.d1 = sharp ? 0.0 : pv.chamfer_d1;
            c.d2 = sharp ? 0.0 : pv.chamfer_d2;
            c.chamfer_angle = sharp ? -1.0 : pv.chamfer_angle;
            c.active = true;
            engine_.submit(c);
            last_fillet_at_ = at;
            last_fillet_sharp_ = sharp;
            fillet_preview_sent_ = true;
        }
    } else if (fillet_preview_sent_) {
        engine_.submit(core::FilletPreviewCommand{});
        fillet_preview_sent_ = false;
    }
    // TRIM / EXTEND: the part a pick here would trim away (or add) -- over an object only,
    // Shift for the other one.
    if (processor_ != nullptr && processor_->has_active_command() && processor_->preview().trim_hover &&
        hovered_kind().has_value()) {
        core::Vec2 at;
        double ap = 0.0;
        {
            std::scoped_lock lock(camera_mutex_);
            at = camera_.screen_to_world(core::Vec2{cursor_px_x_.load(std::memory_order_relaxed),
                                                    cursor_px_y_.load(std::memory_order_relaxed)});
            ap = pick_aperture(devicePixelRatio(), camera_.scale());
        }
        const bool shift = (QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier) != 0;
        const bool extend = processor_->preview().trim_extend != shift;
        if (!trim_preview_sent_ || core::length(at - last_trim_at_) > 1e-12 || extend != last_trim_extend_) {
            engine_.submit(core::TrimPreviewCommand{at, ap, extend, processor_->preview().trim_quick, true});
            last_trim_at_ = at;
            last_trim_extend_ = extend;
            trim_preview_sent_ = true;
        }
    } else if (trim_preview_sent_) {
        engine_.submit(core::TrimPreviewCommand{});
        trim_preview_sent_ = false;
    }
    // HATCH's pick preview ends with the pick prompt.
    if (hatch_preview_sent_ &&
        !(processor_ != nullptr && processor_->has_active_command() && processor_->preview().hatch_hover)) {
        engine_.submit(core::HatchPreviewCommand{});
        hatch_preview_sent_ = false;
    }
    // PASTECLIP: the clip follows the (snapped) cursor until it is placed, and goes when
    // the prompt does.
    if (processor_ != nullptr && processor_->has_active_command() && processor_->preview().paste_band) {
        core::Vec2 raw;
        {
            std::scoped_lock lock(camera_mutex_);
            raw = camera_.screen_to_world(core::Vec2{cursor_px_x_.load(std::memory_order_relaxed),
                                                     cursor_px_y_.load(std::memory_order_relaxed)});
        }
        std::optional<core::Vec2> snap;
        if (snap_has_.load(std::memory_order_relaxed)) {
            snap = core::Vec2{snap_x_.load(std::memory_order_relaxed), snap_y_.load(std::memory_order_relaxed)};
        }
        const core::Vec2 at = processor_->resolve_pick(raw, snap);
        if (!paste_preview_sent_ || core::length(at - last_paste_at_) > 1e-12) {
            engine_.submit(core::PastePreviewCommand{at, true});
            last_paste_at_ = at;
            paste_preview_sent_ = true;
        }
    } else if (paste_preview_sent_) {
        engine_.submit(core::PastePreviewCommand{{}, false});
        paste_preview_sent_ = false;
    }
}

// ---------------------------------------------------------------------------
// On-canvas Dynamic Input (the value fields drawn ON the geometry by the renderer)
// ---------------------------------------------------------------------------
bool ViewportWindow::dyn_dimensional() const {
    if (processor_ == nullptr) {
        return false;
    }
    const command::PreviewSpec& pv = processor_->preview();
    // A single scalar/keyword sub-step (e.g. RECTANGLE Dimensions length/width) uses the
    // at-cursor sub-prompt cell, not the on-geometry Length/Width drag fields.
    if (pv.scalar_prompt) {
        return false;
    }
    using command::PreviewKind;
    return command::dyn_segment_like(pv) || pv.kind == PreviewKind::Circle ||
           pv.kind == PreviewKind::Rectangle;
}

int ViewportWindow::dyn_field_count() const {
    if (processor_ == nullptr) {
        return 0;
    }
    using command::PreviewKind;
    if (command::dyn_grip_measured(processor_->preview())) {
        return static_cast<int>(command::dyn_fields(processor_->preview(), dyn_cursor_).size());
    }
    if (command::dyn_segment_like(processor_->preview())) {
        return 2;
    }
    switch (processor_->preview().kind) {
    case PreviewKind::Rectangle:
    case PreviewKind::Segment:
        return 2;
    case PreviewKind::Circle:
        return processor_->preview().circle_mode == 3 ? 0 : 1;
    default:
        return 0;
    }
}

std::optional<core::Vec2> ViewportWindow::grip_anchor_of(const core::GripInfo& grip, bool& radius) {
    std::scoped_lock lock(grips_mutex_);
    return command::grip_dyn_anchor(grips_cache_, grip.handle, grip.index, radius);
}

bool ViewportWindow::dyn_capturing() const {
    // DYNMODE without its dimensional input part: no length and angle fields.
    return dyn_enabled_ && (dyn_bits_.load() & 2) != 0 && processor_ != nullptr && processor_->has_active_command() &&
           dyn_dimensional();
}

bool ViewportWindow::dyn_typing() const {
    return dyn_capturing() && dyn_any_typed();
}

std::string ViewportWindow::dyn_value(int slot) const {
    if (slot < 0 || slot >= static_cast<int>(dyn_buf_.size())) {
        return {};
    }
    return dyn_buf_[static_cast<std::size_t>(slot)];
}

void ViewportWindow::set_dyn_enabled(bool on) {
    dyn_enabled_ = on;
    if (!on) {
        dyn_reset();
    }
    rebuild_overlay();
}

namespace {
double clock_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

void ViewportWindow::add_canvas_message(const std::string& line) {
    canvas_messages_.add(line, clock_seconds());
    canvas_message_tick();
}

std::vector<command::CanvasMessageLine> ViewportWindow::canvas_messages_shown() const {
    return dyn_enabled_ ? canvas_messages_.visible(clock_seconds(), command::clipromptlines(), command::cliprompttime())
                        : std::vector<command::CanvasMessageLine>{};
}

void ViewportWindow::canvas_message_tick() {
    rebuild_overlay();
    const double now = clock_seconds();
    const double next = canvas_messages_.next_change(now, command::cliprompttime());
    if (next < 0.0) {
        return; // nothing left to fade
    }
    if (canvas_message_timer_ == nullptr) {
        canvas_message_timer_ = new QTimer(this);
        canvas_message_timer_->setSingleShot(true);
        connect(canvas_message_timer_, &QTimer::timeout, this, [this] { canvas_message_tick(); });
    }
    canvas_message_timer_->start(std::max(10, static_cast<int>(std::ceil((next - now) * 1000.0))));
}

// The answers of commands, for the few seconds they matter: a small panel at the bottom
// of the drawing area, where AutoCAD floats its command line. It is not at the cursor, so
// it never covers what is being drawn; if the cursor comes into it, it moves to the top.
void ViewportWindow::build_message_ui(render::CanvasCommandUI& ui, render::CanvasCommandUI& entry) {
    if (!dyn_enabled_) {
        return; // the command line shows them
    }
    const auto lines = canvas_messages_.visible(clock_seconds(), command::clipromptlines(), command::cliprompttime());
    if (lines.empty()) {
        return;
    }
    ui.active = true;
    const double dpr = devicePixelRatio();
    const double h = 12.0 * dpr;
    const double padx = 10.0 * dpr;
    const double pady = 6.0 * dpr;
    const double row = h + 6.0 * dpr;
    const core::Vec2 extent = dyn_viewport_size();
    const double maxw = std::max(60.0 * dpr, extent.x * 0.8 - 2 * padx);
    std::vector<std::string> texts;
    double textw = 0.0;
    for (const auto& l : lines) {
        std::string t = fit_ui_text(shown(l.text).toStdString(), h, maxw);
        textw = std::max(textw, cmd_advance(t, h));
        texts.push_back(std::move(t));
    }
    const double bw = std::min(extent.x - 8 * dpr, textw + 2 * padx);
    const double bh = static_cast<double>(lines.size()) * row + 2 * pady - 6.0 * dpr;
    const double ax = std::max(4.0 * dpr, (extent.x - bw) / 2.0);
    double ay = std::max(4.0 * dpr, extent.y - bh - 16.0 * dpr);
    const double cx = cursor_px_x_.load(std::memory_order_relaxed);
    const double cy = cursor_px_y_.load(std::memory_order_relaxed);
    const double reach = 24.0 * dpr;
    if (cx > ax - reach && cx < ax + bw + reach && cy > ay - reach && cy < ay + bh + reach) {
        ay = 16.0 * dpr; // the cursor is down here: the top is free of it
    }
    double top = 0.0;
    float alpha = 0.0f;
    ui_quad(ui.shadow_fills, ax + 2 * dpr, ay + 2 * dpr, bw, bh);
    ui_quad(ui.box_fills, ax, ay, bw, bh);
    ui_outline(ui.lines, ax, ay, bw, bh);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        std::vector<render::CanvasGlyphVertex> run;
        append_glyphs(texts[i], ax + padx, ay + pady + h + top, h, run);
        for (auto& v : run) {
            v.coverage *= static_cast<float>(lines[i].opacity);
        }
        auto& dest = lines[i].error ? ui.error_glyphs : (lines[i].note ? ui.muted_glyphs : ui.glyph_fills);
        dest.insert(dest.end(), run.begin(), run.end());
        alpha = std::max(alpha, static_cast<float>(lines[i].opacity));
        top += row;
    }
    ui.alpha = alpha;
    entry.bounds.push_back({ax, ay});
    entry.bounds.push_back({ax + bw, ay + bh}); // dimension fields keep clear of it
}

bool ViewportWindow::dyn_commit() {
    if (processor_ == nullptr) {
        return false;
    }
    for (const std::string& value : dyn_buf_) {
        if (value.starts_with('_')) {
            const std::string keyword = value;
            dyn_reset();
            processor_->submit_line(keyword);
            return true;
        }
    }
    // A coordinate typed in a field (`x,y`, `d<a`, `#`, `@`) is pointer input: relative to the
    // point the rubber band starts from unless DYNPICOORDS is 1, as in AutoCAD.
    for (const std::string& typed : dyn_buf_) {
        if (const std::optional<std::string> pointer = command::dyn_pointer_input(typed, true)) {
            dyn_reset();
            processor_->submit_line(*pointer);
            return true;
        }
    }
    std::array<std::optional<double>, 4> typed{};
    for (std::size_t i = 0; i < dyn_buf_.size(); ++i) {
        typed[i] = dyn_parse(dyn_buf_[i]);
    }
    const command::PreviewSpec& pv = processor_->preview();
    const std::string line = command::dyn_grip_measured(pv)
                                 ? command::compose_grip_submit(pv, dyn_cursor_, typed, processor_->ucs())
                                 : command::compose_dyn_submit(pv, dyn_cursor_, typed[0], typed[1], processor_->ucs());
    if (line.empty()) {
        return false;
    }
    dyn_reset();
    processor_->submit_line(line);
    return true;
}

void ViewportWindow::dyn_end_step() {
    if (processor_ == nullptr) {
        return;
    }
    if (dyn_capturing()) {
        // Dimensional rubber-band: a typed value commits (keeps drawing); nothing typed
        // -> end the step (an empty submit ends LINE at a next-point prompt).
        if (!dyn_commit()) {
            processor_->submit_line("");
        }
    } else if (sub_prompt_active()) {
        // Value/keyword sub-prompt: submit the typed text, or the command's default when
        // empty (accept <0>, end the command, ...). Mirrors sub_prompt_handle_key's Enter.
        const std::string v = sub_entry_;
        sub_entry_.clear();
        processor_->submit_line(answer(processor_->current_prompt(), v));
        rebuild_overlay();
    } else {
        // Active command with no canvas input field -> end the current step.
        processor_->submit_line("");
    }
}

void ViewportWindow::dyn_test_type(const std::string& chars) {
    if (!dyn_capturing()) {
        return;
    }
    dyn_buf_[static_cast<std::size_t>(dyn_active_slot_)] += chars;
    rebuild_overlay();
}

void ViewportWindow::dyn_test_tab() {
    const int n = dyn_field_count();
    if (n > 1) {
        dyn_active_slot_ = (dyn_active_slot_ + 1) % n;
        rebuild_overlay();
    }
}

bool ViewportWindow::dyn_test_commit() {
    return dyn_commit();
}

// ---------------------------------------------------------------------------
// On-canvas command entry (idle): typed command + autocomplete, drawn on the canvas
// ---------------------------------------------------------------------------
void ViewportWindow::cmd_clear() noexcept {
    cmd_entry_.clear();
    cmd_suggestions_.clear();
    cmd_active_ = false;
    cmd_sel_ = 0;
}

void ViewportWindow::cmd_recompute() {
    cmd_suggestions_.clear();
    cmd_sel_ = 0;
    if (processor_ != nullptr && !cmd_entry_.empty()) {
        cmd_suggestions_ = processor_->registry().suggest(cmd_entry_);
    }
}

std::string ViewportWindow::cmd_font() {
    if (!cmd_font_name_.empty() || font_engine_ == nullptr) {
        return cmd_font_name_;
    }
    // A face is usable only if it really yields outlines: the font database lists faces
    // whose glyphs have none (on Windows the alphabetical list starts with "8514oem", a
    // raster font), and such a pick drew the command entry as an empty box.
    const auto usable = [this](const std::string& n) {
        if (n.empty() || !font_engine_->is_outline_font(n)) {
            return false;
        }
        std::vector<core::Vec2> tris;
        font_engine_->glyph_fills(n, "A", {0.0, 0.0}, 1.0, 0.0, tris);
        return !tris.empty();
    };
    // The platform's own UI font first (Segoe UI on Windows, the desktop sans on Linux),
    // so the on-canvas entry looks like the rest of the interface; the first usable face
    // in the database only as the fallback.
    const std::string ui_font = QFontInfo(QGuiApplication::font()).family().toStdString();
    if (usable(ui_font)) {
        cmd_font_name_ = ui_font;
        return cmd_font_name_;
    }
    for (const std::string& n : font_engine_->available()) {
        if (usable(n)) {
            cmd_font_name_ = n;
            break;
        }
    }
    return cmd_font_name_;
}

void ViewportWindow::append_glyphs(const std::string& text, double ox, double baseline_y, double h,
                                   std::vector<render::CanvasGlyphVertex>& out) {
    if (text.empty()) return;
    const std::string face = cmd_font();
    const std::string key = face + '\x1f' + std::to_string(h) + '\x1f' + text;
    auto it = glyph_run_cache_.find(key);
    if (it == glyph_run_cache_.end()) {
        if (glyph_run_cache_.size() > 256) glyph_run_cache_.clear();
        QFont font(QString::fromStdString(face));
        font.setPixelSize(std::max(1, static_cast<int>(std::lround(h * 1.4))));
        const QFontMetricsF metrics(font);
        const double scale = h / std::max(1.0, metrics.capHeight());
        const QString value = QString::fromStdString(text);
        const double left = std::min(0.0, metrics.boundingRect(value).left() * scale);
        const int baseline = static_cast<int>(std::ceil(metrics.ascent() * scale)) + 2;
        QImage coverage(static_cast<int>(std::ceil(metrics.horizontalAdvance(value) * scale - left)) + 6,
                        baseline + static_cast<int>(std::ceil(metrics.descent() * scale)) + 3,
                        QImage::Format_ARGB32_Premultiplied);
        coverage.fill(Qt::transparent);
        QPainter painter(&coverage);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.scale(scale, scale);
        painter.drawText(QPointF((2.0 - left) / scale, baseline / scale), value);
        painter.end();
        std::vector<render::CanvasGlyphVertex> tris;
        // Merge adjacent pixels with the same coverage into a span. The resulting
        // geometry is cached and drawn in one batch per text colour, including edge
        // antialiasing even on a non-multisampled viewport (software GL included).
        for (int y = 0; y < coverage.height(); ++y) {
            const auto* row = reinterpret_cast<const QRgb*>(coverage.constScanLine(y));
            for (int x = 0; x < coverage.width();) {
                const int alpha = qAlpha(row[x]);
                const int begin = x++;
                while (x < coverage.width() && qAlpha(row[x]) == alpha) ++x;
                if (alpha == 0) continue;
                const double x0 = begin - 2.0 + left, x1 = x - 2.0 + left;
                const double y0 = y - baseline, y1 = y0 + 1.0;
                const float a = static_cast<float>(alpha) / 255.0f;
                for (const core::Vec2 v : {core::Vec2{x0,y0}, {x1,y0}, {x1,y1}, {x0,y0}, {x1,y1}, {x0,y1}}) {
                    tris.push_back({v, a});
                }
            }
        }
        it = glyph_run_cache_.emplace(key, std::move(tris)).first;
    }
    out.reserve(out.size() + it->second.size());
    // Keep rasterized glyphs on physical pixels so movement cannot soften the text.
    const double x = std::round(ox), y = std::round(baseline_y);
    for (const auto& v : it->second) {
        out.push_back({{x + v.position.x, y + v.position.y}, v.coverage});
    }
}

double ViewportWindow::cmd_advance(const std::string& text, double h) {
    const std::string face = cmd_font();
    const std::string key = face + '\x1f' + std::to_string(h) + '\x1f' + text;
    auto it = advance_cache_.find(key);
    if (it == advance_cache_.end()) {
        if (advance_cache_.size() > 512) advance_cache_.clear();
        QFont font(QString::fromStdString(face));
        font.setPixelSize(std::max(1, static_cast<int>(std::lround(h * 1.4))));
        const QFontMetricsF metrics(font);
        const double width = metrics.horizontalAdvance(QString::fromStdString(text)) * h /
                             std::max(1.0, metrics.capHeight());
        it = advance_cache_.emplace(key, width).first;
    }
    return it->second;
}

std::string ViewportWindow::fit_ui_text(const std::string& text, double h, double max_width, bool keep_end) {
    if (cmd_advance(text, h) <= max_width) return text;
    QString fitted = QString::fromStdString(text);
    while (!fitted.isEmpty()) {
        if (keep_end) fitted.remove(0, 1); else fitted.chop(1);
        const std::string result = (keep_end ? QStringLiteral("…") + fitted : fitted + QStringLiteral("…")).toStdString();
        if (cmd_advance(result, h) <= max_width) return result;
    }
    return {};
}

core::Vec2 ViewportWindow::dyn_viewport_size() const {
    const double dpr = devicePixelRatio();
    double x = 0.0, top = 0.0, w = 0.0, h = 0.0;
    std::scoped_lock lock(camera_mutex_);
    active_tile_rect(static_cast<int>(width() * dpr), static_cast<int>(height() * dpr), x, top, w, h);
    return {w, h};
}

void ViewportWindow::prepare_dyn_label(render::DynLabel& label, const std::string& caption) {
    const double dpr = devicePixelRatio();
    const double h = 12.0 * dpr;
    const double ch = 9.0 * dpr;
    const std::string name = shown(caption).toUpper().toStdString();
    label.caption_width = cmd_advance(name, ch);
    const double available = std::max(24.0 * dpr, std::min(320.0 * dpr,
        dyn_viewport_size().x - label.caption_width - 64.0 * dpr));
    const std::string value = fit_ui_text(label.text, h, available, label.editing);
    label.value_width = cmd_advance(value, h);
    append_glyphs(value, 0, 0, h, label.value_glyphs);
    append_glyphs(name, 0, 0, ch, label.caption_glyphs);
}

bool ViewportWindow::cmd_entry_handle_key(int key, const QString& text) {
    if (processor_ == nullptr) {
        return false;
    }
    const int n = static_cast<int>(cmd_suggestions_.size());
    switch (key) {
    case Qt::Key_Escape:
        if (cmd_active_) {
            cmd_clear();
            rebuild_overlay();
            return true;
        }
        return false;
    case Qt::Key_Space:
    case Qt::Key_Return:
    case Qt::Key_Enter: {
        if (!cmd_active_) {
            sync_selection_to_processor();
            processor_->submit_line("");
            return true;
        }
        std::string run = cmd_entry_;
        if (!processor_->registry().contains(cmd_entry_) && n > 0) {
            run = cmd_suggestions_[static_cast<std::size_t>(std::clamp(cmd_sel_, 0, n - 1))].alias;
        }
        cmd_clear();
        rebuild_overlay();
        if (!run.empty()) {
            processor_->submit_line(run);
        }
        return true;
    }
    case Qt::Key_Backspace:
        if (!cmd_active_) {
            return false;
        }
        if (!cmd_entry_.empty()) {
            cmd_entry_.pop_back();
        }
        if (cmd_entry_.empty()) {
            cmd_clear();
        } else {
            cmd_recompute();
        }
        rebuild_overlay();
        return true;
    case Qt::Key_Down:
    case Qt::Key_Tab:
        if (cmd_active_ && n > 0) {
            cmd_sel_ = (cmd_sel_ + 1) % n;
            rebuild_overlay();
            return true;
        }
        return false;
    case Qt::Key_Up:
    case Qt::Key_Backtab:
        if (cmd_active_ && n > 0) {
            cmd_sel_ = (cmd_sel_ - 1 + n) % n;
            rebuild_overlay();
            return true;
        }
        return false;
    default:
        break;
    }
    if (!text.isEmpty()) {
        const QChar c = text.at(0);
        if (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_') || c == QLatin1Char('.')) {
            if (!cmd_active_) {
                cmd_active_ = true;
                cmd_anchor_px_ = {cursor_px_x_.load(std::memory_order_relaxed),
                                  cursor_px_y_.load(std::memory_order_relaxed)};
            }
            cmd_entry_ += c.toLatin1();
            cmd_recompute();
            rebuild_overlay();
            return true;
        }
    }
    return false;
}

void ViewportWindow::build_command_ui(render::CanvasCommandUI& ui) {
    ui.active = true;
    const double dpr = devicePixelRatio();
    const double h = 12.0 * dpr;        // input glyph cap height
    const double rh = 11.0 * dpr;       // dropdown glyph cap height
    const double padx = 8.0 * dpr;
    const double pady = 5.0 * dpr;
    const double inrow = h + 2.0 * pady;
    const double droprow = rh + 2.0 * pady;
    const std::string face = cmd_font();
    const auto adv = [&](const std::string& s, double gh) {
        return (font_engine_ != nullptr && !face.empty())
                   ? cmd_advance(s, gh)
                   : static_cast<double>(s.size()) * gh * 0.55; // fallback width estimate
    };
    const auto quad = [](std::vector<core::Vec2>& v, double x, double y, double w, double hh) {
        ui_quad(v, x, y, w, hh);
    };
    const auto outline = [](std::vector<core::Vec2>& v, double x, double y, double w, double hh) {
        ui_outline(v, x, y, w, hh);
    };

    // Clamp the panel so it stays on-screen (anchored where it first appeared).
    const core::Vec2 extent = dyn_viewport_size();
    const double vw = extent.x;
    const double vh = extent.y;

    // Input box.
    const std::string entry = fit_ui_text(cmd_entry_, h, std::max(0.0, vw - 40.0*dpr), true);
    const double tw = adv(entry, h);
    double bw = std::max(tw + 2.0 * padx, 150.0 * dpr);
    const int rows = std::min({static_cast<int>(cmd_suggestions_.size()), 9,
        std::max(0, static_cast<int>((vh - inrow - 12*dpr) / droprow))});
    const int first = std::clamp(cmd_sel_ - rows + 1, 0,
        std::max(0, static_cast<int>(cmd_suggestions_.size()) - rows));
    for (int i = 0; i < rows; ++i) {
        const std::string s = cmd_suggestions_[static_cast<std::size_t>(first + i)].alias + "    " +
                              cmd_suggestions_[static_cast<std::size_t>(first + i)].name;
        bw = std::max(bw, adv(s, rh) + 2.0 * padx);
    }
    bw = std::min(bw, std::max(1.0, vw-8*dpr));
    const double total = inrow + static_cast<double>(rows)*droprow;
    const double ax = std::clamp(cmd_anchor_px_.x+18*dpr, 4*dpr, std::max(4*dpr,vw-bw-4*dpr));
    const double ay = std::clamp(cmd_anchor_px_.y+18*dpr, 4*dpr, std::max(4*dpr,vh-total-4*dpr));
    ui.bounds = {{ax,ay},{ax+bw,ay+total}};
    quad(ui.shadow_fills, ax+2*dpr, ay+2*dpr, bw, total);
    quad(ui.box_fills, ax, ay, bw, inrow);
    append_glyphs(entry, ax + padx, ay + pady + h, h, ui.glyph_fills);
    const double cx = ax + padx + tw + 1.0 * dpr; // caret
    ui.lines.push_back({cx, ay + pady});
    ui.lines.push_back({cx, ay + pady + h});
    outline(ui.lines, ax, ay, bw, inrow);

    // Autocomplete dropdown.
    for (int i = 0; i < rows; ++i) {
        const double ry = ay + inrow + static_cast<double>(i) * droprow;
        quad(ui.box_fills, ax, ry, bw, droprow);
        if (first + i == cmd_sel_) {
            quad(ui.hi_fills, ax, ry, bw, droprow);
        }
        const std::string s = cmd_suggestions_[static_cast<std::size_t>(first + i)].alias + "    " +
                              cmd_suggestions_[static_cast<std::size_t>(first + i)].name;
        append_glyphs(fit_ui_text(s, rh, bw-2*padx), ax + padx, ry + pady + rh, rh, ui.glyph_fills);
    }
    if (rows > 0) {
        outline(ui.lines, ax, ay + inrow, bw, static_cast<double>(rows) * droprow);
    }
}

// ---------------------------------------------------------------------------
// On-canvas mid-command sub-prompt (FILLET radius, CHAMFER distances, options)
// ---------------------------------------------------------------------------
bool ViewportWindow::sub_prompt_active() const {
    // A command is running but not in a dimensional rubber-band (those use the value
    // fields). This step's input surface is the at-cursor prompt cell.
    return dyn_enabled_ && processor_ != nullptr && processor_->has_active_command() &&
           !(dyn_dimensional() && (dyn_bits_.load() & 2) != 0);
}

core::Vec2 ViewportWindow::cursor_world_now() {
    core::Vec2 raw;
    {
        std::scoped_lock lock(camera_mutex_);
        raw = camera_.screen_to_world(core::Vec2{cursor_px_x_.load(std::memory_order_relaxed),
                                                 cursor_px_y_.load(std::memory_order_relaxed)});
    }
    std::optional<core::Vec2> snap;
    if (snap_has_.load(std::memory_order_relaxed)) {
        snap = core::Vec2{snap_x_.load(std::memory_order_relaxed), snap_y_.load(std::memory_order_relaxed)};
    }
    return processor_ != nullptr ? processor_->resolve_pick(raw, snap) : raw;
}

bool ViewportWindow::sub_prompt_handle_key(int key, const QString& text) {
    if (!sub_prompt_active()) {
        return false;
    }
    switch (key) {
    case Qt::Key_Escape:
        return false; // the caller cancels the command
    case Qt::Key_Return:
    case Qt::Key_Enter: {
        std::string v = sub_entry_;
        sub_entry_.clear();
        sync_selection_to_processor();
        // A coordinate typed for a next point (a rubber band from the point before): pointer
        // input takes it relative unless DYNPICOORDS is 1; `#` absolute, `@` relative.
        const command::PreviewSpec& pv = processor_->preview();
        const bool next = pv.kind != command::PreviewKind::None && !pv.points.empty();
        if (const std::optional<std::string> pointer = command::dyn_pointer_input(v, next)) {
            v = *pointer;
        }
        processor_->submit_line(answer(processor_->current_prompt(), v)); // empty -> the command's default (accept <0>, end LINE, ...)
        rebuild_overlay();
        return true;
    }
    case Qt::Key_Tab:
        // Pointer input: Tab keeps the X typed (or the cursor's) and goes on to Y.
        if ((dyn_bits_.load() & 1) != 0 && !processor_->wants_free_text() &&
            command::prompt_asks_point(processor_->current_prompt()) && sub_entry_.find(',') == std::string::npos) {
            if (sub_entry_.empty()) {
                sub_entry_ = core::units::format_length(cursor_world_now().x, processor_->units());
            }
            sub_entry_ += ',';
            rebuild_overlay();
            return true;
        }
        return false;
    case Qt::Key_Backspace:
        if (sub_entry_.empty()) {
            return false;
        }
        {
            QString entry = QString::fromUtf8(sub_entry_.data(), static_cast<qsizetype>(sub_entry_.size()));
            QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, entry);
            boundary.toEnd();
            const auto start = boundary.toPreviousBoundary();
            entry.truncate(std::max(qsizetype{0}, start));
            sub_entry_ = entry.toUtf8().toStdString();
        }
        rebuild_overlay();
        return true;
    default:
        break;
    }
    if (!text.isEmpty() && processor_->wants_free_text()) {
        if (text.at(0).isPrint()) {
            sub_entry_ += text.toUtf8().toStdString();
            rebuild_overlay();
            return true;
        }
        return false;
    }
    if (!text.isEmpty()) {
        const QChar c = text.at(0);
        if (c.isLetterOrNumber() || c == QLatin1Char('.') || c == QLatin1Char('-') ||
            c == QLatin1Char(',') || c == QLatin1Char('@') || c == QLatin1Char('<') ||
            c == QLatin1Char('/') || c == QLatin1Char('#') || c == QLatin1Char('_')) {
            sub_entry_ += c.toLatin1();
            rebuild_overlay();
            return true;
        }
    }
    return false;
}

void ViewportWindow::build_sub_prompt_ui(render::CanvasCommandUI& ui) {
    ui.active = true;
    const double dpr = devicePixelRatio();
    const double h = 12.0 * dpr;
    const double padx = 8.0 * dpr;
    const double pady = 5.0 * dpr;
    const double row = h + 2.0 * pady;
    const std::string face = cmd_font();
    const auto adv = [&](const std::string& s) {
        return (font_engine_ != nullptr && !face.empty())
                   ? cmd_advance(s, h)
                   : static_cast<double>(s.size()) * h * 0.55;
    };
    const std::string prompt = processor_ != nullptr ? processor_->current_prompt() : std::string{};
    std::string label = dynprompt_.load() != 0 ? shown(prompt).toStdString() : std::string{}; // DYNPROMPT 0: no prompt
    // The tip shows the whole prompt, on up to three lines (as AutoCAD's does). Only a prompt
    // that does not fit even so gives its long keyword lists to the Down-arrow menu: "[↓]".
    constexpr std::size_t kPromptLines = 3;
    const double maxw = std::max(1.0, std::min(440*dpr, dyn_viewport_size().x-8*dpr));
    render::WrappedPrompt wrapped = render::wrap_prompt(label, maxw-2*padx, kPromptLines, adv);
    if (wrapped.cut) {
        for (std::size_t begin = label.find('['); begin != std::string::npos; begin = label.find('[', begin + 1)) {
            const auto end = label.find(']', begin);
            if (end == std::string::npos) {
                break;
            }
            if (end - begin > 18) {
                label.replace(begin, end - begin + 1, "[↓]");
            }
        }
        wrapped = render::wrap_prompt(label, maxw-2*padx, kPromptLines, adv);
    }
    // The field: what has been typed, else the live value of a ROTATE / SCALE band (the
    // angle or the factor the cursor stands for, in the drawing's units -- AutoCAD's
    // Dynamic Input shows it the same way, and typing replaces it), else pointer input's:
    // the cursor's coordinates where a point is asked, or, for a next point, how far it is
    // from the point before (polar, or Cartesian with DYNPIFORMAT 1).
    std::string value = sub_entry_;
    if (value.empty() && live_kind_ != 0 && processor_ != nullptr) {
        const core::DrawingUnits u = processor_->units();
        value = live_kind_ == 1 ? core::units::format_length(live_value_, u)
                                : core::units::format_angle(live_value_, u);
    } else if (value.empty() && processor_ != nullptr && (dyn_bits_.load() & 1) != 0 &&
               !processor_->wants_free_text() && command::prompt_asks_point(prompt)) {
        const core::DrawingUnits u = processor_->units();
        const core::Vec2 at = cursor_world_now();
        const command::PreviewSpec& pv = processor_->preview();
        if (pv.kind != command::PreviewKind::None && !pv.points.empty()) {
            const core::Vec2 from = pv.kind == command::PreviewKind::Polyline ? pv.points.back() : pv.points[0];
            const core::Vec2 d = processor_->ucs().turn_to_ucs(at - from);
            value = dynpiformat_.load() == 1
                        ? core::units::format_length(d.x, u) + "," + core::units::format_length(d.y, u)
                        : core::units::format_length(core::length(d), u) + "<" +
                              core::units::format_angle(std::atan2(d.y, d.x), u);
        } else {
            const core::Vec2 there = processor_->ucs().to_ucs(at);
            value = core::units::format_length(there.x, u) + "," + core::units::format_length(there.y, u);
        }
    }
    const bool dimensions = dyn_capturing();
    const core::Vec2 extent = dyn_viewport_size();
    const double scrw = extent.x;
    const double scrh = extent.y;
    const bool has_options = prompt.find('[') != std::string::npos;
    std::string hint;
    if (dimensions) {
        hint = dyn_field_count() > 1 ? Text::tr("Tab  switch field   ·   Enter  accept").toStdString() : Text::tr("Enter  accept").toStdString();
        if (has_options) hint += "   ·   " + Text::tr("↓  options").toStdString();
    } else if (has_options) {
        hint = Text::tr("↓  options").toStdString();
    }
    const double hh = 9*dpr;
    const std::string help = fit_ui_text(hint, hh, maxw-2*padx);
    const double line_step = h + 5*dpr;
    const bool show_prompt = !wrapped.lines.empty();
    const double prompt_height = show_prompt ? 2*pady + h + line_step*static_cast<double>(wrapped.lines.size()-1) : 0.0;
    double prompt_width = 0.0;
    for (const std::string& l : wrapped.lines) {
        prompt_width = std::max(prompt_width, adv(l));
    }
    const double help_height = help.empty() ? 0.0 : 19*dpr;
    const double value_height = dimensions ? 0.0 : row+2*dpr;
    const std::string entry = fit_ui_text(value.empty() ? Text::tr("Type a value").toStdString() : value, h, maxw-2*padx-8*dpr, true);
    const double bw = std::min(maxw, std::max({160*dpr, prompt_width+2*padx,
        dimensions ? 0.0 : adv(entry)+2*padx+8*dpr, cmd_advance(help,hh)+2*padx}));
    const double bh = prompt_height + value_height + help_height;
    // Beside the cursor, never over it: below and to the right, or above it near the bottom edge.
    const render::TipPlacement tip = render::place_tip(
        {cursor_px_x_.load(std::memory_order_relaxed), cursor_px_y_.load(std::memory_order_relaxed)}, {bw, bh},
        {scrw, scrh}, 18*dpr, (dimensions ? 38 : 18)*dpr, 4*dpr);
    const double ax = tip.x;
    const double ay = tip.y;
    ui.bounds = {{ax,ay},{ax+bw,ay+bh}};
    ui_quad(ui.shadow_fills,ax+2*dpr,ay+2*dpr,bw,bh);
    ui_quad(ui.box_fills,ax,ay,bw,bh);
    ui_outline(ui.lines,ax,ay,bw,bh);
    for (std::size_t i = 0; i < wrapped.lines.size(); ++i) {
        append_glyphs(wrapped.lines[i], ax+padx, ay+pady+h+line_step*static_cast<double>(i), h, ui.glyph_fills);
    }
    if (!dimensions) {
        const double vy=ay+prompt_height;
        ui_outline(ui.accent_lines,ax,vy,bw,value_height);
        append_glyphs(entry,ax+padx,vy+pady+h,h,value.empty() ? ui.muted_glyphs : ui.glyph_fills);
        if (!sub_entry_.empty()) {
            const double cx=ax+padx+adv(entry)+2*dpr;
            ui.accent_lines.insert(ui.accent_lines.end(),{{cx,vy+pady},{cx,vy+pady+h}});
        }
    }
    if (!help.empty()) append_glyphs(help,ax+padx,ay+prompt_height+value_height+13*dpr,hh,ui.muted_glyphs);
}

// On-canvas Dynamic Input keystroke routing. Returns true if the key was consumed by a
// canvas field. Called from MainWindow's app-wide event filter (so dimension keystrokes
// reach the fields even though the command line holds focus) AND from keyPressEvent.
bool ViewportWindow::dyn_handle_key(int key, const QString& text) {
    if (!dyn_capturing()) {
        return false;
    }
    const bool global_keyword = std::any_of(dyn_buf_.begin(), dyn_buf_.end(),
                                            [](const auto& value) { return value.starts_with('_'); });
    if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
        if (global_keyword) return true;
        const int n = dyn_field_count();
        if (n <= 1) {
            return false;
        }
        dyn_active_slot_ = (dyn_active_slot_ + (key == Qt::Key_Tab ? 1 : n - 1)) % n;
        rebuild_overlay();
        return true;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        return dyn_commit(); // false if nothing typed -> Enter still ends the command
    }
    if (key == Qt::Key_Backspace) {
        std::string& b = dyn_buf_[static_cast<std::size_t>(dyn_active_slot_)];
        if (b.empty()) {
            return false;
        }
        b.pop_back();
        rebuild_overlay();
        return true;
    }
    if (key == Qt::Key_Escape || text.isEmpty()) {
        return false; // Esc -> cancel handled by the caller
    }
    const QChar c = text.at(0);
    if (c == QLatin1Char('_') || (global_keyword && c.unicode() < 128 && c.isLetterOrNumber())) {
        if (!global_keyword) dyn_reset();
        dyn_buf_[static_cast<std::size_t>(dyn_active_slot_)] += c.toLatin1();
        rebuild_overlay();
        return true;
    }
    if (c.isDigit() || c == QLatin1Char('.') || c == QLatin1Char('-') || c == QLatin1Char(',') ||
        c == QLatin1Char('@') || c == QLatin1Char('<') || c == QLatin1Char('#')) {
        dyn_buf_[static_cast<std::size_t>(dyn_active_slot_)] += c.toLatin1();
        rebuild_overlay();
        return true;
    }
    if (c.isLetter()) {
        // An option keyword (e.g. Area/Dimensions/Rotation, Close/Undo) -> the pipeline.
        processor_->submit_line(answer(processor_->current_prompt(), QString(c.toUpper()).toStdString()));
        dyn_reset();
        return true;
    }
    return false;
}

void ViewportWindow::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Control) {
        rebuild_overlay(); // an ARC band flips back when Ctrl is let go
    }
    QWindow::keyReleaseEvent(event);
}

bool ViewportWindow::cycle_lasso_mode() {
    if (!lasso_active_) return false;
    lasso_mode_ = lasso_mode_ % 3 + 1;
    rebuild_overlay();
    return true;
}

void ViewportWindow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Control) {
        rebuild_overlay(); // "hold Ctrl to switch direction": the ARC band flips at once
    }
    if (processor_ == nullptr) {
        QWindow::keyPressEvent(event);
        return;
    }
    if (dyn_handle_key(event->key(), event->text())) {
        return; // consumed by an on-canvas Dynamic Input field
    }
    if (event->key() == Qt::Key_Down && event->modifiers() == Qt::NoModifier && processor_->has_active_command() &&
        !cmd_active_ && show_prompt_options()) {
        return; // Dynamic Input's down arrow: the prompt's options at the cursor
    }
    if (event->key() == Qt::Key_Escape) {
        if (plot_picking_) {
            cancel_plot_window_pick(); // re-opens the plot dialog (ok=false)
            return;
        }
        if (box_pending_ || lasso_active_ || selecting_) {
            box_pending_ = false;
            lasso_active_ = false;
            selecting_ = false;
            lasso_world_.clear();
            submit_selection_preview(true);
            rebuild_overlay();
            return;
        }
        handle_escape();
        return;
    }
    if (event->key() == Qt::Key_Space && event->modifiers() == Qt::NoModifier && cycle_lasso_mode()) {
        return;
    }
    const bool ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
    const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (ctrl && event->key() == Qt::Key_A && !shift && !processor_->has_active_command()) {
        engine_.submit(core::SelectAllCommand{});
        rebuild_overlay();
        return;
    }
    if (ctrl && event->key() == Qt::Key_W) {
        selectioncycling_ = selectioncycling_ == 0 ? 2 : 0; // the Ctrl+W toggle
        processor_->echo(selectioncycling_ != 0 ? "<Selection cycling on>" : "<Selection cycling off>");
        return;
    }
    if (ctrl && (event->key() == Qt::Key_H || (shift && event->key() == Qt::Key_A))) {
        // Ctrl+H (Ctrl+Shift+A): group selection on / off (PICKSTYLE's bit 1).
        const int cur = pickstyle();
        const int next = (cur & 1) != 0 ? cur & ~1 : cur | 1;
        processor_->start_macro("PICKSTYLE", {std::to_string(next)});
        processor_->echo((next & 1) != 0 ? "<Group on>" : "<Group off>");
        return;
    }
    QWindow::keyPressEvent(event);
}

bool ViewportWindow::show_prompt_options() {
    // The options in the prompt's brackets, `[Close/Undo]`; each one's keyword is its
    // capital letters and digits (Close: C, eXit: X, 3P: 3P), as the command reads it.
    const std::string p = processor_->current_prompt();
    const std::size_t lb = p.find('[');
    const std::size_t rb = lb == std::string::npos ? std::string::npos : p.find(']', lb);
    if (rb == std::string::npos || rb == lb + 1) {
        return false;
    }
    const std::string inside = p.substr(lb + 1, rb - lb - 1);
    const QStringList labels = prompt_options(shown(p));
    const bool translated = labels.size() == prompt_options(QString::fromStdString(p)).size();
    qsizetype index = 0;
    QMenu menu;
    std::vector<std::pair<QAction*, std::string>> keys;
    std::size_t from = 0;
    while (from <= inside.size()) {
        const std::size_t slash = inside.find('/', from);
        const std::string option = inside.substr(from, slash == std::string::npos ? std::string::npos : slash - from);
        std::string key;
        for (const char c : option) {
            if (std::isupper(static_cast<unsigned char>(c)) != 0 || std::isdigit(static_cast<unsigned char>(c)) != 0) {
                key += c;
            }
        }
        if (key.empty()) {
            key = option; // "?" and the like
        }
        if (!option.empty()) {
            keys.emplace_back(menu.addAction(translated ? labels[index] : QString::fromStdString(option)), key);
        }
        ++index;
        if (slash == std::string::npos) {
            break;
        }
        from = slash + 1;
    }
    if (keys.empty()) {
        return false;
    }
    QAction* chosen = menu.exec(QCursor::pos());
    for (const auto& [action, key] : keys) {
        if (action == chosen) {
            processor_->submit_line(key);
            rebuild_overlay();
            break;
        }
    }
    return true;
}

core::Vec2 ViewportWindow::world_to_widget(core::Vec2 world) {
    core::Vec2 px;
    {
        std::scoped_lock lock(camera_mutex_);
        px = camera_.world_to_screen(world);
        double ax = 0.0;
        double atop = 0.0;
        double aw = 0.0;
        double ah = 0.0;
        active_tile_rect(fb_width_.load(std::memory_order_relaxed), fb_height_.load(std::memory_order_relaxed),
                         ax, atop, aw, ah);
        px.x += ax; // VPORTS: the active tile's origin
        px.y += atop;
    }
    const double dpr = devicePixelRatio();
    return {px.x / dpr, px.y / dpr};
}

void ViewportWindow::sync_selection_to_processor() {
    // The processor's selection count is a cache the host refreshes on a timer. Before an
    // Enter or right-click that a command will judge by "is anything selected?", hand it
    // the count this viewport has ALREADY been published, so a drag-then-Enter is judged
    // on the selection it just made rather than on a 100 ms-old copy.
    if (processor_ != nullptr) {
        processor_->set_selection_count(selection_count_.load(std::memory_order_relaxed));
    }
}

void ViewportWindow::handle_escape() {
    if (processor_ == nullptr) {
        return;
    }
    if (dragging_grip_) {
        // Cancel the grip drag: the entity is left unchanged (no commit).
        dragging_grip_ = false;
        engine_.submit(core::GripDragCommand{core::GripDragCommand::Phase::Cancel, {}, 0, {}, 0});
        processor_->clear_last_point();
        rebuild_overlay();
        return;
    }
    // Cancel the active command, or clear the selection when idle. Rebuild the overlay so
    // the rubber-band + on-canvas DYN fields clear at once (in canvas mode no later focus
    // event would otherwise trigger a redraw).
    processor_->cancel();
    rebuild_overlay();
}

void ViewportWindow::wheelEvent(QWheelEvent* event) {
    const double steps = event->angleDelta().y() / 120.0;
    if (steps == 0.0) {
        return;
    }
    const double factor = std::pow(1.2, steps);
    const double dpr = devicePixelRatio();
    // VPORTS: the wheel zooms the tile under the cursor without making it current.
    if (tiles_split_.load(std::memory_order_relaxed)) {
        const std::size_t t = tile_at(event->position(), dpr);
        std::scoped_lock lock(camera_mutex_);
        if (t < tiles_.size() && t != active_tile_) {
            const Tile& tile = tiles_[t];
            const double w = fb_width_.load(std::memory_order_relaxed);
            const double h = fb_height_.load(std::memory_order_relaxed);
            const musacad::core::Vec2 anchor{event->position().x() * dpr - std::floor(tile.x0 * w),
                                             event->position().y() * dpr - std::floor((1.0 - tile.y1) * h)};
            tiles_[t].camera.zoom_about(anchor, factor);
            return;
        }
    }
    const musacad::core::Vec2 anchor = local_px(event->position(), dpr);
    std::scoped_lock lock(camera_mutex_);
    camera_.zoom_about(anchor, factor);
}

} // namespace musacad::ui
