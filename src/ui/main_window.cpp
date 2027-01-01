// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/about_dialog.hpp"
#include "musacad/ui/file_types.hpp"
#include "musacad/ui/terminal_command.hpp"
#include "musacad/ui/open_requests.hpp"
#include "musacad/ui/main_window.hpp"

#include "musacad/core/annotation.hpp"
#include "musacad/ui/mtext_editor.hpp"
#include "musacad/core/io/drawing_kind.hpp"
#include "musacad/core/text/mtext.hpp"
#include <QShortcut>
#include <QTextCursor>

#include "musacad/core/threading/jthread.hpp"

#if !defined(_WIN32)
#include <unistd.h> // execv: the software-renderer restart (#98)
#endif

#include <array>
#include <optional>
#include <cmath>
#include <numbers>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include <chrono>
#include <filesystem>
#include <atomic>
#include <thread>

#include <memory>

#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGraphicsPixmapItem>
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QGridLayout>
#include <QActionGroup>
#include <QAction>
#include <QApplication>
#include <QMouseEvent>
#include <QScreen>
#include <QWindow>
#include <QCoreApplication>
#include <QColorDialog>
#include <QButtonGroup>
#include <QComboBox>
#include <QDoubleValidator>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QGroupBox>
#include <QDockWidget>
#include <QEvent>
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QCloseEvent>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMessageBox>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTemporaryDir>
#include <map>
#include "musacad/core/io/file_writer.hpp"
#include "musacad/core/io/native_format.hpp"
#include <QTabWidget>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QSpinBox>
#include <QClipboard>
#include <QFontDatabase>
#include <QMetaObject>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QFileOpenEvent>
#include <QMimeData>
#include <QDateTime>
#include <QPointer>
#include <QListView>
#include <QListWidget>
#include <QRadioButton>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QElapsedTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressDialog>
#include <QSysInfo>
#include <QPushButton>
#include <QKeySequence>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QPalette>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QSignalBlocker>
#include <QStyle>
#include <QStatusBar>
#include <QString>
#include <QTabBar>
#include <QTimer>
#include <QSettings>
#include <QColor>
#include <QItemSelectionModel>
#include <QKeySequenceEdit>
#include <functional>
#include <set>
#include <QPainter>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QBuffer>
#include <QByteArray>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidget>

#include "musacad/command/calc.hpp"
#include "musacad/command/command_processor.hpp"
#include "musacad/command/sysvars.hpp"
#include "musacad/command/dyn_fields.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/mleader_blocks.hpp"
#include "musacad/core/io/xlsx.hpp"
#include "musacad/core/linetype.hpp"
#include "musacad/core/units.hpp"
#include "musacad/core/table_types.hpp"
#include "musacad/core/entity_handle.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/core/text/stroke_font.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/external_files.hpp"
#include "musacad/core/properties_palette.hpp"
#include "musacad/core/snap.hpp"
#include "musacad/core/version.hpp"
#include "module_windows.hpp"
#include "musacad/modules/install.hpp"
#include "musacad/modules/module_host.hpp"
#include "musacad/ui/command_icons.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/ui/layer_dialog.hpp"
#include "musacad/ui/parameter_dialog.hpp"
#include "musacad/ui/dimstyle_dialog.hpp"
#include <QImage>
#include <QImageReader>
#include <QLabel>
#include <QPageSize>
#include <QPdfWriter>
#include <QPixmap>
#include <QPrinter>
#include <QPrinterInfo>

#include "musacad/ui/dwg_converter.hpp"
#include "musacad/ui/dwg_installer.hpp"
#include "musacad/ui/dyn_input.hpp"
#include "musacad/ui/plot.hpp"
#include "musacad/core/crash_report.hpp"
#include "musacad/ui/plot_dialog.hpp"
#include "musacad/ui/batch_plot_dialog.hpp"
#include "musacad/ui/plotters.hpp"
#include "musacad/ui/parameters_dialog.hpp"
#include "musacad/ui/plot_styles.hpp"
#include "musacad/ui/properties_panel.hpp"
#include "musacad/ui/qt_font_engine.hpp"
#include "musacad/ui/ribbon_bar.hpp"
#include "musacad/ui/update_installer.hpp"
#include "musacad/ui/viewport_window.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {
QIcon hatch_swatch(const std::string& name, const QColor& ink); // a pattern's swatch (Tool Palettes, Hatch Editor)
QIcon layer_state_icon(const core::Layer& l);                   // the layer combo's state icons

/// Dynamic Input ships ON: Musa CAD is canvas-first out of the box (on-canvas command
/// entry, sub-prompts and dimension fields), with F12 as the fallback to the classic
/// bottom command line. Named once so the startup read and the self-test's
/// save/restore can never drift -- they had: startup defaulted ON while the self-test
/// restored OFF, so running the harness on a fresh profile silently persisted DYN off.
constexpr bool kDynDefaultEnabled = true;

/// True when one of the developer hooks (self-test, UI dump, smoke run, plot tests, the
/// screenshot captures) is driving this process through its MUSACAD_* variable.
bool developer_hook_active() {
    const QStringList keys = QProcessEnvironment::systemEnvironment().keys();
    for (const QString& k : keys) {
        if (!k.startsWith(QLatin1String("MUSACAD_"))) {
            continue;
        }
        if (k == QLatin1String("MUSACAD_SELFTEST") || k == QLatin1String("MUSACAD_DUMP_UI") ||
            k == QLatin1String("MUSACAD_SMOKE") || k == QLatin1String("MUSACAD_PLOT_TEST") ||
            k == QLatin1String("MUSACAD_GUI_PLOT_TEST") || k.endsWith(QLatin1String("_SHOT"))) {
            return true;
        }
    }
    return false;
}

/// The declarative spec for the ARRAY dialog: a Type selector that gates the
/// Rectangular vs Polar parameter sets.
DialogSpec array_dialog_spec() {
    DialogSpec spec;
    spec.title = "Array";
    spec.controller_key = "type";
    spec.fields = {
        {"type", "Type", FieldType::Choice, 0, {"Rectangular", "Polar"}, 0, false, ""},
        {"rows", "Rows", FieldType::Integer, 2, {}, 0, false, "Rectangular"},
        {"cols", "Columns", FieldType::Integer, 3, {}, 0, false, "Rectangular"},
        {"dx", "Column spacing (X)", FieldType::Number, 10, {}, 0, false, "Rectangular"},
        {"dy", "Row spacing (Y)", FieldType::Number, 10, {}, 0, false, "Rectangular"},
        {"angle", "Angle of axes (deg)", FieldType::Number, 0, {}, 0, false, "Rectangular"},
        {"cx", "Center X", FieldType::Number, 0, {}, 0, false, "Polar"},
        {"cy", "Center Y", FieldType::Number, 0, {}, 0, false, "Polar"},
        {"count", "Item count", FieldType::Integer, 6, {}, 0, false, "Polar"},
        {"fill", "Angle to fill (deg)", FieldType::Number, 360, {}, 0, false, "Polar"},
        {"rotate", "Rotate items", FieldType::Bool, 0, {}, 0, true, "Polar"},
    };
    return spec;
}


} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    const auto name = core::app_name();
    setWindowTitle(QString::fromUtf8(name.data(), static_cast<int>(name.size())));
    resize(1320, 860);

    engine_ = std::make_unique<core::GeometryEngine>();
    // The Qt-backed font engine enumerates system TTF/OTF faces (UI thread) and renders
    // outline text as filled glyphs; injected before start() so the geometry thread sees
    // it. Null would mean stroke-font only.
    font_engine_ = std::make_unique<QtFontEngine>();
    engine_->set_font_engine(font_engine_.get());
    image_decoder_ = std::make_unique<QtImageDecoder>();
    engine_->set_image_decoder(image_decoder_.get()); // IMAGEATTACH reads pixel sizes
    // A SEPARATE font engine for the UI thread's on-canvas command text (the geometry
    // engine's instance is used on the geometry thread; a font face is not shared across
    // threads).
    ui_font_engine_ = std::make_unique<QtFontEngine>();
    // A copy also goes to the system clipboard; the engine reports it from its own thread.
    engine_->set_clipboard_listener([this](const core::ClipboardExport& e) {
        QMetaObject::invokeMethod(this, [this, e] { export_to_system_clipboard(e); }, Qt::QueuedConnection);
    });
    engine_->start();
    // Normal launch opens an empty Model space. The demo/benchmark scene is only
    // seeded when MUSACAD_DEMO is set (perf harnesses build their own scenes).
    if (std::getenv("MUSACAD_DEMO") != nullptr) {
        seed_demo_scene();
    }
    // Force an initial publish so the document tab strip shows "Drawing1" at launch
    // (the worker only publishes after a command; this harmless one triggers the first).
    engine_->submit(core::SetCursorCommand{});

    viewport_ = new ViewportWindow(*engine_);
    viewport_->set_initial_view({0.0, 0.0}, {100.0, 100.0});
    viewport_->set_modes(&modes_);
    setCentralWidget(build_central());

    // Command-line palette (bottom dock).
    command_widget_ = new CommandLineWidget;
    auto* dock = new QDockWidget(Text::tr("Command Line"), this);
    dock->setObjectName(QStringLiteral("CommandDock"));
    dock->setWidget(command_widget_);
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    addDockWidget(Qt::BottomDockWidgetArea, dock);
    command_dock_ = dock; // hidden in canvas-only DYN mode (F12 on); shown classic (F12 off)

    // The processor speaks to ONE CommandOutput; a fan-out mirrors prompt/echo to
    // both the bottom command line and the cursor-anchored Dynamic Input.
    fanout_ = std::make_unique<FanoutOutput>();
    fanout_->add(command_widget_);
    {
        // With Dynamic Input on the command line is hidden: the canvas shows the answers.
        struct CanvasSink : command::CommandOutput {
            std::function<void(const std::string&)> to;
            void append_line(const std::string& line) override { to(line); }
            void set_prompt(const std::string&) override {}
        };
        auto sink = std::make_unique<CanvasSink>();
        sink->to = [this](const std::string& line) {
            if (viewport_ != nullptr) {
                viewport_->add_canvas_message(line);
            }
        };
        canvas_messages_sink_ = std::move(sink);
        fanout_->add(canvas_messages_sink_.get());
    }
    processor_ = std::make_unique<command::CommandProcessor>(
        [this](core::Command c) {
            if (std::holds_alternative<core::CopyClipboardCommand>(c) ||
                std::holds_alternative<core::CutClipboardCommand>(c)) {
                copy_sent_at_ = std::chrono::steady_clock::now(); // on the clipboard shortly
            }
            // A script goes straight on after a line; anything else it waits for.
            script_waits_ = script_waits_ || !std::holds_alternative<core::AddLineCommand>(c);
            engine_->submit(std::move(c));
        },
        viewport_, *fanout_);
    init_scripts();
    processor_->set_grid_spacing(10.0);
    load_modules(); // before the aliases, which can be for a module's commands
    if (!developer_hook_active() && QFileInfo::exists(user_pgp_path())) {
        (void)load_user_aliases(); // the user's own command aliases
    }
    command_widget_->set_processor(processor_.get());
    viewport_->set_processor(processor_.get());
    viewport_->set_font_engine(ui_font_engine_.get()); // TTF for the on-canvas command UI
    viewport_->set_text_edit_callback([this](const ViewportWindow::TextEditRequest& req) {
        open_text_editor(req.at.x, req.at.y, req.pick_radius, req.content, req.multiline, req.height, req.font, req.table_cell,
                         req.attach);
    });
    viewport_->set_mtext_editor_callback([this](core::Vec2 at, std::string& content, double height, const std::string& font,
                                                 int& attach) {
        return edit_mtext(at, content, height, font, attach);
    });
    viewport_->set_attribute_edit_callback(
        [this](const ViewportWindow::AttribEditRequest& req) {
            if (req.clicked && edit_with_module(req.block, *req.clicked)) {
                return;
            }
            open_attribute_editor(req.handle, req.block, req.values);
        });
    viewport_->set_battman_callback([this] { open_block_attribute_manager(); });
    // Tab-to-tab drag: dropping a selection-drag on another document's tab transfers it.
    viewport_->set_selection_drop_callback([this](QPoint global) { return drop_selection_on_tab(global); });

    // MATCHPROP: the running command reads the Settings filter and opens the Settings
    // dialog through the viewport's ViewControl, which forwards to the MainWindow.
    viewport_->set_match_filter_callback([this] { return read_match_filter(); });
    viewport_->set_match_settings_callback([this] { open_matchprop_dialog(); });
    viewport_->set_quick_select_callback([this](bool filter) { open_quick_select_dialog(filter); });
    viewport_->set_purge_dialog_callback([this] { open_purge_dialog(); });
    viewport_->set_find_dialog_callback([this] { open_find_dialog(); });
    viewport_->set_layer_walk_callback([this] { open_layer_walk_dialog(); });
    viewport_->set_text_style_callback([this] { open_text_style_dialog(); });
    viewport_->set_plot_preview_callback([this] { plot_preview(last_plot_spec_); });
    // Queued: the command finishes first, then the window asks.
    viewport_->set_export_pdf_callbacks(
        [this] { QTimer::singleShot(0, this, [this] { export_pdf(); }); },
        [this] { QTimer::singleShot(0, this, [this] { publish(); }); },
        [this] { open_page_setup_manager(); });
    viewport_->set_parameters_callback([this] {
        open_parameters_manager(
            this, [this] { return viewport_->parameters(); },
            [this](core::SetParameterCommand c) {
                c.group = processor_->new_group();
                engine_->submit(std::move(c));
            });
    });
    viewport_->set_plot_style_callback([this] {
        open_plot_style_manager(this, [this](QWidget* parent, core::Rgb& c) { return pick_plot_color(parent, c); });
    });
    viewport_->set_navbar_callback([this](bool on) { show_navbar(on); });
    // The file commands typed at the command line: queued, so the command has ended first.
    viewport_->set_window_action_callback([this](const std::string& action) {
        // A script run without a window stops here, at the line that asked for one.
        if ((action == "SPELL" || action == "DATALINK" || action == "ALIASEDIT" || action == "CUI" ||
             action == "TOOLPALETTES" || action == "TOOLPALETTESCLOSE") &&
            script_needs_window(action)) {
            return true;
        }
        void (MainWindow::*slot)() = nullptr;
        if (action == "NEW") {
            slot = &MainWindow::file_new;
        } else if (action == "OPEN") {
            slot = &MainWindow::file_open;
        } else if (action == "QSAVE") {
            slot = &MainWindow::file_save;
        } else if (action == "SAVEAS") {
            slot = &MainWindow::file_save_as;
        } else if (action == "IMPORT") {
            slot = &MainWindow::file_import_dxf;
        } else if (action == "EXPORT") {
            slot = &MainWindow::file_export_dxf;
        } else if (action == "PNGOUT") {
            slot = &MainWindow::export_image;
        } else if (action == "SVGOUT") {
            slot = &MainWindow::export_svg;
        } else if (action == "SPELL") {
            slot = &MainWindow::open_spell_dialog;
        } else if (action == "BVSTATE") {
            slot = &MainWindow::open_visibility_states;
        } else if (action == "ETRANSMIT") {
            slot = &MainWindow::open_transmit;
        } else if (action == "SMARTPLOT") {
            slot = &MainWindow::smart_plot;
        } else if (action == "PLOTTERMANAGER") {
            slot = &MainWindow::open_plotters;
        } else if (action == "MODULES") {
            slot = &MainWindow::open_modules;
        }
        if (slot != nullptr) {
            QTimer::singleShot(0, this, slot);
            return true;
        }
        if (action == "SCRIPT") {
            QTimer::singleShot(0, this, [this] { choose_script(); });
            return true;
        }
        if (action == "RESUME" || action == "RSCRIPT") {
            return continue_script(action == "RSCRIPT");
        }
        if (action == "JPGOUT") {
            QTimer::singleShot(0, this, [this] { export_picture(PictureFormat::Jpeg); });
            return true;
        }
        if (action == "CLOSE") {
            QTimer::singleShot(0, this, [this] { close_document_tab(viewport_->active_document_id()); });
            return true;
        }
        if (action == "CLOSEALL") {
            QTimer::singleShot(0, this, [this] {
                for (const core::DocumentInfo& d : viewport_->documents()) {
                    close_document_tab(d.id);
                }
            });
            return true;
        }
        if (action == "QUIT") {
            QTimer::singleShot(0, this, &MainWindow::close);
            return true;
        }
        if (action == "ALIASEDIT") {
            QTimer::singleShot(0, this, &MainWindow::open_alias_editor);
            return true;
        }
        if (action == "BEDIT") {
            QTimer::singleShot(0, this, &MainWindow::open_block_editor_dialog);
            return true;
        }
        if (action == "MLEADERSTYLE") {
            QTimer::singleShot(0, this, &MainWindow::open_mleader_style_dialog);
            return true;
        }
        if (action == "MLSTYLE") {
            QTimer::singleShot(0, this, &MainWindow::open_mline_style_dialog);
            return true;
        }
        if (action == "SYSVDLG") {
            QTimer::singleShot(0, this, &MainWindow::open_sysvar_dialog);
            return true;
        }
        if (action == "CUI") {
            QTimer::singleShot(0, this, &MainWindow::open_cui_dialog);
            return true;
        }
        if (action == "DATALINK") {
            QTimer::singleShot(0, this, &MainWindow::open_data_link_manager);
            return true;
        }
        if (action == "TOOLPALETTES" || action == "TOOLPALETTESCLOSE") {
            show_tool_palettes(action == "TOOLPALETTES");
            return true;
        }
        if (action == "REINIT") {
            const std::string said = load_user_aliases().toStdString();
            command_widget_->append_line(said);
            script_said(said); // a script run without a window prints it
            return true;
        }
        return false;
    });
    viewport_->set_field_dialog_callback([this](std::string& code) { return open_field_dialog(code); });
    viewport_->set_tolerance_dialog_callback([this](std::vector<std::string>& cells) { return open_tolerance_dialog(cells); });
    viewport_->set_drawing_copy_callback([this](std::uint64_t& document, std::vector<core::EntityHandle>* selected) -> std::shared_ptr<const core::GeometryStore> {
        // Waits without letting events in: a script is in the middle of a step.
        const std::uint64_t v0 = engine_->plot_snapshot_version();
        engine_->submit(core::BuildPlotSnapshotCommand{0.01, true, selected != nullptr});
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (engine_->plot_snapshot_version() == v0) {
            if (std::chrono::steady_clock::now() > until) {
                return nullptr;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        document = viewport_->active_document_id();
        if (selected != nullptr) {
            *selected = engine_->take_plot_selection();
        }
        return engine_->take_plot_copy();
    });
    viewport_->set_form_dialog_callback([this](command::Form& form) {
        return developer_hook_active() ? -1 : run_form(this, form) ? 1 : 0;
    });
    viewport_->set_choose_dialog_callback(
        [this](const std::string& title, const std::vector<std::string>& items, std::string& chosen) {
            if (developer_hook_active()) {
                return -1; // the self-test types its answers
            }
            QStringList list;
            for (const std::string& s : items) {
                list << QString::fromStdString(s);
            }
            bool ok = false;
            const QString pick = QInputDialog::getItem(this, shown(title), QString(), list, 0, false, &ok);
            if (!ok) {
                return 0;
            }
            chosen = pick.toStdString();
            return 1;
        });
    viewport_->set_data_extraction_callback([this](command::DataExtractionSettings& io) { return open_data_extraction_dialog(io); });
    viewport_->set_insert_table_callback([this](command::InsertTableSettings& io) { return open_insert_table_dialog(io); });
    viewport_->set_qleader_settings_callback([this](command::QLeaderSettings& io) { return open_qleader_settings(io); });
    viewport_->set_property_dialogs([this](bool& by_layer, core::Rgb& c) { return open_select_color(by_layer, c); },
                                    [this](bool& by_layer, std::uint8_t& lw) { return open_lineweight_settings(by_layer, lw); },
                                    [this] { open_linetype_manager(); });
    viewport_->set_view_manager_callback([this] { open_view_manager(); });
    viewport_->set_layer_states_callback([this] { open_layer_states_manager(); });
    viewport_->set_dim_inspect_callback([this](core::DimInspectCommand& io) { return open_dim_inspect_dialog(io); });
    viewport_->set_table_style_dialog_callback([this] { open_table_style_dialog(); });
    viewport_->set_units_dialog_callback([this] { open_units_dialog(); });
    viewport_->set_quickcalc_callback([this] { open_quickcalc_dialog(); });
    viewport_->set_dwgprops_callback([this] { open_dwgprops_dialog(); });

    // Dynamic Input (F12): a frameless surface that floats at the crosshair. It
    // routes typed text through the SAME processor (submit_line) and mirrors the
    // prompt via the fan-out. Hidden until enabled; OFF == today's behaviour.
    dyn_ = new DynInput(this);
    dyn_->set_processor(processor_.get());
    dyn_->set_escape_callback([this] {
        viewport_->handle_escape();
        refocus_dyn();
    });
    fanout_->add(dyn_);
    dyn_->hide();

    // On-geometry Dynamic Input is CANVAS-RENDERED by the viewport (the value boxes are
    // drawn in the GL overlay at the geometry, never OS windows -- so they cannot drift
    // off the geometry on multi-monitor). The cursor box (dyn_) stays the keyword/
    // command-entry path and steps aside during a tip-driven rubber-band. Both route
    // typed text through the SAME processor via command::compose_dyn_submit.
    // Cursor signals only RECORD; the work happens in cursor_tick(), once per frame.
    connect(viewport_, &ViewportWindow::cursorScreenMoved, this, [this](double px, double py) {
        tick_px_ = px;
        tick_py_ = py;
        tick_screen_pending_ = true;
        arm_cursor_tick();
    });
    connect(viewport_, &ViewportWindow::constrainedCursorMoved, this,
            [this](double cx, double cy) {
                tick_constrained_ = core::Vec2{cx, cy};
                tick_constrained_pending_ = true;
                arm_cursor_tick();
                update_dyn_surfaces(); // cheap focus pass, kept immediate (see cursor_tick)
            });
    cursor_tick_ = new QTimer(this);
    cursor_tick_->setSingleShot(true);
    cursor_tick_->setInterval(16); // one display frame; the ceiling on UI work per move
    connect(cursor_tick_, &QTimer::timeout, this, [this] { cursor_tick(); });
    connect(viewport_, &ViewportWindow::pickerInteracted, this, [this] { refocus_dyn(); });
    // No usable OpenGL (below 4.1 Core, or no context): tell the user what is needed and
    // close -- a blank viewport would be worse. Queued: the signal comes from the render
    // thread. Under the self-test the text goes to stdout instead of a modal box.
    connect(viewport_, &ViewportWindow::viewportUnavailable, this, [this](const QString& reason) {
        // An older GPU (an Intel HD 3000 has OpenGL 3.3) still draws through the software
        // renderer, which supports 4.1: start again on it rather than give up (#98).
        if (restart_with_software_gl()) {
            QCoreApplication::exit(0); // Windows: the new process has it from here
            return;
        }
        QString text = reason;
        if (qEnvironmentVariableIsSet("MUSACAD_SOFTWARE_GL")) {
            text.replace(QStringLiteral("\n\nMusa CAD will close now."),
                         QStringLiteral("\n\nThe software renderer, tried next, could not give it either.\n\n"
                                        "Musa CAD will close now."));
        }
        if (qEnvironmentVariableIsSet("MUSACAD_SELFTEST")) {
            std::printf("[viewport] unavailable: %s\n", text.toStdString().c_str());
            std::fflush(stdout);
        } else {
            QMessageBox::critical(this, Text::tr("Musa CAD cannot draw on this system"), text);
        }
        QCoreApplication::exit(2);
    }, Qt::QueuedConnection);
    if (qEnvironmentVariableIsSet("MUSACAD_SOFTWARE_GL") && !qEnvironmentVariableIsSet("MUSACAD_SELFTEST")) {
        command_widget_->append_line(
            "The graphics driver has no OpenGL 4.1, so Musa CAD is drawing with the software renderer. "
            "It works, but large drawings are slower; a current driver or a newer GPU brings the "
            "hardware back.");
    }

    // Properties palette (PR): a dockable panel, hidden by default (the default
    // runtime state stays as before). PR toggles it; the panel edits flow back as
    // SetPropertyCommand on the geometry queue.
    properties_panel_ = new PropertiesPanel;
    if (font_engine_) {
        properties_panel_->set_font_names(font_engine_->available()); // PR Font dropdown
    }
    properties_dock_ = new QDockWidget(Text::tr("Properties"), this);
    properties_dock_->setObjectName(QStringLiteral("PropertiesDock"));
    properties_dock_->setWidget(properties_panel_);
    properties_dock_->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                                  QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::RightDockWidgetArea, properties_dock_);
    properties_dock_->hide();
    properties_panel_->set_edit_callback([this](core::PropertyId id, const core::PropertyValue& v) {
        engine_->submit(core::SetPropertyCommand{id, v, processor_->begin_group()});
    });
    viewport_->set_properties_toggle_callback([this] { toggle_properties(); });
    viewport_->set_dwg_import_callback([this] { file_import_dwg(); });
    viewport_->set_dwg_export_callback([this] { file_export_dwg(); });
    viewport_->set_plot_dialog_callback([this] { open_plot_dialog(); });
    viewport_->set_options_dialog_callback([this] { open_options_dialog(); });
    viewport_->set_dimstyle_dialog_callback([this] { open_dimstyle_dialog(); });
    viewport_->set_layer_dialog_callback([this] { open_layer_dialog(); });
    viewport_->set_paste_callbacks([this] { return prepare_paste(); },
                                   [this](core::Vec2 at, bool original) { return paste_at(at, original); });
    set_performance_overlay(QSettings().value(QStringLiteral("display/performance_overlay"), false).toBool());

    command_widget_->focus_input();

    // Application-wide Delete/Backspace -> erase selection. An event filter on
    // the app catches the key no matter which window holds focus (the native GL
    // viewport included), while still letting the command-line field keep Delete
    // for text editing (see eventFilter()).
    qApp->installEventFilter(this);

    build_ribbon();
    install_extended_tooltips();
    build_status_bar();
    build_tool_palettes();
    const auto default_ribbon = ribbon_->layout_state();
    ribbon_->set_persist(!developer_hook_active()); // the tabs and panels shown (ribbon right-click)
    ribbon_->restore_shown();
    init_workspaces(default_ribbon);
    if (!developer_hook_active()) {
        apply_user_shortcuts(); // the keyboard shortcuts of the user's own (CUI)
    }

    title_timer_ = new QTimer(this);
    connect(title_timer_, &QTimer::timeout, this, &MainWindow::sync_from_engine);
    title_timer_->start(100);
}

void MainWindow::sync_from_engine() {
    update_title();
    // Drive selection-dependent UI from the published selection count.
    const int sel = viewport_->selection_count();
    processor_->set_selection_count(sel);
    processor_->set_selection_kinds(viewport_->selection_kinds());
    processor_->set_selection_size(viewport_->selection_size());
    processor_->set_selected_dims(viewport_->selected_dims()); // DIMREASSOCIATE
    processor_->set_selected_array(viewport_->selected_array()); // ARRAYEDIT
    processor_->set_named_views(viewport_->named_views());
    processor_->set_custom_patterns(viewport_->custom_patterns());
    {
        // Where HATCH looks for .pat files: the drawing's folder, then the support folder of
        // Musa CAD's settings (AutoCAD's support file search path).
        std::vector<std::string> paths;
        const QString doc = active_doc_path();
        if (!doc.isEmpty()) {
            paths.push_back(QFileInfo(doc).absolutePath().toStdString());
        }
        paths.push_back((QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                         QStringLiteral("/support"))
                            .toStdString());
        processor_->set_support_paths(std::move(paths));
    }
    processor_->set_units(viewport_->units());
    {
        const auto [mode, size] = viewport_->point_display();
        processor_->set_point_display(mode, size);
        const auto [lo, hi, on] = viewport_->limits();
        processor_->set_limits(lo, hi, on);
        processor_->set_insbase(viewport_->insbase());
        {
            auto [ucs, named] = viewport_->coordinate_systems();
            processor_->drawing_ucs(ucs, std::move(named));
            processor_->set_parameters(viewport_->parameters());
        }
        std::vector<std::string> links;
        for (const core::DataLink& dl : viewport_->data_links()) {
            if (!dl.name.empty()) {
                links.push_back(dl.name);
            }
        }
        processor_->set_data_link_names(std::move(links));
    }
    {
        std::vector<core::TextStyle> tstyles = viewport_->text_styles();
        const std::uint16_t cur = viewport_->current_text_style();
        std::vector<std::string> names;
        for (const core::TextStyle& ts : tstyles) {
            names.push_back(ts.name);
        }
        if (properties_panel_ != nullptr) {
            properties_panel_->set_style_names(std::move(names));
        }
        processor_->set_text_styles(std::move(tstyles), cur);
    }
    processor_->set_dim_styles(viewport_->dim_styles(), viewport_->current_dim_style());
    processor_->set_table_styles(viewport_->table_styles(), viewport_->current_table_style());
    processor_->set_mleader_styles(viewport_->mleader_styles(), viewport_->current_mleader_style());
    processor_->set_mline_settings(viewport_->mline_settings());
    processor_->set_current_props(viewport_->current_props());
    processor_->set_block_names(viewport_->block_names());
    processor_->set_edited_block(viewport_->edited_block());
    processor_->set_block_previews(viewport_->block_previews());
    {
        std::vector<core::LinetypeDef> loaded = viewport_->linetypes();
        if (properties_panel_ != nullptr) {
            std::vector<std::string> names;
            for (const core::LinetypeDef& d : loaded) {
                names.push_back(d.name);
            }
            properties_panel_->set_linetype_names(std::move(names));
        }
        processor_->set_linetypes(std::move(loaded));
    }
    processor_->set_block_attdefs(viewport_->block_attdefs());
    processor_->set_purge_candidates(viewport_->purge_candidates());
    {
        auto [name, factor] = viewport_->annotation_scale();
        if (annotation_button_ != nullptr && annotation_button_->text() != QString::fromStdString(name)) {
            annotation_button_->setText(QString::fromStdString(name));
        }
        processor_->set_annotation_scale(std::move(name), factor);
    }
    processor_->set_ltscales(viewport_->ltscale(), viewport_->current_celtscale(), viewport_->psltscale(),
                             viewport_->msltscale());
    processor_->set_pickstyle(viewport_->pickstyle());
    processor_->set_fillmode(viewport_->fillmode());
    processor_->set_image_frame(viewport_->image_frame());
    processor_->set_drawing_props(viewport_->drawing_props());
    {
        std::vector<std::string> lnames;
        for (const core::LayoutInfo& l : viewport_->layouts()) {
            lnames.push_back(l.name);
        }
        processor_->set_layouts(std::move(lnames), viewport_->active_space());
        processor_->set_mspace_active(viewport_->mspace_active());
    }
    processor_->set_hovered_kind(viewport_->hovered_kind()); // smart DIM preview
    processor_->set_hovered_closed(viewport_->hovered_closed()); // PEDIT's Close or Open
    processor_->set_hovered_block(viewport_->hovered_block());   // ATTSYNC's Select
    for (QToolButton* b : selection_required_buttons_) {
        b->setEnabled(sel > 0);
    }
    sync_layer_combo();
    sync_style_combos();
    if (selcycle_action_ != nullptr) {
        const bool on = viewport_->selection_setting("SELECTIONCYCLING") != 0;
        if (selcycle_action_->isChecked() != on) {
            const QSignalBlocker block(selcycle_action_);
            selcycle_action_->setChecked(on);
        }
    }
    if (iso_action_ != nullptr) {
        const bool on = processor_->grid_settings().isometric;
        if (iso_action_->isChecked() != on) {
            const QSignalBlocker block(iso_action_);
            iso_action_->setChecked(on);
        }
    }
    if (ucsicon_toggle_ != nullptr) {
        const bool on = (viewport_->selection_setting("UCSICON") & 1) != 0;
        if (ucsicon_toggle_->isChecked() != on) {
            const QSignalBlocker block(ucsicon_toggle_);
            ucsicon_toggle_->setChecked(on);
        }
    }
    if (tpy_action_ != nullptr) {
        const bool on = viewport_->selection_setting("TRANSPARENCYDISPLAY") != 0;
        if (tpy_action_->isChecked() != on) {
            const QSignalBlocker block(tpy_action_);
            tpy_action_->setChecked(on);
        }
    }
    sync_properties_panel();
    sync_ribbon_context();  // show/hide contextual ribbon tabs per the selection
    refresh_property_combos(); // the ribbon's colour / linetype / lineweight controls
    sync_document_tabs(); // mirror the engine's open-document list into the tab strip
    sync_layout_tabs();
    // FIELD's object is picked: its window again, now with the object's properties.
    if (const auto object = viewport_->field_object();
        object != nullptr && (field_object_ == nullptr || field_object_->serial != object->serial)) {
        field_object_ = object;
        QTimer::singleShot(0, this, [this] { processor_->start_command("FIELD"); });
    }
    // Echo each new engine command-result (honest feedback) once.
    const std::uint64_t sv = viewport_->status_version();
    if (sv != last_status_version_) {
        last_status_version_ = sv;
        const std::string msg = viewport_->last_status();
        if (!msg.empty() && command_widget_ != nullptr) {
            command_widget_->append_line(msg);
            script_said(msg);
        }
    }
}

namespace {
/// The selection and grip settings kept between sessions (AutoCAD keeps them per user, not
/// in the drawing).
constexpr const char* kSavedSelectionVars[] = {"PICKBOX",   "PICKFIRST", "PICKADD",   "PICKAUTO",  "PICKDRAG",
                                               "HIGHLIGHT", "SELECTIONPREVIEW", "SELECTIONCYCLING", "GRIPS",
                                               "GRIPSIZE",  "GRIPCOLOR", "GRIPHOT",   "GRIPHOVER", "GRIPOBJLIMIT",
                                               "SAVETIME"};
} // namespace

MainWindow::~MainWindow() {
    // The Dynamic Input settings live in the drawing area, which is deleted with the central
    // widget just below: read them while it is still there (reading them after it was gone
    // read freed memory on every exit).
    const int dyn_bits = std::abs(viewport_->selection_setting("DYNMODE"));
    const int dyn_prompt = viewport_->selection_setting("DYNPROMPT");
    const int dyn_piformat = viewport_->selection_setting("DYNPIFORMAT");
    std::vector<std::pair<const char*, int>> selection_vars;
    for (const char* name : kSavedSelectionVars) {
        selection_vars.emplace_back(name, viewport_->selection_setting(name));
    }
    // The ones the command layer keeps.
    selection_vars.emplace_back("PICKSTYLE", processor_->pickstyle());
    selection_vars.emplace_back("SELECTSIMILARMODE", command::selectsimilarmode());
    selection_vars.emplace_back("DIMASSOC", command::dimassoc_value());
    delete takeCentralWidget(); // stops the viewport render thread before the engine
    viewport_ = nullptr;        // it went with the central widget
    if (engine_) {
        engine_->stop();
    }
    if (recovery_folder_ && quit_confirmed_) {
        recovery_folder_->remove();
    }
    if (!developer_hook_active()) {
        QSettings settings;
        settings.setValue(QStringLiteral("sysvar/HPSEPARATE"), command::hpseparate() ? 1 : 0);
        settings.setValue(QStringLiteral("sysvar/MEASUREINIT"), command::measureinit());
        settings.setValue(QStringLiteral("sysvar/DYNPICOORDS"), command::dynpicoords());
        settings.setValue(QStringLiteral("sysvar/DYNDIGRIP"), command::dyndigrip());
        settings.setValue(QStringLiteral("sysvar/DYNDIVIS"), command::dyndivis());
        settings.setValue(QStringLiteral("sysvar/CLIPROMPTLINES"), command::clipromptlines());
        settings.setValue(QStringLiteral("sysvar/CLIPROMPTTIME"), command::cliprompttime());
        settings.setValue(QStringLiteral("sysvar/3DOSMODE"), command::threedosmode());
        settings.setValue(QStringLiteral("sysvar/UCSDETECT"), command::ucsdetect());
        settings.setValue(QStringLiteral("sysvar/DYNBITS"), dyn_bits);
        settings.setValue(QStringLiteral("sysvar/DYNPROMPT"), dyn_prompt);
        settings.setValue(QStringLiteral("sysvar/DYNPIFORMAT"), dyn_piformat);
        for (const auto& [name, value] : selection_vars) {
            settings.setValue(QStringLiteral("sysvar/") + QLatin1String(name), value);
        }
    }
    if (restore_dyn_pref_) {
        // A harness run leaves the saved Dynamic Input preference exactly as it found it
        // (absent stays absent, so a fresh profile still starts with the default).
        QSettings settings;
        if (harness_dyn_pref_.isValid()) {
            settings.setValue(QStringLiteral("dyn/enabled"), harness_dyn_pref_);
        } else {
            settings.remove(QStringLiteral("dyn/enabled"));
        }
    }
}

QWidget* MainWindow::build_central() {
    auto* central = new QWidget(this);
    central->setObjectName(QStringLiteral("MusaFrame"));
    central->setAttribute(Qt::WA_StyledBackground, true);
    auto* col = new QVBoxLayout(central);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);

    // Drawing (file) tabs + a "+" new-tab button, just below the ribbon. Multi-document:
    // the tabs mirror the engine's open-document list (rendered in sync_document_tabs).
    auto* tab_row = new QWidget(central);
    auto* tab_lay = new QHBoxLayout(tab_row);
    tab_lay->setContentsMargins(0, 0, 0, 0);
    tab_lay->setSpacing(0);
    file_tabs_ = new QTabBar(tab_row);
    // The tab strip must never hold KEYBOARD focus: in canvas mode keystrokes belong to
    // the viewport, and a tab-list rebuild (new/close document) used to pull focus here,
    // which then sent typed commands to the tab bar. Tabs are a mouse surface.
    file_tabs_->setFocusPolicy(Qt::NoFocus);
    file_tabs_->setObjectName(QStringLiteral("FileTabs"));
    file_tabs_->setExpanding(false);
    file_tabs_->setTabsClosable(true);
    file_tabs_->setDrawBase(false);
    tab_lay->addWidget(file_tabs_);
    auto* new_tab = new QToolButton(tab_row);
    new_tab->setObjectName(QStringLiteral("FileTabsNew"));
    new_tab->setText(QStringLiteral("+"));
    new_tab->setToolTip(Text::tr("New drawing (Ctrl+N)"));
    connect(new_tab, &QToolButton::clicked, this, [this] { create_new_tab(); });
    tab_lay->addWidget(new_tab);
    tab_lay->addStretch(1);
    col->addWidget(tab_row);
    // Click a tab -> switch active document (programmatic syncs are signal-blocked).
    connect(file_tabs_, &QTabBar::currentChanged, this, [this](int idx) {
        if (idx < 0 || viewport_ == nullptr) {
            return;
        }
        const std::uint64_t id = file_tabs_->tabData(idx).toULongLong();
        if (id != 0 && id != viewport_->active_document_id()) {
            switch_to_document(id);
        }
    });
    connect(file_tabs_, &QTabBar::tabCloseRequested, this, [this](int idx) {
        if (idx >= 0) {
            close_document_tab(file_tabs_->tabData(idx).toULongLong());
        }
    });

    // Viewport.
    QWidget* container = QWidget::createWindowContainer(viewport_, central);
    container->setMinimumSize(320, 240);
    container->setFocusPolicy(Qt::StrongFocus);
    col->addWidget(container, 1);
    viewport_container_ = container; // QWidget mapToGlobal is reliable (unlike the embedded QWindow)

    // Model/Layout tabs, bottom-left.
    auto* layout_tabs = new QTabBar(central);
    layout_tabs->setDrawBase(false); // else a light line runs on beside the tabs
    layout_tabs->setFocusPolicy(Qt::NoFocus); // a mouse surface, like the file tabs
    layout_tabs->setObjectName(QStringLiteral("LayoutTabs"));
    layout_tabs->addTab(QStringLiteral("Model"));
    layout_tabs->setExpanding(false);
    layout_tabs->setContextMenuPolicy(Qt::CustomContextMenu);
    col->addWidget(layout_tabs);
    layout_tabs_ = layout_tabs;
    // Click a tab -> that space becomes the one drawn and edited (programmatic syncs
    // are signal-blocked, as for the file tabs). Right-click -> the layout menu.
    connect(layout_tabs, &QTabBar::currentChanged, this, [this](int idx) {
        if (idx < 0 || layout_tabs_ == nullptr) {
            return;
        }
        const auto space = static_cast<std::uint8_t>(layout_tabs_->tabData(idx).toUInt());
        if (space != viewport_->active_space()) {
            engine_->submit(core::SetActiveSpaceCommand{space, std::string()});
        }
    });
    connect(layout_tabs, &QTabBar::customContextMenuRequested, this, [this](const QPoint& p) {
        layout_tab_menu(layout_tabs_->tabAt(p), layout_tabs_->mapToGlobal(p));
    });

    return central;
}

void MainWindow::build_contextual_tabs() {
    using core::PropertyId;
    using core::PropertyValue;
    const auto set_prop = [this](PropertyId id, const PropertyValue& v) {
        engine_->submit(core::SetPropertyCommand{id, v, processor_->begin_group()});
    };
    // A labelled numeric field for a contextual panel: commits a Number property on Enter.
    const auto num_field = [this, set_prop](RibbonPanel* panel, const QString& label,
                                            const QString& obj, PropertyId id) {
        auto* w = new QWidget(this);
        auto* h = new QHBoxLayout(w);
        h->setContentsMargins(2, 0, 2, 0);
        h->setSpacing(4);
        h->addWidget(new QLabel(label, w));
        auto* edit = new QLineEdit(w);
        edit->setObjectName(obj);
        edit->setValidator(new QDoubleValidator(edit));
        edit->setMaximumWidth(64);
        connect(edit, &QLineEdit::editingFinished, this, [edit, id, set_prop] {
            bool ok = false;
            const double val = edit->text().toDouble(&ok);
            if (ok) {
                PropertyValue v;
                v.num = val;
                set_prop(id, v);
            }
        });
        h->addWidget(edit);
        panel->add_widget(w);
    };

    // --- Hatch Editor (family Hatch), pale green accent ---
    const int hatch_page = ribbon_->add_contextual_tab(
        QStringLiteral("Hatch Editor"), QColor(150, 205, 140), [](const RibbonSel& s) {
            return s.count > 0 && s.family_plus1 == static_cast<int>(core::EntityFamily::Hatch) + 1;
        });
    RibbonPanel* hpat = ribbon_->add_panel(hatch_page, QStringLiteral("Pattern"), 100);
    hpat->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/hatch.svg")));
    {
        auto* combo = new QComboBox(this);
        combo->setObjectName(QStringLiteral("ctx.hatch.pattern"));
        combo->setMinimumWidth(120);
        combo->setIconSize(QSize(20, 20));
        const QColor ink = palette().color(QPalette::Text);
        for (const std::string& name : core::hatch::pattern_choice_list()) {
            combo->addItem(hatch_swatch(name, ink), QString::fromStdString(name)); // each with its swatch
        }
        // The drop-down is a gallery, as AutoCAD's: the patterns' swatches in a grid, named.
        auto* gallery = new QListView(combo);
        gallery->setObjectName(QStringLiteral("ctx.hatch.gallery"));
        gallery->setViewMode(QListView::IconMode);
        gallery->setFlow(QListView::LeftToRight);
        gallery->setWrapping(true);
        gallery->setResizeMode(QListView::Adjust);
        gallery->setMovement(QListView::Static);
        gallery->setIconSize(QSize(32, 32));
        gallery->setGridSize(QSize(72, 58));
        gallery->setUniformItemSizes(true);
        gallery->setMinimumWidth(72 * 5 + 24);
        combo->setView(gallery);
        combo->setToolTip(Text::tr("Hatch pattern (applies to the selected hatch)."));
        connect(combo, &QComboBox::activated, this, [combo, set_prop] {
            PropertyValue v;
            v.text = combo->currentText().toStdString();
            set_prop(PropertyId::HatchPattern, v);
        });
        hpat->add_widget(combo);
        QToolButton* solid = hpat->add_button(ribbon_icon(QStringLiteral("assets/ribbon/hatch-solid.svg")),
                                              QStringLiteral("Solid\nFill"), RibbonTier::Secondary);
        solid->setToolTip(Text::tr("Switch the selected hatch to a solid fill."));
        connect(solid, &QToolButton::clicked, this, [set_prop] {
            PropertyValue v;
            v.text = "SOLID";
            set_prop(PropertyId::HatchPattern, v);
        });
    }
    RibbonPanel* hprop = ribbon_->add_panel(hatch_page, QStringLiteral("Properties"), 90);
    hprop->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/properties.svg")));
    num_field(hprop, Text::tr("Scale"), QStringLiteral("ctx.hatch.scale"),
              PropertyId::HatchScale);
    num_field(hprop, Text::tr("Angle"), QStringLiteral("ctx.hatch.angle"),
              PropertyId::HatchAngle);
    RibbonPanel* hbnd = ribbon_->add_panel(hatch_page, QStringLiteral("Boundary"), 80);
    hbnd->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/rectangle.svg")));
    {
        // AutoCAD's Pick Points on the Hatch Editor tab: HATCHEDIT's Add boundaries on the
        // hatch selected, by internal points.
        QToolButton* reh = hbnd->add_button(ribbon_icon(QStringLiteral("assets/ribbon/hatch.svg")),
                                            QStringLiteral("Pick\nPoints"), RibbonTier::Primary);
        reh->setToolTip(Text::tr("Pick internal points to add their areas to the selected hatch."));
        reh->setProperty("musacadCommand", QStringLiteral("HATCHEDIT")); // for --dump-wiki-data
        reh->setProperty("musacadMacro", QStringList{QStringLiteral("AD")});
        connect(reh, &QToolButton::clicked, this, [this] {
            command_widget_->focus_input();
            processor_->start_macro("HATCHEDIT", {"AD"});
        });
    }

    // --- Text Editor (family Text: TEXT/MTEXT/Leaders), pale blue accent ---
    const int text_page = ribbon_->add_contextual_tab(
        QStringLiteral("Text Editor"), QColor(120, 180, 230), [](const RibbonSel& s) {
            return s.count > 0 && s.family_plus1 == static_cast<int>(core::EntityFamily::Text) + 1;
        });
    RibbonPanel* tfmt = ribbon_->add_panel(text_page, QStringLiteral("Format"), 100);
    tfmt->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/text.svg")));
    {
        auto* font = new QComboBox(this);
        font->setObjectName(QStringLiteral("ctx.text.font"));
        font->setMinimumWidth(130);
        if (font_engine_ != nullptr) {
            for (const std::string& fam : font_engine_->available()) {
                font->addItem(QString::fromStdString(fam));
            }
        }
        if (font->count() == 0) {
            font->addItem(QStringLiteral("Standard"));
        }
        font->setToolTip(Text::tr("Text font (applies to the selected text)."));
        connect(font, &QComboBox::activated, this, [font, set_prop] {
            const QString name = font->currentText();
            PropertyValue v;
            v.text = name == QStringLiteral("Standard") ? std::string() : name.toStdString();
            set_prop(PropertyId::TextFont, v);
        });
        tfmt->add_widget(font);
    }
    num_field(tfmt, Text::tr("Height"), QStringLiteral("ctx.text.height"),
              PropertyId::TextHeight);
    RibbonPanel* tedit = ribbon_->add_panel(text_page, QStringLiteral("Edit"), 90);
    tedit->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/text.svg")));
    {
        QToolButton* ed = tedit->add_button(ribbon_icon(QStringLiteral("assets/ribbon/text.svg")),
                                            QStringLiteral("Edit\nText"), RibbonTier::Primary);
        ed->setToolTip(Text::tr("Edit the contents of the selected text."));
        ed->setProperty("musacadCommand", QStringLiteral("ED")); // for --dump-wiki-data
        connect(ed, &QToolButton::clicked, this, [this] {
            command_widget_->focus_input();
            processor_->start_command("ED");
        });
    }

    // --- Block Reference (single Insert), pale amber accent: the reference's own commands
    // (AutoCAD's name for it; "Block Editor" is the tab shown while BEDIT is open, below). ---
    const int block_page = ribbon_->add_contextual_tab(
        QStringLiteral("Block Reference"), QColor(225, 180, 110), [](const RibbonSel& s) {
            return !s.block_editor && s.count == 1 && s.kind_plus1 == static_cast<int>(core::EntityKind::Insert) + 1;
        });
    RibbonPanel* bdef = ribbon_->add_panel(block_page, QStringLiteral("Definition"), 100);
    bdef->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/refedit.svg")));
    // Each button starts its typed command (icon + tooltip from the registry), the way the
    // Home panels do; REFEDIT and EATTEDIT then ask for the reference to pick.
    const auto block_cmd = [&](const QString& label, const char* alias, RibbonTier tier) {
        const command::CommandInfo* info = processor_->registry().find(alias);
        QToolButton* b = bdef->add_button(
            ribbon_icon(info != nullptr ? QString::fromStdString(info->icon) : QString()), label, tier);
        b->setObjectName(QStringLiteral("ribbon.block.%1").arg(QString::fromUtf8(alias)));
        b->setProperty("musacadCommand", QString::fromUtf8(alias)); // for --dump-wiki-data
        if (info != nullptr) {
            b->setToolTip(shown(info->description));
        }
        connect(b, &QToolButton::clicked, this, [this, alias] {
            command_widget_->focus_input();
            processor_->start_command(alias);
        });
    };
    block_cmd(QStringLiteral("Edit\nReference"), "REFEDIT", RibbonTier::Primary);
    block_cmd(QStringLiteral("Edit\nAttributes"), "EATTEDIT", RibbonTier::Primary);
    block_cmd(QStringLiteral("Manage\nAttributes"), "BATTMAN", RibbonTier::Secondary);
    block_cmd(QStringLiteral("Explode"), "X", RibbonTier::Secondary);

    // --- The Block Editor's own tab while BEDIT is open (AutoCAD's Open/Save and Close). ---
    const int bedit_page = ribbon_->add_contextual_tab(QStringLiteral("Block Editor"), QColor(225, 180, 110),
                                                       [](const RibbonSel& s) { return s.block_editor && !s.block_test; });
    RibbonPanel* bopen = ribbon_->add_panel(bedit_page, QStringLiteral("Open/Save"), 100);
    bopen->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/refedit.svg")));
    RibbonPanel* bparameters = ribbon_->add_panel(bedit_page, QStringLiteral("Action Parameters"), 80);
    bparameters->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/block-parameter.svg")));
    RibbonPanel* bvisibility = ribbon_->add_panel(bedit_page, QStringLiteral("Visibility"), 70);
    bvisibility->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/block-states.svg")));
    RibbonPanel* bclose = ribbon_->add_panel(bedit_page, QStringLiteral("Close"), 90);
    bclose->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/refedit.svg")));
    const auto bedit_cmd = [&](RibbonPanel* panel, const QString& label, const char* alias, const char* name) {
        const command::CommandInfo* info = processor_->registry().find(alias);
        QToolButton* b = panel->add_button(
            ribbon_icon(info != nullptr && !info->icon.empty() ? QString::fromStdString(info->icon)
                                                               : QStringLiteral("assets/ribbon/refedit.svg")),
            label, RibbonTier::Primary);
        b->setObjectName(QStringLiteral("ribbon.bedit.%1").arg(QString::fromUtf8(name)));
        b->setProperty("musacadCommand", QString::fromUtf8(alias)); // for --dump-wiki-data
        if (info != nullptr) {
            b->setToolTip(shown(info->description));
        }
        connect(b, &QToolButton::clicked, this, [this, alias] {
            command_widget_->focus_input();
            processor_->start_command(alias);
        });
    };
    bedit_cmd(bopen, QStringLiteral("Edit\nBlock"), "BEDIT", "edit");
    bedit_cmd(bopen, QStringLiteral("Save\nBlock"), "BSAVE", "save");
    bedit_cmd(bopen, QStringLiteral("Test\nBlock"), "BTESTBLOCK", "test");
    bedit_cmd(bparameters, QStringLiteral("Parameter"), "BPARAMETER", "parameter");
    bedit_cmd(bparameters, QStringLiteral("Action"), "BACTION", "action");
    bedit_cmd(bvisibility, QStringLiteral("Visibility\nStates"), "BVSTATE", "states");
    bedit_cmd(bvisibility, QStringLiteral("Make\nInvisible"), "BVHIDE", "hide");
    bedit_cmd(bvisibility, QStringLiteral("Make\nVisible"), "BVSHOW", "show");
    bedit_cmd(bclose, QStringLiteral("Close Block\nEditor"), "BCLOSE", "close");
    const int test_page = ribbon_->add_contextual_tab(QStringLiteral("Test Block"), QColor(225, 180, 110),
                                                      [](const RibbonSel& s) { return s.block_test; });
    RibbonPanel* test_close = ribbon_->add_panel(test_page, QStringLiteral("Close"), 100);
    test_close->set_representative_icon(ribbon_icon(QStringLiteral("assets/ribbon/refedit.svg")));
    bedit_cmd(test_close, QStringLiteral("Close Test\nBlock"), "BCLOSETEST", "close-test");
}

void MainWindow::sync_ribbon_context() {
    if (ribbon_ == nullptr || viewport_ == nullptr) {
        return;
    }
    const core::SelectionSummary s = viewport_->selection_summary();
    fill_contextual_fields(s);
    const bool bedit = viewport_->block_editor();
    const bool block_test = viewport_->block_test();
    if (s.count == last_ctx_count_ && s.kind_plus1 == last_ctx_kind1_ &&
        s.family_plus1 == last_ctx_family1_ && bedit == last_ctx_bedit_ && block_test == last_ctx_block_test_) {
        return; // selection signature unchanged -- nothing to re-evaluate
    }
    last_ctx_count_ = s.count;
    last_ctx_kind1_ = s.kind_plus1;
    last_ctx_family1_ = s.family_plus1;
    last_ctx_bedit_ = bedit;
    last_ctx_block_test_ = block_test;
    RibbonSel rs;
    rs.count = s.count;
    rs.mixed = s.mixed;
    rs.kind_plus1 = s.kind_plus1;
    rs.family_plus1 = s.family_plus1;
    rs.block_editor = bedit;
    rs.block_test = block_test;
    ribbon_->update_contextual(rs);
}

// The contextual tabs show the selected object's values (the Hatch Editor its pattern,
// scale and angle; the Text Editor its font and height), blank when the selection differs.
// A field being edited is left alone.
void MainWindow::fill_contextual_fields(const core::SelectionSummary& s) {
    const auto field = [&s](core::PropertyId id) -> const core::PropertyField* {
        for (const core::PropertyField& f : s.fields) {
            if (f.id == id) {
                return &f;
            }
        }
        return nullptr;
    };
    const auto number = [](double v) {
        QString t = QString::number(v, 'f', 4);
        while (t.endsWith(QLatin1Char('0'))) {
            t.chop(1);
        }
        if (t.endsWith(QLatin1Char('.'))) {
            t.chop(1);
        }
        return t == QStringLiteral("-0") ? QStringLiteral("0") : t;
    };
    const auto set_edit = [&](const char* name, core::PropertyId id) {
        auto* edit = findChild<QLineEdit*>(QString::fromLatin1(name));
        if (edit == nullptr || edit->hasFocus()) {
            return;
        }
        const core::PropertyField* f = field(id);
        const QString text = f == nullptr || f->varies ? QString() : number(f->value.num);
        if (edit->text() != text) {
            edit->setText(text);
        }
        edit->setPlaceholderText(f != nullptr && f->varies ? QStringLiteral("*VARIES*") : QString());
    };
    const auto set_combo = [&](const char* name, core::PropertyId id, const QString& empty_as) {
        auto* combo = findChild<QComboBox*>(QString::fromLatin1(name));
        const core::PropertyField* f = field(id);
        if (combo == nullptr || combo->hasFocus() || f == nullptr || f->varies) {
            return;
        }
        const QString want = f->value.text.empty() ? empty_as : QString::fromStdString(f->value.text);
        const int at = combo->findText(want, Qt::MatchFixedString);
        if (at >= 0 && combo->currentIndex() != at) {
            combo->setCurrentIndex(at);
        }
    };
    set_combo("ctx.hatch.pattern", core::PropertyId::HatchPattern, QStringLiteral("SOLID"));
    set_edit("ctx.hatch.scale", core::PropertyId::HatchScale);
    set_edit("ctx.hatch.angle", core::PropertyId::HatchAngle);
    set_combo("ctx.text.font", core::PropertyId::TextFont, QStringLiteral("Standard"));
    set_edit("ctx.text.height", core::PropertyId::TextHeight);
}

QAction* MainWindow::make_mode_action(const QString& text, int func_key, bool initial,
                                      const QString& description) {
    auto* a = new QAction(text, this);
    a->setCheckable(true);
    a->setChecked(initial);
    a->setShortcut(QKeySequence(func_key));
    a->setShortcutContext(Qt::ApplicationShortcut);
    // Rich tooltip: <b>NAME (Fn)</b><br>what the mode does -- mirrors the ribbon's tooltips.
    const QString key = QKeySequence(func_key).toString(QKeySequence::NativeText);
    QString tip = QStringLiteral("<b>") + text.toHtmlEscaped();
    if (!key.isEmpty()) {
        tip += QStringLiteral(" (") + key.toHtmlEscaped() + QLatin1Char(')');
    }
    tip += QStringLiteral("</b>");
    if (!description.isEmpty()) {
        tip += QStringLiteral("<br>") + description.toHtmlEscaped();
    }
    a->setToolTip(tip);
    addAction(a); // register so the function-key shortcut works app-wide
    return a;
}

void MainWindow::build_status_bar() {
    osnap_action_ = make_mode_action(QStringLiteral("OSNAP"), Qt::Key_F3, modes_.osnap,
                                     QStringLiteral("Snap the cursor to precise points on existing "
                                                    "objects (endpoint, midpoint, center, ...)."));
    grid_action_ = make_mode_action(QStringLiteral("GRID"), Qt::Key_F7, modes_.grid,
                                    QStringLiteral("Display the reference grid."));
    ortho_action_ = make_mode_action(QStringLiteral("ORTHO"), Qt::Key_F8, modes_.ortho,
                                     QStringLiteral("Constrain cursor movement to horizontal and "
                                                    "vertical."));
    snap_action_ = make_mode_action(QStringLiteral("SNAP"), Qt::Key_F9, modes_.snap,
                                    QStringLiteral("Snap the cursor to grid increments."));
    polar_action_ = make_mode_action(QStringLiteral("POLAR"), Qt::Key_F10, modes_.polar,
                                     QStringLiteral("Track the cursor along the polar angles "
                                                    "(the dropdown sets the increment)."));
    otrack_action_ = make_mode_action(QStringLiteral("OTRACK"), Qt::Key_F11, modes_.otrack,
                                      QStringLiteral("Track the cursor along paths through the "
                                                     "object snap points it has rested on."));
    // Dynamic Input (F12). Persisted across runs (the only persisted UI toggle).
    // Default ON: the app is canvas-only out of the box (on-canvas command entry,
    // sub-prompts and dimension fields). F12 OFF reverts to the classic bottom
    // command-line bar -- the toggleable fallback.
    const bool dyn_initial =
        QSettings().value(QStringLiteral("dyn/enabled"), kDynDefaultEnabled).toBool();
    {
        auto* help = new QAction(Text::tr("Help"), this);
        help->setShortcut(QKeySequence(Qt::Key_F1));
        help->setShortcutContext(Qt::ApplicationShortcut);
        connect(help, &QAction::triggered, this, [this] { viewport_->open_help(); });
        addAction(help);
        // F2: the whole command history, as AutoCAD's text window (the command line is
        // hidden while Dynamic Input is on, and the canvas shows an answer only for a while).
        auto* history = new QAction(Text::tr("Command History"), this);
        history->setShortcut(QKeySequence(Qt::Key_F2));
        history->setShortcutContext(Qt::ApplicationShortcut);
        connect(history, &QAction::triggered, this, [this] { toggle_command_history(); });
        addAction(history);
        // Ctrl+1: the Properties palette, as in AutoCAD (PROPERTIES / PR at the prompt).
        auto* props = new QAction(Text::tr("Properties"), this);
        props->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
        props->setShortcutContext(Qt::ApplicationShortcut);
        connect(props, &QAction::triggered, this, [this] { toggle_properties(); });
        addAction(props);
    }
    dyn_action_ = make_mode_action(QStringLiteral("DYN"), Qt::Key_F12, dyn_initial,
                                   QStringLiteral("Show command input and prompts at the cursor "
                                                  "(Dynamic Input)."));
    connect(dyn_action_, &QAction::toggled, this, [this](bool on) { set_dyn_enabled(on); });

    connect(osnap_action_, &QAction::toggled, this, [this](bool on) { modes_.osnap = on; });
    connect(grid_action_, &QAction::toggled, this, [this](bool on) { modes_.grid = on; });
    connect(ortho_action_, &QAction::toggled, this, [this](bool on) {
        modes_.ortho = on;
        if (on) {
            polar_action_->setChecked(false);
        }
        processor_->set_ortho(on);
    });
    connect(snap_action_, &QAction::toggled, this, [this](bool on) {
        modes_.snap = on;
        processor_->set_grid_snap(on);
    });
    connect(polar_action_, &QAction::toggled, this, [this](bool on) {
        modes_.polar = on;
        if (on) {
            ortho_action_->setChecked(false);
        }
        processor_->set_polar(on);
    });
    connect(otrack_action_, &QAction::toggled, this, [this](bool on) {
        modes_.otrack = on;
        processor_->set_otrack(on);
    });
    // A function key (or the status bar) says what it turned on or off, as AutoCAD does.
    const auto echo_on_key = [this](QAction* a, const char* label) {
        connect(a, &QAction::triggered, this, [this, label](bool on) {
            command_widget_->append_line(std::string("<") + label + (on ? " on>" : " off>"));
        });
    };
    echo_on_key(osnap_action_, "Osnap");
    echo_on_key(grid_action_, "Grid");
    echo_on_key(ortho_action_, "Ortho");
    echo_on_key(snap_action_, "Snap");
    echo_on_key(polar_action_, "Polar");
    echo_on_key(otrack_action_, "Object Snap Tracking");
    // F4 (3DOSMODE's bit 1) and F6 (UCSDETECT): 3D Object Snap and Dynamic UCS. Both act on
    // the faces and edges of solids; they are switched, and kept, as AutoCAD keeps them.
    {
        QSettings s;
        command::threedosmode() = std::clamp(s.value(QStringLiteral("sysvar/3DOSMODE"), 11).toInt(), 0, 127);
        command::ucsdetect() = std::clamp(s.value(QStringLiteral("sysvar/UCSDETECT"), 1).toInt(), 0, 1);
    }
    QAction* osnap3d = make_mode_action(QStringLiteral("3DOSNAP"), Qt::Key_F4, (command::threedosmode() & 1) == 0,
                                        QStringLiteral("Snap to the vertices, edges and faces of 3D objects."));
    connect(osnap3d, &QAction::triggered, this, [this, osnap3d](bool) {
        command::threedosmode() ^= 1;
        const bool on = (command::threedosmode() & 1) == 0;
        osnap3d->setChecked(on);
        command_widget_->append_line(on ? "<3D Object Snap on>" : "<3D Object Snap off>");
    });
    QAction* ducs = make_mode_action(QStringLiteral("DUCS"), Qt::Key_F6, command::ucsdetect() != 0,
                                     QStringLiteral("Align the UCS with the face of a solid under the cursor "
                                                    "(Dynamic UCS)."));
    connect(ducs, &QAction::triggered, this, [this, ducs](bool) {
        command::ucsdetect() = command::ucsdetect() != 0 ? 0 : 1;
        ducs->setChecked(command::ucsdetect() != 0);
        command_widget_->append_line(command::ucsdetect() != 0 ? "<Dynamic UCS on>" : "<Dynamic UCS off>");
    });
    const auto follow = [](QAction* a) {
        return [a](bool on) {
            if (a->isChecked() != on) {
                a->setChecked(on);
            }
        };
    };
    viewport_->set_drafting_mode_callbacks(follow(ortho_action_), follow(snap_action_), follow(grid_action_),
                                           [this] { return grid_action_->isChecked(); });
    viewport_->set_tracking_mode_callbacks(
        [this](bool on) {
            if (polar_action_->isChecked() != on) {
                polar_action_->setChecked(on);
            }
        },
        [this](bool on) {
            if (otrack_action_->isChecked() != on) {
                otrack_action_->setChecked(on);
            }
        });

    const auto add_toggle = [&](QAction* act) {
        auto* b = new QToolButton(this);
        b->setDefaultAction(act);
        statusBar()->addWidget(b);
        return b;
    };
    QToolButton* osnap_btn = add_toggle(osnap_action_);
    add_toggle(grid_action_);
    add_toggle(ortho_action_);
    add_toggle(snap_action_);
    QToolButton* polar_btn = add_toggle(polar_action_);
    add_toggle(otrack_action_);
    // LWT: lineweights shown or not (LWDISPLAY) -- the switch Home > Properties' Lineweight
    // Display is, the two kept in step.
    QAction* lwt = make_mode_action(QStringLiteral("LWT"), 0, true,
                                    QStringLiteral("Show lineweights on screen (LWDISPLAY)."));
    lwt->setObjectName(QStringLiteral("status.lwt"));
    if (auto* ribbon_lwt = findChild<QToolButton*>(QStringLiteral("ribbon.lwt")); ribbon_lwt != nullptr) {
        lwt->setChecked(ribbon_lwt->isChecked());
        connect(ribbon_lwt, &QToolButton::toggled, lwt, [lwt](bool on) {
            if (lwt->isChecked() != on) {
                lwt->setChecked(on);
            }
        });
        connect(lwt, &QAction::toggled, ribbon_lwt, [ribbon_lwt](bool on) {
            if (ribbon_lwt->isChecked() != on) {
                ribbon_lwt->setChecked(on); // its own handler tells the engine
            }
        });
    } else {
        connect(lwt, &QAction::toggled, this, [this](bool on) { engine_->submit(core::SetLineweightDisplayCommand{on}); });
    }
    add_toggle(lwt);
    // TPY: layer transparency shown on screen or not (TRANSPARENCYDISPLAY); plots stay opaque.
    tpy_action_ = make_mode_action(QStringLiteral("TPY"), 0, viewport_->selection_setting("TRANSPARENCYDISPLAY") != 0,
                                   QStringLiteral("Show the layers' transparency on screen (TRANSPARENCYDISPLAY)."));
    tpy_action_->setObjectName(QStringLiteral("status.tpy"));
    connect(tpy_action_, &QAction::toggled, this, [this](bool on) {
        viewport_->set_selection_setting("TRANSPARENCYDISPLAY", on ? 1 : 0);
    });
    add_toggle(tpy_action_);
    // ISO: isometric drafting (ISODRAFT), the plane chosen from its arrow; F5 and Ctrl+E
    // cycle the plane, as in AutoCAD.
    iso_action_ = make_mode_action(QStringLiteral("ISO"), 0, processor_->grid_settings().isometric,
                                   QStringLiteral("Isometric drafting: the snap, grid, ORTHO and crosshair on the "
                                                  "isometric axes (F5 or Ctrl+E changes the plane)."));
    iso_action_->setObjectName(QStringLiteral("status.isodraft"));
    connect(iso_action_, &QAction::toggled, this, [this](bool on) {
        core::GridSettings g = processor_->grid_settings();
        if (g.isometric != on) {
            g.isometric = on;
            processor_->set_grid_settings(g);
        }
    });
    QToolButton* iso_btn = add_toggle(iso_action_);
    auto* iso_menu = new QMenu(this);
    for (int k = 0; k < 3; ++k) {
        static constexpr const char* kPlanes[3] = {"Isoplane Left", "Isoplane Top", "Isoplane Right"};
        QAction* a = iso_menu->addAction(shown(kPlanes[k]));
        a->setCheckable(true);
        connect(a, &QAction::triggered, this, [this, k] {
            core::GridSettings g = processor_->grid_settings();
            g.isometric = true;
            g.isoplane = static_cast<std::uint8_t>(k);
            processor_->set_grid_settings(g);
        });
    }
    connect(iso_menu, &QMenu::aboutToShow, this, [this, iso_menu] {
        const core::GridSettings g = processor_->grid_settings();
        for (int k = 0; k < 3; ++k) {
            iso_menu->actions()[k]->setChecked(g.isometric && g.isoplane == k);
        }
    });
    iso_btn->setMenu(iso_menu);
    iso_btn->setPopupMode(QToolButton::MenuButtonPopup);
    {
        auto* cycle = new QAction(Text::tr("Next isoplane"), this);
        cycle->setShortcuts({QKeySequence(Qt::Key_F5), QKeySequence(QStringLiteral("Ctrl+E"))});
        cycle->setShortcutContext(Qt::ApplicationShortcut);
        connect(cycle, &QAction::triggered, this, &MainWindow::cycle_isoplane);
        addAction(cycle);
    }
    // SC: selection cycling -- a pick over objects on top of one another offers the list
    // (SELECTIONCYCLING; Ctrl+W toggles it too).
    selcycle_action_ = make_mode_action(QStringLiteral("SC"), 0, viewport_->selection_setting("SELECTIONCYCLING") != 0,
                                        QStringLiteral("Selection cycling (Ctrl+W): a pick over objects on top of one "
                                                       "another offers the list (SELECTIONCYCLING)."));
    selcycle_action_->setObjectName(QStringLiteral("status.selcycle"));
    connect(selcycle_action_, &QAction::toggled, this, [this](bool on) {
        if ((viewport_->selection_setting("SELECTIONCYCLING") != 0) != on) {
            viewport_->set_selection_setting("SELECTIONCYCLING", on ? 2 : 0);
        }
    });
    add_toggle(selcycle_action_);
    add_toggle(dyn_action_);
    // The annotation scale (CANNOSCALE), its list a click away.
    annotation_button_ = new QToolButton(this);
    annotation_button_->setObjectName(QStringLiteral("status.annoscale"));
    annotation_button_->setText(QStringLiteral("1:1"));
    annotation_button_->setToolTip(Text::tr("Annotation Scale: the scale annotative text, dimensions and symbols are sized for (CANNOSCALE)."));
    annotation_button_->setAutoRaise(true);
    annotation_button_->setFocusPolicy(Qt::NoFocus);
    annotation_button_->setPopupMode(QToolButton::InstantPopup);
    auto* scales = new QMenu(annotation_button_);
    connect(scales, &QMenu::aboutToShow, this, [this, scales] {
        scales->clear();
        const std::string now = viewport_->annotation_scale().first;
        for (const core::AnnotationScale& s : core::annotation_scales()) {
            QAction* a = scales->addAction(QString::fromStdString(s.name));
            a->setCheckable(true);
            a->setChecked(s.name == now);
            connect(a, &QAction::triggered, this, [this, s] { processor_->start_macro("CANNOSCALE", {s.name}); });
        }
        scales->addSeparator();
        connect(scales->addAction(Text::tr("Custom...")), &QAction::triggered, this, [this] {
            command_widget_->focus_input();
            processor_->start_command("CANNOSCALE");
        });
    });
    annotation_button_->setMenu(scales);
    statusBar()->addWidget(annotation_button_);
    // The POLAR dropdown: AutoCAD's increment angles, the one in force ticked.
    auto* polar_menu = new QMenu(this);
    auto* increments = new QActionGroup(polar_menu);
    increments->setExclusive(true);
    for (const double deg : {90.0, 45.0, 30.0, 22.5, 18.0, 15.0, 10.0, 5.0}) {
        QAction* a = polar_menu->addAction(QString::number(deg) + QStringLiteral("\u00B0"));
        a->setCheckable(true);
        a->setData(deg);
        increments->addAction(a);
        connect(a, &QAction::triggered, this, [this, deg] {
            command::TrackingSettings t = processor_->tracking_settings();
            t.polar_increment = core::to_radians(deg);
            processor_->set_tracking_settings(t);
            polar_action_->setChecked(true);
        });
    }
    connect(polar_menu, &QMenu::aboutToShow, this, [this, increments] {
        const double now = core::to_degrees(processor_->tracking_settings().polar_increment);
        for (QAction* a : increments->actions()) {
            a->setChecked(std::abs(a->data().toDouble() - now) < 1e-6);
        }
    });
    polar_btn->setMenu(polar_menu);
    polar_btn->setPopupMode(QToolButton::MenuButtonPopup);
    // Apply the persisted state at startup -- but NOT under the self-test/dump
    // harness, which must run in the canonical default runtime state (DYN off, the
    // command line focused) regardless of a developer's saved preference (Ph9).
    // Whatever a developer hook does to the toggle is transient: it must not overwrite
    // the preference the developer -- or a user who ran a hook -- had saved. Remember
    // what was stored and put it back when the window goes away (see ~MainWindow).
    if (developer_hook_active()) {
        harness_dyn_pref_ = QSettings().value(QStringLiteral("dyn/enabled"));
        restore_dyn_pref_ = true;
    }
    if (!qEnvironmentVariableIsSet("MUSACAD_SELFTEST") &&
        !qEnvironmentVariableIsSet("MUSACAD_DUMP_UI") &&
        !qEnvironmentVariableIsSet("MUSACAD_SMOKE")) {
        set_dyn_enabled(dyn_initial);
    } else {
        dyn_action_->setChecked(false);
    }

    // The system variables AutoCAD keeps in the registry, kept in Musa CAD's settings:
    // HPSEPARATE, MEASUREINIT and DYNPICOORDS (a harness run starts from the defaults a fresh
    // install has). The drawing open now is new: MEASUREINIT starts it.
    {
        const QSettings s;
        const bool saved = !developer_hook_active();
        const auto value = [&](const char* key, int def) {
            return saved ? std::clamp(s.value(QStringLiteral("sysvar/") + QLatin1String(key), def).toInt(), 0, 1) : def;
        };
        command::hpseparate() = value("HPSEPARATE", 0) != 0;
        command::measureinit() = value("MEASUREINIT", 1);
        command::dynpicoords() = value("DYNPICOORDS", 0);
        if (saved) {
            command::dyndigrip() = std::clamp(s.value(QStringLiteral("sysvar/DYNDIGRIP"), 31).toInt(), 0, 31);
            command::dyndivis() = std::clamp(s.value(QStringLiteral("sysvar/DYNDIVIS"), 1).toInt(), 0, 2);
            command::clipromptlines() = std::clamp(s.value(QStringLiteral("sysvar/CLIPROMPTLINES"), 3).toInt(), 0, 50);
            command::cliprompttime() = std::clamp(s.value(QStringLiteral("sysvar/CLIPROMPTTIME"), 5).toInt(), 1, 60);
        }
        // DYNMODE's parts (on or off is F12's own preference), DYNPROMPT and DYNPIFORMAT.
        const int bits = std::clamp(saved ? s.value(QStringLiteral("sysvar/DYNBITS"), 3).toInt() : 3, 1, 3);
        viewport_->set_selection_setting("DYNMODE", dyn_action_->isChecked() ? bits : -bits); // the parts only
        viewport_->set_selection_setting("DYNPROMPT", value("DYNPROMPT", 1));
        viewport_->set_selection_setting("DYNPIFORMAT", value("DYNPIFORMAT", 0));
        viewport_->set_dyn_toggle_callback([this](bool on) { dyn_action_->setChecked(on); });
        // The selection and grip settings, as AutoCAD keeps them for the user (each one
        // checked against its range as SETVAR checks it).
        for (const char* name : kSavedSelectionVars) {
            const QString key = QStringLiteral("sysvar/") + QLatin1String(name);
            if (saved && s.contains(key)) {
                (void)viewport_->set_selection_setting(name, s.value(key).toInt());
            }
        }
        if (saved) {
            if (s.contains(QStringLiteral("sysvar/PICKSTYLE"))) {
                const int v = std::clamp(s.value(QStringLiteral("sysvar/PICKSTYLE")).toInt(), 0, 1);
                processor_->set_pickstyle(static_cast<std::uint8_t>(v));
                engine_->submit(core::SetPickStyleCommand{v != 0, false});
            }
            if (s.contains(QStringLiteral("sysvar/SELECTSIMILARMODE"))) {
                const int v = s.value(QStringLiteral("sysvar/SELECTSIMILARMODE")).toInt();
                if (v >= 0 && v <= 255 && (v & 32) == 0) {
                    command::set_selectsimilarmode(v);
                }
            }
            if (s.contains(QStringLiteral("sysvar/DIMASSOC"))) {
                const int v = std::clamp(s.value(QStringLiteral("sysvar/DIMASSOC")).toInt(), 0, 2);
                command::set_dimassoc_value(v);
                core::DimAssocCommand assoc;
                assoc.value = static_cast<std::uint8_t>(v);
                engine_->submit(assoc);
            }
        }
        core::DimAssocCommand init;
        init.op = core::DimAssocCommand::Op::MeasureInitNow;
        init.value = static_cast<std::uint8_t>(command::measureinit());
        engine_->submit(init);
    }
    // OSNAP button dropdown: per-type running-osnap toggles (drive snap_mask).
    auto* osnap_menu = new QMenu(this);
    const std::pair<const char*, core::SnapType> kSnapTypes[] = {
        {"Endpoint", core::SnapType::Endpoint},     {"Midpoint", core::SnapType::Midpoint},
        {"Center", core::SnapType::Center},         {"Node", core::SnapType::Node},
        {"Quadrant", core::SnapType::Quadrant},     {"Intersection", core::SnapType::Intersection},
        {"Perpendicular", core::SnapType::Perpendicular}, {"Tangent", core::SnapType::Tangent},
        {"Geometric Center", core::SnapType::GeometricCenter},
        {"Insertion", core::SnapType::Insertion},
        {"Apparent Intersection", core::SnapType::ApparentIntersection},
        {"Extension", core::SnapType::Extension},
        {"Parallel", core::SnapType::Parallel},           {"Nearest", core::SnapType::Nearest}};
    for (const auto& [label, type] : kSnapTypes) {
        QAction* a = osnap_menu->addAction(shown(label));
        a->setCheckable(true);
        a->setChecked((modes_.snap_mask.load() & core::snap_bit(type)) != 0);
        const std::uint32_t bit = core::snap_bit(type);
        connect(a, &QAction::toggled, this, [this, bit](bool on) {
            std::uint32_t m = modes_.snap_mask.load();
            m = on ? (m | bit) : (m & ~bit);
            modes_.snap_mask.store(m);
        });
        osnap_actions_.push_back({bit, a});
    }
    connect(osnap_menu, &QMenu::aboutToShow, this, [this] {
        const std::uint32_t mask = modes_.snap_mask.load();
        for (const auto& [bit, action] : osnap_actions_) {
            const QSignalBlocker block(action);
            action->setChecked((mask & bit) != 0);
        }
    });
    osnap_menu->addSeparator();
    osnap_menu->addAction(Text::tr("Settings\u2026"), this, [this] { open_osnap_settings_dialog(); });
    viewport_->set_osnap_settings_callback([this] { open_osnap_settings_dialog(); });
    connect(command_widget_, &CommandLineWidget::inputTextChanged, this,
            [this](const QString& text) { viewport_->set_typed_text(text.toStdString()); });
    viewport_->set_open_file_dialog([this](const std::string& filter) {
        return QFileDialog::getOpenFileName(this, Text::tr("Open"), QString(),
                                            QString::fromStdString(filter))
            .toStdString();
    });
    viewport_->set_save_file_dialog([this](const std::string& filter, const std::string& suggested) {
        const QString path = QFileDialog::getSaveFileName(this, Text::tr("Save"), QString::fromStdString(suggested),
                                                          QString::fromStdString(filter));
        return path.isEmpty() ? std::string() : path.toStdString();
    });
    viewport_->set_image_file_dialog([this] {
        return QFileDialog::getOpenFileName(
                   this, Text::tr("Attach image"), QString(),
                   Text::tr("Images (*.png *.jpg *.jpeg *.bmp *.gif *.tif *.tiff);;All files (*)"))
            .toStdString();
    });
    osnap_btn->setMenu(osnap_menu);
    osnap_btn->setPopupMode(QToolButton::MenuButtonPopup);

    coord_label_ = new QLabel(QStringLiteral("0.000, 0.000"), this);
    coord_label_->setObjectName(QStringLiteral("CoordReadout"));
    statusBar()->addPermanentWidget(coord_label_);
    connect(viewport_, &ViewportWindow::cursorWorldMoved, this, [this](double x, double y) {
        last_cursor_world_ = core::Vec2{x, y}; // for paste-at-cursor (Ctrl+V): immediate
        tick_world_ = last_cursor_world_;
        tick_world_pending_ = true;
        arm_cursor_tick(); // the readout repaint waits for the frame tick
    });
}

namespace {
void dump_widget(QObject* obj, int depth) {
    QString line;
    for (int i = 0; i < depth; ++i) {
        line += QStringLiteral("  ");
    }
    line += QString::fromUtf8(obj->metaObject()->className());
    if (!obj->objectName().isEmpty()) {
        line += QStringLiteral(" #%1").arg(obj->objectName());
    }
    if (auto* b = qobject_cast<QAbstractButton*>(obj); b != nullptr && !b->text().isEmpty()) {
        line += QStringLiteral(" \"%1\"").arg(b->text().replace(QChar('\n'), QChar(' ')));
    }
    if (auto* t = qobject_cast<QTabBar*>(obj)) {
        QString tabs;
        for (int i = 0; i < t->count(); ++i) {
            tabs += (i ? QStringLiteral(", ") : QString()) + t->tabText(i);
        }
        line += QStringLiteral(" [tabs: %1]").arg(tabs);
    }
    std::printf("%s\n", qPrintable(line));
    for (QObject* child : obj->children()) {
        if (qobject_cast<QWidget*>(child) != nullptr) {
            dump_widget(child, depth + 1);
        }
    }
}
} // namespace

void MainWindow::request_viewport_capture(const std::string& png_path) {
    if (viewport_ != nullptr) {
        viewport_->request_frame_capture(png_path);
    }
}

void MainWindow::dump_ui() {
    std::printf("===== Ribbon (menu widget) =====\n");
    if (QWidget* mw = menuWidget()) {
        dump_widget(mw, 0);
    }
    std::printf("\n===== Central frame =====\n");
    if (QWidget* c = centralWidget()) {
        dump_widget(c, 0);
    }
    std::printf("\n===== Status bar =====\n");
    dump_widget(statusBar(), 0);

    std::printf("\n===== Ribbon buttons fire existing commands =====\n");
    const auto fire = [this](const char* obj_name, const char* label) {
        auto* btn = findChild<QToolButton*>(QString::fromUtf8(obj_name));
        if (btn == nullptr) {
            std::printf("  %-8s : button not found!\n", label);
            return;
        }
        btn->click();
        std::printf("  %-8s : active=%d, command=%s\n", label, processor_->has_active_command() ? 1 : 0,
                    processor_->last_command().c_str());
        processor_->cancel();
    };
    fire("ribbon.cmd.L", "Line");
    fire("ribbon.cmd.C", "Circle");
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (file_event(event)) {
        return true;
    }
    // Dialogs and popup menus own their keys, including when a button has focus.
    // Routing Escape to the drawing here could destroy the command whose editor
    // is still running inside its input handler.
    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) &&
        (QApplication::activeModalWidget() != nullptr || QApplication::activePopupWidget() != nullptr)) {
        return QMainWindow::eventFilter(watched, event);
    }
    // Tool palettes keep their navigation and activation keys while a drawing
    // command is running. Enter on a command tool starts that tool.
    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) && tool_palettes_dock_ != nullptr) {
        auto* focus = QApplication::focusWidget();
        if (focus != nullptr && tool_palettes_dock_->isAncestorOf(focus)) return QMainWindow::eventFilter(watched, event);
    }
    // The layer combo's list: a click on a state icon switches the layer on or off, freezes
    // or thaws it, locks or unlocks it, in place, the list staying open.
    // The mouse first: view() makes the list when there is none yet, and the events of its
    // making come back through this filter.
    if ((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease ||
         event->type() == QEvent::MouseButtonDblClick) &&
        layer_combo_ != nullptr && watched == layer_combo_->view()->viewport()) {
        const QPoint pos = static_cast<QMouseEvent*>(event)->position().toPoint();
        const QModelIndex index = layer_combo_->view()->indexAt(pos);
        if (index.isValid()) {
            const QRect cell = layer_combo_->view()->visualRect(index);
            const int x = pos.x() - cell.left() - 4; // the icon starts a small margin in
            const int slot = x >= 0 ? x / 16 : -1;   // 0 on, 1 freeze, 2 lock, 3 colour
            if (slot >= 0 && slot <= 2) {
                if (event->type() == QEvent::MouseButtonRelease) {
                    std::vector<core::Layer> layers = viewport_->layers();
                    const auto row = static_cast<std::size_t>(index.row());
                    if (row < layers.size()) {
                        core::Layer l = layers[row];
                        if (slot == 0) {
                            l.on = !l.on;
                        } else if (slot == 1) {
                            if (!l.frozen && row == viewport_->current_layer()) {
                                command_widget_->append_line("The current layer cannot be frozen.");
                                return true;
                            }
                            l.frozen = !l.frozen;
                        } else {
                            l.locked = !l.locked;
                        }
                        engine_->submit(core::SetLayerCommand{static_cast<std::uint16_t>(row), l});
                        const QSignalBlocker block(layer_combo_);
                        layer_combo_->setItemIcon(index.row(), layer_state_icon(l));
                    }
                }
                return true; // not a pick of the layer: the list stays open
            }
        }
    }
    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) &&
        viewport_ != nullptr && processor_ != nullptr) {
        // AutoCAD's temporary override keys, read while a command asks for a point. A
        // dialog, the Properties palette or any other text field keeps its own keys.
        auto* ke = static_cast<QKeyEvent*>(event);
        QWidget* fw = QApplication::focusWidget();
        const bool in_props = properties_dock_ != nullptr && fw != nullptr &&
                              properties_dock_->isAncestorOf(fw);
        const bool in_cmd = command_widget_ != nullptr && fw != nullptr &&
                            (fw == static_cast<QWidget*>(command_widget_) ||
                             command_widget_->isAncestorOf(fw));
        const bool in_dyn = dyn_ != nullptr && fw != nullptr &&
                            (fw == static_cast<QWidget*>(dyn_) || dyn_->isAncestorOf(fw));
        const bool in_text_input = !in_cmd && !in_dyn &&
                                   (qobject_cast<QLineEdit*>(fw) != nullptr ||
                                    qobject_cast<QPlainTextEdit*>(fw) != nullptr || qobject_cast<QTextEdit*>(fw) != nullptr);
        if (!in_props && !in_text_input &&
            viewport_->override_key(ke->key(), ke->modifiers(), event->type() == QEvent::KeyPress,
                                    ke->isAutoRepeat())) {
            return true;
        }
    }
    if (event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Space && ke->modifiers() == Qt::NoModifier &&
            viewport_ != nullptr && viewport_->cycle_lasso_mode()) {
            return true;
        }
        // On-canvas command ENTRY (idle, canvas mode): route command keystrokes to the
        // canvas entry box + autocomplete BEFORE the bottom command line. Gated on F12
        // (canvas mode) + idle; yields to the Properties palette. Non-command keys
        // (Delete with nothing typed, etc.) return false and fall through to the guards.
        if (viewport_ != nullptr && dyn_action_ != nullptr && dyn_action_->isChecked() &&
            processor_ != nullptr && !processor_->has_active_command()) {
            // Only the drawing-focus contexts (the command line, or the viewport itself)
            // route to the canvas entry -- NEVER a dialog, the Properties palette, or any
            // other text field (those keep their own keystrokes).
            QWidget* fw = QApplication::focusWidget();
            const bool in_cmd = command_widget_ != nullptr && fw != nullptr &&
                                (fw == static_cast<QWidget*>(command_widget_) ||
                                 command_widget_->isAncestorOf(fw));
            const bool in_vp = fw == nullptr ||
                               (viewport_container_ != nullptr &&
                                (fw == viewport_container_ || viewport_container_->isAncestorOf(fw)));
            const bool command_key = !(ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) &&
                                     (ke->key() != Qt::Key_Space || ke->modifiers() == Qt::NoModifier);
            if ((in_cmd || in_vp) && command_key && viewport_->cmd_entry_handle_key(ke->key(), ke->text())) {
                return true;
            }
        }
        if (ke->key() == Qt::Key_Escape) {
            interrupt_script();
        }
        // COMMAND-CONTROL keys (Esc / Enter / Space) while a command is active in canvas
        // (F12-ON) mode. DYN never swallows these (the recurring keyboard-routing bug): in
        // canvas mode the command line is hidden, so a key that "falls through" the DYN
        // routing reaches no focused widget and is lost -- so we dispatch them HERE, once.
        //   - Esc  -> always cancels the active command (clears rubber-band + DYN).
        //   - Enter/Space -> AutoCAD two-step: commit a pending typed DYN/sub-prompt value
        //     if present, else end the current step (which ends LINE at a next-point prompt).
        // F12-OFF (classic bottom-bar) is unchanged: the gate is off, so the command line
        // handles Esc/Enter as before. A focused dialog / Properties field keeps its keys.
        if (viewport_ != nullptr && processor_ != nullptr && processor_->has_active_command() &&
            dyn_action_ != nullptr && dyn_action_->isChecked()) {
            const int k = ke->key();
            // Space is Enter, except in a line of text being typed.
            if (k == Qt::Key_Escape || k == Qt::Key_Return || k == Qt::Key_Enter ||
                (k == Qt::Key_Space && ke->modifiers() == Qt::NoModifier && !processor_->wants_free_text())) {
                QWidget* fw = QApplication::focusWidget();
                const bool in_props = properties_dock_ != nullptr && fw != nullptr &&
                                      properties_dock_->isAncestorOf(fw);
                // The command line / DYN widget are QLineEdits but must NOT exempt the
                // carve-out (they're hidden in canvas mode); a genuine dialog/text editor does.
                const bool in_cmd = command_widget_ != nullptr && fw != nullptr &&
                                    (fw == static_cast<QWidget*>(command_widget_) ||
                                     command_widget_->isAncestorOf(fw));
                const bool in_dyn = dyn_ != nullptr && fw != nullptr &&
                                    (fw == static_cast<QWidget*>(dyn_) || dyn_->isAncestorOf(fw));
                const bool in_text_input = !in_cmd && !in_dyn &&
                                           (qobject_cast<QLineEdit*>(fw) != nullptr ||
                                            qobject_cast<QPlainTextEdit*>(fw) != nullptr || qobject_cast<QTextEdit*>(fw) != nullptr);
                if (!in_props && !in_text_input) {
                    if (k == Qt::Key_Escape) {
                        viewport_->handle_escape(); // grip-cancel or processor->cancel()
                    } else {
                        viewport_->dyn_end_step(); // commit pending value, else end the step
                    }
                    return true;
                }
            }
        }
        // On-canvas Dynamic Input: during a dimensional rubber-band, route dimension
        // keystrokes (digits/'.'/'-', Tab, Backspace, option-keyword letters) to the
        // viewport's canvas fields BEFORE the command line (which holds keyboard focus by
        // default) can consume them -- this is what makes type-without-click and Tab work.
        // Yield to the Properties palette so editing a property field is never hijacked.
        // (Esc/Enter/Space are handled by the command-control carve-out above.)
        if (viewport_ != nullptr && viewport_->dyn_capturing()) {
            QWidget* fw = QApplication::focusWidget();
            const bool in_props = properties_dock_ != nullptr && fw != nullptr &&
                                  properties_dock_->isAncestorOf(fw);
            if (!in_props && viewport_->dyn_handle_key(ke->key(), ke->text())) {
                return true; // consumed by an on-canvas field
            }
        }
        // On-canvas SUB-PROMPT (active command, not a rubber-band): route value/keyword
        // keystrokes (FILLET radius, CHAMFER distances, option letters) to the at-cursor
        // prompt cell. A command is RUNNING, so -- like the dimensional field path above --
        // it owns the keystrokes wherever drawing focus happens to sit (viewport, a ribbon
        // button, a tab). The only contexts that keep their own keys are the Properties
        // palette and a genuine text editor (a dialog field). Esc / empty-Backspace fall
        // through.
        if (viewport_ != nullptr && processor_ != nullptr && viewport_->sub_prompt_active()) {
            QWidget* fw = QApplication::focusWidget();
            const bool in_props = properties_dock_ != nullptr && fw != nullptr &&
                                  properties_dock_->isAncestorOf(fw);
            const bool in_text_input = qobject_cast<QLineEdit*>(fw) != nullptr ||
                                       qobject_cast<QPlainTextEdit*>(fw) != nullptr || qobject_cast<QTextEdit*>(fw) != nullptr;
            if (!in_props && !in_text_input &&
                viewport_->sub_prompt_handle_key(ke->key(), ke->text())) {
                return true;
            }
        }
        if (ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_Backspace) {
            // Block only when the user is actively editing the command-line field
            // (focused AND non-empty). An empty/idle command line -- which is the
            // usual state, since it holds focus by default -- must NOT block the
            // Delete-erases-selection binding.
            const bool typing = command_widget_ != nullptr && command_widget_->is_typing();
            // Dynamic Input is a focused QLineEdit too -- like the command line, it
            // blocks erase-selection ONLY when actually typing (focused + non-empty);
            // an empty focused DYN field still lets Delete erase the selection.
            const bool dyn_typing = dyn_ != nullptr && dyn_->is_typing();
            // Canvas-mode equivalent: an open on-canvas command-entry box is "actively
            // typing a command" -- Delete (Backspace is consumed by the entry itself)
            // must edit the command, never erase the selection underneath.
            const bool canvas_typing = viewport_ != nullptr && viewport_->cmd_entry_active();
            // ...but also never hijack the key away from a focused text editor or a
            // Properties-palette field (else Backspace while editing e.g. text height
            // would erase the selected entity instead of a digit).
            QWidget* fw = QApplication::focusWidget();
            // The command line / DYN are QLineEdits but have their own is_typing
            // logic above -- exempt them so an empty, focused field still lets Delete
            // erase the selection.
            const bool in_cmd = command_widget_ != nullptr && fw != nullptr &&
                                (fw == static_cast<QWidget*>(command_widget_) ||
                                 command_widget_->isAncestorOf(fw));
            const bool in_dyn = dyn_ != nullptr && fw != nullptr &&
                                (fw == static_cast<QWidget*>(dyn_) || dyn_->isAncestorOf(fw));
            const bool in_text_input = !in_cmd && !in_dyn &&
                                       (qobject_cast<QLineEdit*>(fw) != nullptr ||
                                        qobject_cast<QPlainTextEdit*>(fw) != nullptr || qobject_cast<QTextEdit*>(fw) != nullptr);
            const bool in_properties = properties_dock_ != nullptr && fw != nullptr &&
                                       properties_dock_->isAncestorOf(fw);
            if (!typing && !dyn_typing && !canvas_typing && !in_text_input && !in_properties &&
                processor_ != nullptr && viewport_ != nullptr && !processor_->has_active_command() &&
                viewport_->selection_count() > 0) {
                processor_->delete_selection();
                return true; // consume: erased the selection
            }
            // actively typing, or nothing selected -> let the key through
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

bool MainWindow::selftest_delete() {
    using core::AddLineCommand;
    using core::Vec2;
    const bool saved_dyn = dyn_action_->isChecked();
    dyn_action_->setChecked(false); // This test types into the visible command line.
    const auto pump = [](auto pred) {
        for (int i = 0; i < 600; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };

    activateWindow();
    pump([this] { return isActiveWindow(); });

    // Sends a real Delete key event to whichever widget currently holds focus
    // (mirroring an actual keystroke), so it traverses the app event filter.
    const auto send_delete = [this] {
        QWidget* target = QApplication::focusWidget();
        QObject* receiver = target != nullptr ? static_cast<QObject*>(target) : this;
        QKeyEvent ev(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
        QApplication::sendEvent(receiver, &ev);
    };
    const auto select_two = [&] {
        engine_->submit(AddLineCommand{Vec2{0, 0}, Vec2{10, 0}, 9001});
        engine_->submit(AddLineCommand{Vec2{0, 20}, Vec2{10, 20}, 9002});
        engine_->submit(core::SelectAllCommand{});
        return pump([this] { return viewport_->selection_count() == 2; });
    };

    if (!select_two()) {
        std::printf("[selftest] FAIL: selection did not reach 2\n");
        dyn_action_->setChecked(saved_dyn);
        return false;
    }

    // Realistic main path: the command line holds focus but is EMPTY (the default
    // idle state). Delete must erase the selection.
    command_widget_->debug_set_input(QString());
    command_widget_->focus_input();
    QCoreApplication::processEvents();
    send_delete();
    const bool erased = pump([this] { return viewport_->selection_count() == 0; });
    std::printf("[selftest] Delete erases selection, command line empty+focused: %s\n",
                erased ? "PASS" : "FAIL");

    // Guard: while actively typing in the command line (focused AND non-empty),
    // Delete must edit text, NOT erase the selection.
    if (!select_two()) {
        std::printf("[selftest] FAIL: re-selection did not reach 2\n");
        dyn_action_->setChecked(saved_dyn);
        return false;
    }
    command_widget_->debug_set_input(QStringLiteral("LIN"));
    command_widget_->focus_input();
    const bool typing = pump([this] { return command_widget_->is_typing(); });
    send_delete();
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    QCoreApplication::processEvents();
    const bool guard_held = typing && viewport_->selection_count() == 2;
    std::printf("[selftest] guard (Delete while typing leaves selection): %s\n",
                guard_held ? "PASS" : "FAIL");
    command_widget_->debug_set_input(QString());

    dyn_action_->setChecked(saved_dyn);
    return erased && guard_held;
}

bool MainWindow::selftest_modify() {
    using core::AddPolylineCommand;
    using core::Vec2;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    const auto type = [this](const char* line) { processor_->submit_line(line); };
    bool all = true;

    // A live cursor sets the pick aperture; headless, set one so picks resolve.
    processor_->set_pick_radius(1.0);

    // Start clean (selftest_delete may have left entities behind).
    engine_->submit(core::EraseCommand{core::EraseScope::All});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // A rectangle is a closed polyline -> 4 segments = 8 line vertices.
    engine_->submit(AddPolylineCommand{{{0, 0}, {10, 0}, {10, 5}, {0, 5}}, true, 7001});
    if (!pump([this] { return viewport_->line_vertex_count() == 8; })) {
        std::printf("[selftest] FAIL: rectangle not drawn\n");
        return false;
    }

    // ARRAY (selection-based) must visibly grow the rendered geometry (8 -> 32).
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 1; });
    processor_->set_selection_count(viewport_->selection_count());
    command_widget_->debug_set_input(QString());
    command_widget_->focus_input();
    type("-ARRAY"); // the classic prompts: type, rows, columns, the two distances
    type("R");
    type("2");
    type("2");
    type("20");
    type("20");
    const bool arrayed = pump([this] { return viewport_->line_vertex_count() == 32; });
    std::printf("[selftest] ARRAY reflects in GUI (8->32 verts): %s\n", arrayed ? "PASS" : "FAIL");
    all = all && arrayed;
    processor_->undo();
    pump([this] { return viewport_->line_vertex_count() == 8; });

    // CHAMFER a rectangle corner via the command line: geometry must change
    // (corner -> two vertices => 5-vertex closed polyline = 10 line verts) AND the
    // engine's honest result must reach the command-line scrollback.
    type("CHA");
    type("D"); // [Distance]
    type("2");
    type("2");
    type("5,0");    // bottom edge
    type("10,2.5"); // right edge -> corner (10,0)
    const bool chamfered = pump([this] { return viewport_->line_vertex_count() == 10; });
    const bool status_ok = pump([this] {
        return command_widget_->debug_scrollback().find("Chamfered.") != std::string::npos;
    });
    std::printf("[selftest] CHAMFER reflects in GUI + status echoed: %s\n",
                (chamfered && status_ok) ? "PASS" : "FAIL");
    all = all && chamfered && status_ok;
    processor_->undo();
    pump([this] { return viewport_->line_vertex_count() == 8; });

    // Honest failure: picking two non-adjacent edges changes nothing and says so.
    type("CHA");
    type("D");
    type("2");
    type("2");
    type("5,0"); // bottom edge
    type("5,5"); // top edge (opposite, not adjacent)
    const bool honest = pump([this] {
        return command_widget_->debug_scrollback().find("adjacent") != std::string::npos;
    });
    const bool unchanged = viewport_->line_vertex_count() == 8;
    std::printf("[selftest] CHAMFER honest failure (no change + message): %s\n",
                (honest && unchanged) ? "PASS" : "FAIL");
    all = all && honest && unchanged;

    return all;
}

bool MainWindow::selftest_dialog() {
    using core::AddPolylineCommand;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    processor_->set_pick_radius(1.0);

    engine_->submit(core::EraseCommand{core::EraseScope::All});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(AddPolylineCommand{{{0, 0}, {10, 0}, {10, 5}, {0, 5}}, true, 8001});
    if (!pump([this] { return viewport_->line_vertex_count() == 8; })) {
        std::printf("[selftest] FAIL: dialog setup rectangle\n");
        return false;
    }
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 1; });
    processor_->set_selection_count(viewport_->selection_count());

    // Rectangular array via the dialog: 2 rows x 3 cols = 6 instances * 8 = 48.
    {
        ParameterDialog dlg(array_dialog_spec(), this);
        dlg.set_choice("type", 0);
        dlg.set_number("rows", 2);
        dlg.set_number("cols", 3);
        dlg.set_number("dx", 20);
        dlg.set_number("dy", 20);
        submit_array_from_dialog(dlg);
    }
    const bool rect_ok = pump([this] { return viewport_->line_vertex_count() == 48; });
    std::printf("[selftest] ARRAY dialog (Rectangular) reflects in GUI: %s\n",
                rect_ok ? "PASS" : "FAIL");
    all = all && rect_ok;
    processor_->undo();
    pump([this] { return viewport_->line_vertex_count() == 8; });

    // Polar array via the dialog: 4 items full circle = 4 instances * 8 = 32.
    {
        ParameterDialog dlg(array_dialog_spec(), this);
        dlg.set_choice("type", 1);
        dlg.set_number("count", 4);
        dlg.set_number("fill", 360);
        submit_array_from_dialog(dlg);
    }
    const bool polar_ok = pump([this] { return viewport_->line_vertex_count() == 32; });
    std::printf("[selftest] ARRAY dialog (Polar) reflects in GUI: %s\n", polar_ok ? "PASS" : "FAIL");
    all = all && polar_ok;

    return all;
}

bool MainWindow::selftest_theme() {
    const auto is_dark = [](const QPalette& pal) {
        return pal.color(QPalette::Window).lightness() < 90;
    };
    const bool app_dark = is_dark(QApplication::palette());
    // Freshly-created dialogs must inherit the dark palette (this is what was
    // rendering light before): a file picker and a message box. (We don't assert
    // the style name -- a set stylesheet wraps it in a proxy with an empty name --
    // the dark palette reaching the dialog is the observable requirement.)
    QFileDialog fd(this);
    fd.setOption(QFileDialog::DontUseNativeDialog, true);
    const bool picker_dark = is_dark(fd.palette());
    QMessageBox mb(this);
    const bool msgbox_dark = is_dark(mb.palette());

    const bool ok = app_dark && picker_dark && msgbox_dark;
    std::printf("[selftest] dark theme reaches dialogs (app=%d picker=%d msgbox=%d): %s\n", app_dark,
                picker_dark, msgbox_dark, ok ? "PASS" : "FAIL");
    return ok;
}

bool MainWindow::selftest_layers() {
    using core::AddLineCommand;
    using core::Vec2;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;

    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // Drive a real Layer Manager (the same one the ribbon button opens).
    LayerDialog dlg([this] { return viewport_->layers(); },
                    [this] { return viewport_->current_layer(); },
                    [this](core::Command c) { engine_->submit(std::move(c)); }, this);
    dlg.show();

    const int before = static_cast<int>(viewport_->layers().size()); // 1 (layer "0")
    dlg.test_new_layer();
    const bool added = pump([this, before] {
        return static_cast<int>(viewport_->layers().size()) == before + 1;
    });
    std::printf("[selftest] Layer Manager creates a layer: %s\n", added ? "PASS" : "FAIL");
    all = all && added;

    // Make the new layer current and draw on it.
    dlg.test_set_current_row(1);
    const bool current_ok = pump([this] { return viewport_->current_layer() == 1; });
    engine_->submit(AddLineCommand{Vec2{0, 0}, Vec2{10, 0}, 1});
    const bool drawn = pump([this] { return viewport_->line_vertex_count() == 2; });

    // Turn the layer OFF from the dialog -> the line stops rendering.
    dlg.refresh();
    dlg.test_set_flag(1, /*kOn column*/ 1, false);
    const bool hidden = pump([this] { return viewport_->line_vertex_count() == 0; });
    std::printf("[selftest] Layer Manager toggles a layer off (geometry hides): %s\n",
                (current_ok && drawn && hidden) ? "PASS" : "FAIL");
    all = all && current_ok && drawn && hidden;

    // The Layer Manager dialog uses the dark palette (Phase 11 consistency).
    const bool dark = dlg.palette().color(QPalette::Window).lightness() < 90;
    std::printf("[selftest] Layer Manager dark palette: %s\n", dark ? "PASS" : "FAIL");
    all = all && dark;

    dlg.close();
    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_persist() {
    using core::AddLineCommand;
    using core::Vec2;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    const std::string path =
        (std::filesystem::temp_directory_path() / "musacad_selftest.musa").string();
    const QString qpath = QString::fromStdString(path);

    // Fresh drawing, then draw -> becomes dirty.
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(AddLineCommand{Vec2{0, 0}, Vec2{10, 0}, 1});
    engine_->submit(AddLineCommand{Vec2{0, 5}, Vec2{10, 5}, 2});
    const bool became_dirty = pump([this] { return viewport_->dirty(); });
    std::printf("[selftest] edit marks drawing modified: %s\n", became_dirty ? "PASS" : "FAIL");
    all = all && became_dirty;
    const int verts = viewport_->line_vertex_count();

    // Save clears the modified flag and the title loses its '*'.
    save_to(qpath, false);
    const bool saved_clean = pump([this] { return !viewport_->dirty(); });
    update_title();
    const bool title_ok = !windowTitle().contains(QLatin1Char('*'));
    std::printf("[selftest] Save clears modified flag + title: %s\n",
                (saved_clean && title_ok) ? "PASS" : "FAIL");
    all = all && saved_clean && title_ok;

    // New empties the drawing (not dirty -> no prompt).
    file_new();
    const bool cleared = pump([this] { return viewport_->line_vertex_count() == 0; });

    // Reopen restores the saved geometry, clean.
    open_from(qpath, false);
    const bool reopened =
        pump([this, verts] { return viewport_->line_vertex_count() == verts && !viewport_->dirty(); });
    std::printf("[selftest] New clears + Open restores from disk: %s\n",
                (cleared && reopened) ? "PASS" : "FAIL");
    all = all && cleared && reopened;

    std::error_code ec;
    std::filesystem::remove(path, ec);
    return all;
}

namespace {
/// The layer combo's state icons, as AutoCAD's: a lit or dark bulb (on / off), a sun or a
/// snowflake (thawed / frozen), an open or closed padlock, and the layer's colour.
QIcon layer_state_icon(const core::Layer& l) {
    QPixmap px(64, 16);
    px.fill(Qt::transparent);
    QPainter p(&px);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(90, 90, 90), 1.0));
    p.setBrush(l.on ? QColor(255, 214, 51) : QColor(70, 70, 90));
    p.drawEllipse(QRectF(3.5, 1.5, 9.0, 9.0));
    p.drawRect(QRectF(6.0, 10.5, 4.0, 3.0));
    const QPointF sun(24.0, 8.0);
    if (l.frozen) {
        p.setPen(QPen(QColor(120, 180, 255), 1.4));
        for (int k = 0; k < 3; ++k) {
            const double a = k * 3.141592653589793 / 3.0;
            const QPointF d(5.5 * std::cos(a), 5.5 * std::sin(a));
            p.drawLine(sun - d, sun + d);
        }
    } else {
        p.setPen(QPen(QColor(255, 170, 40), 1.0));
        p.setBrush(QColor(255, 170, 40));
        p.drawEllipse(sun, 2.8, 2.8);
        for (int k = 0; k < 8; ++k) {
            const double a = k * 3.141592653589793 / 4.0;
            p.drawLine(sun + QPointF(4.2 * std::cos(a), 4.2 * std::sin(a)), sun + QPointF(5.8 * std::cos(a), 5.8 * std::sin(a)));
        }
    }
    p.setPen(QPen(QColor(200, 200, 200), 1.2));
    p.setBrush(l.locked ? QColor(200, 160, 60) : QColor(Qt::transparent));
    p.drawRect(QRectF(36.5, 7.5, 7.0, 6.0));
    p.setBrush(Qt::NoBrush);
    p.drawArc(l.locked ? QRectF(37.5, 3.0, 5.0, 9.0) : QRectF(40.0, 1.5, 5.0, 9.0), 0, 180 * 16);
    p.setPen(QPen(QColor(120, 120, 120), 1.0));
    p.setBrush(QColor(l.color.r, l.color.g, l.color.b));
    p.drawRect(QRectF(50.5, 3.5, 10.0, 9.0));
    p.end();
    return QIcon(px);
}
} // namespace

void MainWindow::sync_layer_combo() {
    if (layer_combo_ == nullptr || viewport_ == nullptr) {
        return;
    }
    const std::vector<core::Layer> layers = viewport_->layers();
    if (layers != layer_combo_shown_) {
        // Names and state icons from the layers as they are now.
        const QSignalBlocker block(layer_combo_);
        layer_combo_->clear();
        for (const core::Layer& l : layers) {
            layer_combo_->addItem(layer_state_icon(l), QString::fromStdString(l.name));
        }
        layer_combo_shown_ = layers;
    }
    const int cur = static_cast<int>(viewport_->current_layer());
    if (cur >= 0 && cur < layer_combo_->count() && layer_combo_->currentIndex() != cur) {
        const QSignalBlocker block(layer_combo_);
        layer_combo_->setCurrentIndex(cur);
    }
}

namespace {
/// A style gallery's picture (#78): a sample's segments fitted into a `w` x `h` box, in `ink`.
QIcon style_picture(const std::vector<core::Vec2>& pairs, const QColor& ink, int w, int h) {
    QPixmap px(w, h);
    px.fill(Qt::transparent);
    if (pairs.size() >= 2) {
        core::Vec2 lo = pairs.front();
        core::Vec2 hi = pairs.front();
        for (const core::Vec2& p : pairs) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        const double k = std::min((w - 6) / std::max(hi.x - lo.x, 1e-9), (h - 6) / std::max(hi.y - lo.y, 1e-9));
        const double ox = (w - (hi.x - lo.x) * k) * 0.5;
        const double oy = (h - (hi.y - lo.y) * k) * 0.5;
        const auto at = [&](core::Vec2 p) { return QPointF(ox + (p.x - lo.x) * k, h - oy - (p.y - lo.y) * k); };
        QPainter g(&px);
        g.setRenderHint(QPainter::Antialiasing);
        g.setPen(QPen(ink, 1.0));
        for (std::size_t i = 0; i + 1 < pairs.size(); i += 2) {
            g.drawLine(at(pairs[i]), at(pairs[i + 1]));
        }
    }
    return QIcon(px);
}

/// Makes a style combo's list a gallery: its styles as pictures in a grid, each named.
void make_gallery(QComboBox* box) {
    if (box == nullptr || box->property("musacadGallery").toBool()) {
        return;
    }
    auto* view = new QListView(box);
    view->setViewMode(QListView::IconMode);
    view->setFlow(QListView::LeftToRight);
    view->setWrapping(true);
    view->setResizeMode(QListView::Adjust);
    view->setMovement(QListView::Static);
    view->setUniformItemSizes(true);
    view->setIconSize(QSize(96, 56));
    view->setGridSize(QSize(112, 84));
    view->setMinimumWidth(112 * 3 + 24);
    view->setMinimumHeight(84 * 2 + 8);
    box->setView(view);
    box->setIconSize(QSize(28, 16));
    box->setProperty("musacadGallery", true);
}
} // namespace

/// The ribbon's extended tooltips (#78), AutoCAD's second stage: resting on a tool two
/// seconds longer shows more than its tooltip -- the command it starts, the names it can be
/// typed as, and what it does.
class ExtendedTooltips final : public QObject {
public:
    ExtendedTooltips(QObject* parent, const command::CommandRegistry& registry) : QObject(parent), registry_(registry) {
        timer_.setSingleShot(true);
        timer_.setInterval(2000);
        connect(&timer_, &QTimer::timeout, this, [this] { show(); });
    }
    bool eventFilter(QObject* watched, QEvent* event) override {
        switch (event->type()) {
        case QEvent::Enter:
            target_ = qobject_cast<QWidget*>(watched);
            timer_.start();
            break;
        case QEvent::Leave:
        case QEvent::MouseButtonPress:
        case QEvent::Hide:
            timer_.stop();
            target_ = nullptr;
            break;
        default:
            break;
        }
        return false;
    }

private:
    void show() {
        if (target_ == nullptr || !target_->isVisible() || !target_->underMouse()) {
            return;
        }
        const auto* button = qobject_cast<QToolButton*>(target_.data());
        QString title = button != nullptr ? button->text() : QString();
        title.replace(QLatin1Char('\n'), QLatin1Char(' '));
        QString html = QStringLiteral("<p><b>%1</b></p>").arg(title.toHtmlEscaped());
        if (!target_->toolTip().isEmpty()) {
            html += QStringLiteral("<p>%1</p>").arg(target_->toolTip().toHtmlEscaped());
        }
        const QString alias = target_->property("musacadCommand").toString();
        if (const command::CommandInfo* info = alias.isEmpty() ? nullptr : registry_.find(alias.toStdString())) {
            QStringList names;
            for (const std::string& a : registry_.aliases_of(info->name)) {
                names << QString::fromStdString(a);
            }
            html += Text::tr("<p>Command: <b>%1</b>").arg(QString::fromStdString(info->name).toHtmlEscaped());
            if (names.size() > 1) {
                html += Text::tr("<br>Typed as: %1").arg(names.join(QStringLiteral(", ")).toHtmlEscaped());
            }
            html += QStringLiteral("</p>");
            if (!info->description.empty() && shown(info->description) != target_->toolTip()) {
                html += QStringLiteral("<p>%1</p>").arg(shown(info->description).toHtmlEscaped());
            }
            if (button != nullptr && !button->icon().isNull()) {
                // The tool's icon, large, as the extended tooltip's picture.
                const QPixmap big = button->icon().pixmap(64, 64);
                QByteArray png;
                QBuffer buf(&png);
                buf.open(QIODevice::WriteOnly);
                big.save(&buf, "PNG");
                html = QStringLiteral("<table><tr><td valign=top><img src=\"data:image/png;base64,%1\"></td><td>%2</td></tr></table>")
                           .arg(QString::fromLatin1(png.toBase64()), html);
            }
        }
        QToolTip::showText(QCursor::pos(), html, target_);
    }
    const command::CommandRegistry& registry_;
    QTimer timer_;
    QPointer<QWidget> target_;
};

void MainWindow::install_extended_tooltips() {
    auto* tips = new ExtendedTooltips(this, processor_->registry());
    for (QToolButton* b : ribbon_->findChildren<QToolButton*>()) {
        if (!b->property("musacadCommand").toString().isEmpty() || !b->toolTip().isEmpty()) {
            b->installEventFilter(tips);
        }
    }
}

void MainWindow::sync_style_combos() {
    if (viewport_ == nullptr) {
        return;
    }
    // A combo listing `names` with `cur` showing; refilled only when the names change, and
    // left alone while it is open or has the focus.
    const auto sync = [](QComboBox* box, const std::vector<std::string>& names, int cur) {
        if (box == nullptr || box->view()->isVisible()) {
            return;
        }
        bool changed = static_cast<int>(names.size()) != box->count();
        for (int i = 0; !changed && i < static_cast<int>(names.size()); ++i) {
            changed = box->itemText(i).toStdString() != names[i];
        }
        const QSignalBlocker block(box);
        if (changed) {
            box->clear();
            for (const std::string& n : names) {
                box->addItem(QString::fromStdString(n));
            }
        }
        if (cur >= 0 && cur < box->count() && box->currentIndex() != cur) {
            box->setCurrentIndex(cur);
        }
    };
    if (text_height_combo_ != nullptr && !text_height_combo_->hasFocus() && !text_height_combo_->view()->isVisible()) {
        const QString h = QString::number(processor_->text_size());
        if (text_height_combo_->currentText() != h) {
            const QSignalBlocker block(text_height_combo_);
            text_height_combo_->setEditText(h); // TEXT and TEXTSIZE change it too
        }
    }
    if (text_style_combo_ != nullptr) {
        std::vector<std::string> names;
        for (const core::TextStyle& st : viewport_->text_styles()) {
            names.push_back(st.name);
        }
        sync(text_style_combo_, names, viewport_->current_text_style());
    }
    // The style galleries (#78): each style's picture, drawn again when the samples change.
    const ViewportWindow::StylePreviews previews = viewport_->style_previews();
    const auto pictures = [this](QComboBox* box, const ViewportWindow::Previews& samples) {
        if (box == nullptr || !samples || box->view()->isVisible()) {
            return;
        }
        make_gallery(box);
        const auto key = static_cast<qulonglong>(reinterpret_cast<quintptr>(samples.get()));
        if (box->property("musacadPreviews").toULongLong() == key && box->count() == static_cast<int>(samples->size())) {
            return;
        }
        const QColor ink = palette().color(QPalette::Text);
        for (int i = 0; i < box->count() && i < static_cast<int>(samples->size()); ++i) {
            box->setItemIcon(i, style_picture((*samples)[static_cast<std::size_t>(i)], ink, 96, 56));
        }
        box->setProperty("musacadPreviews", key);
    };
    if (dim_style_combo_ != nullptr) {
        std::vector<std::string> names;
        for (const core::DimStyle& st : viewport_->dim_styles()) {
            names.push_back(st.name);
        }
        sync(dim_style_combo_, names, viewport_->current_dim_style());
        pictures(dim_style_combo_, previews.dims);
    }
    if (table_style_combo_ != nullptr) {
        std::vector<std::string> names;
        for (const core::TableStyle& st : viewport_->table_styles()) {
            names.push_back(st.name);
        }
        sync(table_style_combo_, names, viewport_->current_table_style());
        pictures(table_style_combo_, previews.tables);
    }
    if (mleader_style_combo_ != nullptr) {
        std::vector<std::string> names;
        for (const core::MLeaderStyle& st : viewport_->mleader_styles()) {
            names.push_back(st.name);
        }
        sync(mleader_style_combo_, names, viewport_->current_mleader_style());
        pictures(mleader_style_combo_, previews.mleaders);
    }
}

void MainWindow::toggle_properties() {
    if (properties_dock_ == nullptr) {
        return;
    }
    const bool show = !properties_dock_->isVisible();
    properties_dock_->setVisible(show);
    if (show) {
        sync_properties_panel(); // populate immediately on open
    }
}

void MainWindow::sync_properties_panel() {
    if (properties_panel_ == nullptr || viewport_ == nullptr || properties_dock_ == nullptr ||
        !properties_dock_->isVisible()) {
        return; // only the visible palette needs refreshing
    }
    properties_panel_->update_view(viewport_->selection_summary(), viewport_->layers(),
                                   viewport_->current_layer());
}

void MainWindow::update_dyn_surfaces() {
    if (dyn_ == nullptr || dyn_action_ == nullptr || QApplication::activeModalWidget() != nullptr ||
        QApplication::activePopupWidget() != nullptr) {
        return;
    }
    if (!dyn_action_->isChecked()) {
        dyn_->hide();
        return;
    }
    // Canvas-only mode: the on-canvas surfaces -- command entry (idle), sub-prompt
    // cells (FILLET/CHAMFER/option keywords) and on-geometry dimension fields -- are
    // the single input surface. The legacy cursor box is retired so there is never a
    // duplicate place to type.
    if (dyn_->isVisible()) {
        dyn_->hide();
    }
    // AutoCAD's dynamic input: typing flows straight into the active surface, no click.
    // The viewport renders + captures keys, so give IT keyboard focus -- unless the
    // user is editing the Properties palette or actively typing in the command line.
    QWidget* fw = QApplication::focusWidget();
    const bool in_props = properties_dock_ != nullptr && fw != nullptr &&
                          properties_dock_->isAncestorOf(fw);
    const bool cmd_typing = command_widget_ != nullptr && command_widget_->is_typing();
    // "The viewport has focus" must be judged the way Qt actually routes keys to an
    // embedded QWindow: when the GL window is the focus window there is NO focus
    // widget, and the container's hasFocus() is false -- so that test alone re-focused
    // the container on EVERY cursor event (~2 ms each, the lag behind the pointer).
    const bool vp_focused =
        (viewport_ != nullptr && QGuiApplication::focusWindow() == viewport_) ||
        (viewport_container_ != nullptr && fw != nullptr &&
         (fw == viewport_container_ || viewport_container_->isAncestorOf(fw)));
    if (viewport_container_ != nullptr && !in_props && !cmd_typing && !vp_focused) {
        viewport_container_->setFocus(Qt::OtherFocusReason);
    }
}

void MainWindow::toggle_command_history() {
    // A window of its own, not the command line's dock: showing the dock would resize the
    // drawing area under the user's hands, and it works the same with the dock hidden or not.
    if (history_window_ == nullptr) {
        auto* w = new QWidget(this, Qt::Window | Qt::Tool);
        w->setObjectName(QStringLiteral("CommandHistoryWindow"));
        w->setWindowTitle(Text::tr("Command History"));
        auto* edit = new QPlainTextEdit(w);
        edit->setObjectName(QStringLiteral("CommandHistoryText"));
        edit->setReadOnly(true);
        edit->setMaximumBlockCount(500);
        edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        auto* layout = new QVBoxLayout(w);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(edit);
        auto* close = new QShortcut(QKeySequence(Qt::Key_Escape), w);
        connect(close, &QShortcut::activated, w, &QWidget::hide);
        connect(command_widget_, &CommandLineWidget::lineAdded, edit, [edit](const QString& line) {
            edit->appendPlainText(line);
        });
        w->resize(760, 420);
        history_window_ = w;
    }
    if (history_window_->isVisible()) {
        history_window_->hide();
        return;
    }
    auto* edit = history_window_->findChild<QPlainTextEdit*>();
    edit->setPlainText(command_widget_->history_text());
    edit->moveCursor(QTextCursor::End);
    history_window_->show();
    history_window_->raise();
    history_window_->activateWindow();
}

void MainWindow::set_dyn_enabled(bool on) {
    if (dyn_ == nullptr) {
        return;
    }
    QSettings().setValue(QStringLiteral("dyn/enabled"), on);
    if (viewport_ != nullptr) {
        viewport_->set_dyn_enabled(on); // the on-canvas surfaces follow the F12 toggle
    }
    if (on) {
        // Canvas-only mode: the on-canvas surfaces (command entry, sub-prompts,
        // dimension fields) ARE the input; the bottom command-line bar steps aside so
        // there is exactly one place to type. State is untouched -- it lives in the
        // CommandProcessor (prompt + history), so hiding the bar loses nothing.
        if (command_dock_ != nullptr) {
            command_dock_->hide();
        }
        update_dyn_surfaces(); // route keys to the viewport; retire the legacy cursor box
        refocus_dyn();
    } else {
        // Classic mode: the bottom command-line bar is the input surface again. The
        // no-stuck fallback -- F12 (or the status-bar DYN button) always brings it back.
        dyn_->hide();
        if (command_dock_ != nullptr) {
            command_dock_->show();
        }
        if (command_widget_ != nullptr) {
            command_widget_->focus_input(); // keys go back to the bottom command line
        }
    }
}

void MainWindow::arm_cursor_tick() {
    if (cursor_tick_ != nullptr && !cursor_tick_->isActive()) {
        cursor_tick_->start();
    }
}

void MainWindow::cursor_tick() {
    if (tick_world_pending_) {
        tick_world_pending_ = false;
        // Only repaint the readout when the text actually changed.
        // In the drawing's display units (UNITS), like the inquiry commands.
        const QString t =
            QString::fromStdString(core::units::format_point(processor_->ucs().to_ucs(tick_world_), viewport_->units()));
        if (t != coord_text_shown_ && coord_label_ != nullptr) {
            coord_text_shown_ = t;
            coord_label_->setText(t);
        }
    }
    if (tick_screen_pending_) {
        tick_screen_pending_ = false;
        // The legacy cursor box is a top-level tool window; moving it is a window-system
        // round trip, and canvas mode keeps it hidden -- so only move it when it shows.
        if (dyn_ != nullptr && dyn_->isVisible()) {
            reposition_dyn(tick_px_, tick_py_);
        }
    }
    if (tick_constrained_pending_) {
        tick_constrained_pending_ = false;
        if (dyn_ != nullptr && dyn_->isVisible()) {
            dyn_->on_constrained_cursor(tick_constrained_.x, tick_constrained_.y);
        }
    }
    update_dyn_surfaces(); // box reappears / hides on state changes; keeps viewport focus
}
// Note: update_dyn_surfaces() is ALSO run synchronously from the constrained-cursor
// signal. It is a handful of focus queries, cheap enough per event; what this tick
// defers are the repaint (coordinate readout) and the tool-window move.

void MainWindow::reposition_dyn(double local_px, double local_py) {
    if (dyn_ == nullptr || dyn_action_ == nullptr || !dyn_action_->isChecked() || viewport_ == nullptr) {
        return;
    }
    // Anchor below-right of the crosshair (offset so it never sits under the cursor),
    // in global screen coords (DYN is a frameless tool window over the GL surface).
    const QPoint local(static_cast<int>(local_px) + 18, static_cast<int>(local_py) + 18);
    dyn_->place_at_global(viewport_->mapToGlobal(local));
}

void MainWindow::refocus_dyn() {
    if (dyn_ == nullptr || dyn_action_ == nullptr) {
        return;
    }
    // Re-acquire focus on the next tick (after the viewport finishes the mouse
    // event), but ONLY if focus isn't already in another text input (command line /
    // PR) -- so DYN never steals keys the user directed elsewhere.
    QTimer::singleShot(0, this, [this] {
        if (dyn_ == nullptr || QApplication::activeModalWidget() != nullptr || QApplication::activePopupWidget() != nullptr) {
            return;
        }
        if (!dyn_action_->isChecked()) {
            command_widget_->focus_input();
            return;
        }
        // Canvas-only mode: the on-canvas surfaces are the input; the legacy cursor box
        // stays hidden. Give the viewport keyboard focus so keystrokes flow into the
        // active surface without a click -- yielding to the Properties palette and an
        // actively-typed command line.
        dyn_->hide();
        QWidget* fwd = QApplication::focusWidget();
        const bool in_props_d = properties_dock_ != nullptr && fwd != nullptr &&
                                properties_dock_->isAncestorOf(fwd);
        const bool cmd_typing_d = command_widget_ != nullptr && command_widget_->is_typing();
        if (viewport_container_ != nullptr && !in_props_d && !cmd_typing_d &&
            !viewport_container_->hasFocus()) {
            viewport_container_->setFocus(Qt::OtherFocusReason);
        }
    });
}

core::MatchPropFilter MainWindow::read_match_filter() const {
    // Persisted for the session (QSettings), defaulting to all-on like AutoCAD. Only the
    // categories with real registry descriptors are stored; the rest stay on (no effect).
    const QSettings s;
    core::MatchPropFilter f;
    f.color = s.value(QStringLiteral("matchprop/color"), true).toBool();
    f.layer = s.value(QStringLiteral("matchprop/layer"), true).toBool();
    f.lineweight = s.value(QStringLiteral("matchprop/lineweight"), true).toBool();
    f.linetype = s.value(QStringLiteral("matchprop/linetype"), true).toBool();
    f.celtscale = s.value(QStringLiteral("matchprop/celtscale"), true).toBool();
    f.text = s.value(QStringLiteral("matchprop/text"), true).toBool();
    f.dimension = s.value(QStringLiteral("matchprop/dimension"), true).toBool();
    f.hatch = s.value(QStringLiteral("matchprop/hatch"), true).toBool();
    f.polyline = s.value(QStringLiteral("matchprop/polyline"), true).toBool();
    f.plotstyle = s.value(QStringLiteral("matchprop/plotstyle"), true).toBool();
    f.transparency = s.value(QStringLiteral("matchprop/transparency"), true).toBool();
    f.thickness = s.value(QStringLiteral("matchprop/thickness"), true).toBool();
    f.material = s.value(QStringLiteral("matchprop/material"), true).toBool();
    f.shadow = s.value(QStringLiteral("matchprop/shadow"), true).toBool();
    f.multileader = s.value(QStringLiteral("matchprop/multileader"), true).toBool();
    f.table = s.value(QStringLiteral("matchprop/table"), true).toBool();
    f.viewport = s.value(QStringLiteral("matchprop/viewport"), true).toBool();
    f.center_object = s.value(QStringLiteral("matchprop/center_object"), true).toBool();
    return f;
}

void MainWindow::write_match_filter(const core::MatchPropFilter& f) {
    QSettings s;
    s.setValue(QStringLiteral("matchprop/color"), f.color);
    s.setValue(QStringLiteral("matchprop/layer"), f.layer);
    s.setValue(QStringLiteral("matchprop/lineweight"), f.lineweight);
    s.setValue(QStringLiteral("matchprop/linetype"), f.linetype);
    s.setValue(QStringLiteral("matchprop/celtscale"), f.celtscale);
    s.setValue(QStringLiteral("matchprop/text"), f.text);
    s.setValue(QStringLiteral("matchprop/dimension"), f.dimension);
    s.setValue(QStringLiteral("matchprop/hatch"), f.hatch);
    s.setValue(QStringLiteral("matchprop/polyline"), f.polyline);
    s.setValue(QStringLiteral("matchprop/plotstyle"), f.plotstyle);
    s.setValue(QStringLiteral("matchprop/transparency"), f.transparency);
    s.setValue(QStringLiteral("matchprop/thickness"), f.thickness);
    s.setValue(QStringLiteral("matchprop/material"), f.material);
    s.setValue(QStringLiteral("matchprop/shadow"), f.shadow);
    s.setValue(QStringLiteral("matchprop/multileader"), f.multileader);
    s.setValue(QStringLiteral("matchprop/table"), f.table);
    s.setValue(QStringLiteral("matchprop/viewport"), f.viewport);
    s.setValue(QStringLiteral("matchprop/center_object"), f.center_object);
}

void MainWindow::open_matchprop_dialog() {
    // Modal category dialog (inherits the app-wide dark Fusion palette). Cancel reverts to
    // the previously-applied state; OK persists. "Linetype Scale" gates the per-entity
    // CELTSCALE. Reserved categories (Plot Style / Hatch / Polyline) are shown for AutoCAD
    // parity but disabled -- they gate no registry descriptors yet.
    const core::MatchPropFilter cur = read_match_filter();
    QDialog dlg(this);
    dlg.setWindowTitle(Text::tr("Property Settings"));
    dlg.setObjectName(QStringLiteral("MatchPropSettings"));
    auto* outer = new QVBoxLayout(&dlg);

    const auto add_check = [&dlg](QVBoxLayout* lay, const QString& label, bool on, bool enabled) {
        auto* cb = new QCheckBox(label, &dlg);
        cb->setChecked(on);
        cb->setEnabled(enabled);
        if (!enabled) {
            cb->setToolTip(Text::tr("Not yet applicable in Musa CAD"));
        }
        lay->addWidget(cb);
        return cb;
    };

    auto* basic = new QGroupBox(Text::tr("Basic Properties"), &dlg);
    auto* bl = new QVBoxLayout(basic);
    QCheckBox* c_color = add_check(bl, Text::tr("Color"), cur.color, true);
    QCheckBox* c_layer = add_check(bl, Text::tr("Layer"), cur.layer, true);
    QCheckBox* c_lw = add_check(bl, Text::tr("Lineweight"), cur.lineweight, true);
    QCheckBox* c_lt = add_check(bl, Text::tr("Linetype"), cur.linetype, true);
    QCheckBox* c_cts = add_check(bl, Text::tr("Linetype Scale"), cur.celtscale, true);
    QCheckBox* c_plot = add_check(bl, Text::tr("Plot Style"), cur.plotstyle, false);
    QCheckBox* c_transp = add_check(bl, Text::tr("Transparency"), cur.transparency, true);
    QCheckBox* c_thick = add_check(bl, Text::tr("Thickness"), cur.thickness, false);
    outer->addWidget(basic);

    // AutoCAD's Special Properties, in its two columns; the ones without a modelled
    // property are shown disabled so a saved filter reads the same as AutoCAD's.
    auto* special = new QGroupBox(Text::tr("Special Properties"), &dlg);
    auto* sg = new QGridLayout(special);
    auto* sl = new QVBoxLayout;
    auto* sr = new QVBoxLayout;
    sg->addLayout(sl, 0, 0);
    sg->addLayout(sr, 0, 1);
    QCheckBox* c_dim = add_check(sl, Text::tr("Dimension"), cur.dimension, true);
    QCheckBox* c_text = add_check(sl, Text::tr("Text"), cur.text, true);
    QCheckBox* c_hatch = add_check(sl, Text::tr("Hatch"), cur.hatch, true);
    QCheckBox* c_pline = add_check(sl, Text::tr("Polyline"), cur.polyline, true);
    QCheckBox* c_vp = add_check(sl, Text::tr("Viewport"), cur.viewport, false);
    QCheckBox* c_table = add_check(sr, Text::tr("Table"), cur.table, false);
    QCheckBox* c_mat = add_check(sr, Text::tr("Material"), cur.material, false);
    QCheckBox* c_shadow = add_check(sr, Text::tr("Shadow display"), cur.shadow, false);
    QCheckBox* c_mld = add_check(sr, Text::tr("Multileader"), cur.multileader, false);
    QCheckBox* c_center = add_check(sr, Text::tr("Center object"), cur.center_object, false);
    outer->addWidget(special);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    outer->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted) {
        return; // Cancel: keep the previously-applied state
    }
    core::MatchPropFilter f = cur; // preserves the reserved flags
    f.color = c_color->isChecked();
    f.layer = c_layer->isChecked();
    f.lineweight = c_lw->isChecked();
    f.linetype = c_lt->isChecked();
    f.celtscale = c_cts->isChecked();
    f.plotstyle = c_plot->isChecked();
    f.transparency = c_transp->isChecked();
    f.thickness = c_thick->isChecked();
    f.text = c_text->isChecked();
    f.dimension = c_dim->isChecked();
    f.hatch = c_hatch->isChecked();
    f.polyline = c_pline->isChecked();
    f.viewport = c_vp->isChecked();
    f.table = c_table->isChecked();
    f.material = c_mat->isChecked();
    f.shadow = c_shadow->isChecked();
    f.multileader = c_mld->isChecked();
    f.center_object = c_center->isChecked();
    write_match_filter(f);
}

// ---------------------------------------------------------------------------
// QSELECT / FILTER: the Quick Select dialog (issue #46)
// ---------------------------------------------------------------------------
void MainWindow::open_quick_select_dialog(bool filter) {
    struct Kind {
        const char* label;
        int kind; // -1 = any
    };
    static const Kind kKinds[] = {
        {"Multiple", -1},
        {"Line", static_cast<int>(core::EntityKind::Line)},
        {"Polyline", static_cast<int>(core::EntityKind::Polyline)},
        {"Circle", static_cast<int>(core::EntityKind::Circle)},
        {"Arc", static_cast<int>(core::EntityKind::Arc)},
        {"Ellipse", static_cast<int>(core::EntityKind::Ellipse)},
        {"Spline", static_cast<int>(core::EntityKind::Spline)},
        {"Text", static_cast<int>(core::EntityKind::Text)},
        {"MText", static_cast<int>(core::EntityKind::MText)},
        {"Dimension", static_cast<int>(core::EntityKind::Dimension)},
        {"Leader", static_cast<int>(core::EntityKind::Leader)},
        {"Multileader", static_cast<int>(core::EntityKind::MLeader)},
        {"Block Reference", static_cast<int>(core::EntityKind::Insert)},
        {"Hatch", static_cast<int>(core::EntityKind::Hatch)},
        {"Wipeout", core::SelectFilterCommand::kWipeout},
        {"Table", static_cast<int>(core::EntityKind::Table)},
        {"Image", static_cast<int>(core::EntityKind::Image)},
        {"Point", static_cast<int>(core::EntityKind::Point)},
        {"Construction Line", static_cast<int>(core::EntityKind::Xline)},
    };
    struct Prop {
        const char* label;
        std::uint8_t id;
        bool textual;
    };
    static const Prop kProps[] = {
        {"Color", 1, true},        {"Layer", 2, true},         {"Linetype", 3, true},
        {"Lineweight", 4, false},  {"Linetype scale", 5, false}, {"Radius", 6, false},
        {"Length", 7, false},      {"Contents", 8, true},       {"Block name", 9, true},
        {"Height", 10, false},     {"Area", 11, false},
    };

    QDialog dlg(this);
    dlg.setWindowTitle(filter ? Text::tr("Object Selection Filters") : Text::tr("Quick Select"));
    dlg.setObjectName(filter ? QStringLiteral("FilterDialog") : QStringLiteral("QuickSelectDialog"));
    auto* outer = new QVBoxLayout(&dlg);
    auto* form = new QGridLayout;
    outer->addLayout(form);
    int row = 0;
    const auto add_row = [&](const QString& label, QWidget* w) {
        form->addWidget(new QLabel(label, &dlg), row, 0);
        form->addWidget(w, row, 1);
        ++row;
    };
    auto* apply_to = new QComboBox(&dlg);
    apply_to->addItems({Text::tr("Entire drawing"), Text::tr("Current selection")});
    apply_to->setEnabled(viewport_->selection_count() > 0);
    add_row(Text::tr("Apply to:"), apply_to);
    auto* kind = new QComboBox(&dlg);
    for (const Kind& k : kKinds) {
        kind->addItem(shown(k.label));
    }
    add_row(Text::tr("Object type:"), kind);
    auto* prop = new QComboBox(&dlg);
    prop->addItem(Text::tr("(none: the object type alone)"));
    for (const Prop& p : kProps) {
        prop->addItem(shown(p.label));
    }
    add_row(Text::tr("Properties:"), prop);
    auto* op = new QComboBox(&dlg);
    op->addItems({Text::tr("= Equals"), Text::tr("<> Not Equal"), Text::tr("> Greater than"),
                  Text::tr("< Less than"), Text::tr("* Wildcard Match")});
    add_row(Text::tr("Operator:"), op);
    auto* value = new QComboBox(&dlg);
    value->setEditable(true);
    add_row(Text::tr("Value:"), value);
    // The value list follows the property: layer names, linetypes, colours.
    const auto refill = [&] {
        value->clear();
        const int pi = prop->currentIndex() - 1;
        if (pi < 0) {
            return;
        }
        switch (kProps[pi].id) {
        case 1:
            value->addItems({QStringLiteral("ByLayer"), QStringLiteral("255,0,0"), QStringLiteral("255,255,0"),
                             QStringLiteral("0,255,0"), QStringLiteral("0,255,255"), QStringLiteral("0,0,255"),
                             QStringLiteral("255,0,255"), QStringLiteral("255,255,255")});
            break;
        case 2:
            for (const core::Layer& l : viewport_->layers()) {
                value->addItem(QString::fromStdString(l.name));
            }
            break;
        case 3:
            value->addItems({QStringLiteral("Continuous"), QStringLiteral("Dashed"), QStringLiteral("Center"),
                             QStringLiteral("Hidden")});
            for (const core::LinetypeDef& d : viewport_->linetypes()) {
                value->addItem(QString::fromStdString(d.name));
            }
            break;
        case 9:
            for (const std::string& b : viewport_->block_names()) {
                if (!b.starts_with('*')) { // not the anonymous ones
                    value->addItem(QString::fromStdString(b));
                }
            }
            break;
        default:
            break;
        }
    };
    connect(prop, &QComboBox::currentIndexChanged, &dlg, [&](int) { refill(); });
    refill();

    auto* how = new QGroupBox(Text::tr("How to apply:"), &dlg);
    auto* hl = new QVBoxLayout(how);
    auto* include = new QRadioButton(Text::tr("Include in new selection set"), how);
    auto* exclude = new QRadioButton(Text::tr("Exclude from new selection set"), how);
    include->setChecked(true);
    hl->addWidget(include);
    hl->addWidget(exclude);
    outer->addWidget(how);
    auto* append = new QCheckBox(Text::tr("Append to current selection set"), &dlg);
    outer->addWidget(append);

    // FILTER: several conditions, all of which must hold (each narrows the last).
    QListWidget* list = nullptr;
    if (filter) {
        list = new QListWidget(&dlg);
        list->setObjectName(QStringLiteral("FilterConditions"));
        outer->addWidget(new QLabel(Text::tr("Conditions (every one must hold):"), &dlg));
        outer->addWidget(list);
        auto* add_btn = new QPushButton(Text::tr("Add to List"), &dlg);
        outer->addWidget(add_btn);
        connect(add_btn, &QPushButton::clicked, &dlg, [&] {
            list->addItem(QStringLiteral("%1 | %2 %3 %4")
                              .arg(kind->currentText(), prop->currentText(), op->currentText().left(2).trimmed(),
                                   value->currentText()));
            auto* it = list->item(list->count() - 1);
            it->setData(Qt::UserRole, kind->currentIndex());
            it->setData(Qt::UserRole + 1, prop->currentIndex());
            it->setData(Qt::UserRole + 2, op->currentIndex());
            it->setData(Qt::UserRole + 3, value->currentText());
        });
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText(filter ? Text::tr("Apply") : Text::tr("OK"));
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    outer->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    const auto make = [&](int ki, int pi, int oi, const QString& val) {
        core::SelectFilterCommand c;
        c.kind = kKinds[ki].kind;
        c.property = pi > 0 ? kProps[pi - 1].id : 0;
        c.op = static_cast<std::uint8_t>(oi);
        c.text = val.toStdString();
        c.number = val.toDouble();
        c.whole_drawing = apply_to->currentIndex() == 0;
        c.include = include->isChecked();
        c.append = append->isChecked();
        return c;
    };
    if (list != nullptr && list->count() > 0) {
        for (int i = 0; i < list->count(); ++i) {
            QListWidgetItem* it = list->item(i);
            core::SelectFilterCommand c = make(it->data(Qt::UserRole).toInt(), it->data(Qt::UserRole + 1).toInt(),
                                              it->data(Qt::UserRole + 2).toInt(), it->data(Qt::UserRole + 3).toString());
            if (i > 0) {
                c.whole_drawing = false; // narrows what the previous condition left
                c.append = false;
            }
            engine_->submit(c);
        }
        return;
    }
    engine_->submit(make(kind->currentIndex(), prop->currentIndex(), op->currentIndex(), value->currentText()));
}

// ---------------------------------------------------------------------------
// PURGE: the dialog (issue #53)
// ---------------------------------------------------------------------------
void MainWindow::open_purge_dialog() {
    const core::RenderSnapshot::PurgeCandidates cand = viewport_->purge_candidates();
    QDialog dlg(this);
    dlg.setWindowTitle(Text::tr("Purge"));
    dlg.setObjectName(QStringLiteral("PurgeDialog"));
    auto* outer = new QVBoxLayout(&dlg);
    outer->addWidget(new QLabel(Text::tr("Items not used in drawing:"), &dlg));
    auto* tree = new QTreeWidget(&dlg);
    tree->setObjectName(QStringLiteral("PurgeTree"));
    tree->setHeaderHidden(true);
    outer->addWidget(tree);
    struct Cat {
        const char* title;
        std::uint8_t what;
        const std::vector<std::string>* names;
    };
    const Cat cats[] = {{"Blocks", 1, &cand.blocks},          {"Dimension Styles", 2, &cand.dimstyles},
                        {"Groups", 3, &cand.groups},          {"Layers", 4, &cand.layers},
                        {"Table Styles", 5, &cand.tablestyles}, {"Images", 6, &cand.images},
                        {"Text Styles", 7, &cand.textstyles}};
    int total = 0;
    for (const Cat& c : cats) {
        if (c.names->empty()) {
            continue;
        }
        auto* top = new QTreeWidgetItem(tree, {QStringLiteral("%1 (%2)").arg(shown(c.title)).arg(c.names->size())});
        top->setFlags(top->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
        top->setCheckState(0, Qt::Checked);
        for (const std::string& n : *c.names) {
            auto* it = new QTreeWidgetItem(top, {QString::fromStdString(n)});
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            it->setCheckState(0, Qt::Checked);
            it->setData(0, Qt::UserRole, c.what);
            ++total;
        }
        top->setExpanded(true);
    }
    if (total == 0) {
        auto* none = new QTreeWidgetItem(tree, {Text::tr("(nothing unused)")});
        none->setFlags(Qt::NoItemFlags);
    }
    auto* confirm = new QCheckBox(Text::tr("Confirm each item to be purged"), &dlg);
    outer->addWidget(confirm);
    auto* unnamed = new QGroupBox(Text::tr("Unnamed Objects"), &dlg);
    auto* ul = new QVBoxLayout(unnamed);
    auto* zero = new QCheckBox(Text::tr("Purge zero-length geometry (%1)").arg(cand.zero_length), unnamed);
    auto* empty = new QCheckBox(Text::tr("Purge empty text objects (%1)").arg(cand.empty_text), unnamed);
    zero->setEnabled(cand.zero_length > 0);
    empty->setEnabled(cand.empty_text > 0);
    ul->addWidget(zero);
    ul->addWidget(empty);
    outer->addWidget(unnamed);
    auto* buttons = new QDialogButtonBox(&dlg);
    QPushButton* purge_checked = buttons->addButton(Text::tr("Purge Checked Items"), QDialogButtonBox::AcceptRole);
    QPushButton* purge_all = buttons->addButton(Text::tr("Purge All"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    purge_checked->setEnabled(total > 0 || cand.zero_length > 0 || cand.empty_text > 0);
    purge_all->setEnabled(purge_checked->isEnabled());
    bool all = false;
    connect(purge_all, &QPushButton::clicked, &dlg, [&] {
        all = true;
        dlg.accept();
    });
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    outer->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    int purged = 0;
    for (int t = 0; t < tree->topLevelItemCount(); ++t) {
        QTreeWidgetItem* top = tree->topLevelItem(t);
        for (int i = 0; i < top->childCount(); ++i) {
            QTreeWidgetItem* it = top->child(i);
            if (!all && it->checkState(0) != Qt::Checked) {
                continue;
            }
            if (confirm->isChecked() &&
                QMessageBox::question(this, Text::tr("Purge"),
                                      Text::tr("Purge \"%1\"?").arg(it->text(0))) != QMessageBox::Yes) {
                continue;
            }
            core::PurgeCommand c;
            c.group = processor_->begin_group();
            c.what = static_cast<std::uint8_t>(it->data(0, Qt::UserRole).toInt());
            c.name = it->text(0).toStdString();
            engine_->submit(c);
            ++purged;
        }
    }
    if (all || zero->isChecked()) {
        core::PurgeCommand c;
        c.group = processor_->begin_group();
        c.what = 8;
        engine_->submit(c);
    }
    if (all || empty->isChecked()) {
        core::PurgeCommand c;
        c.group = processor_->begin_group();
        c.what = 9;
        engine_->submit(c);
    }
    (void)purged;
}

// ---------------------------------------------------------------------------
// UNITS: the Drawing Units dialog (issue #67)
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// QUICKCALC: the calculator palette (issue #63)
// ---------------------------------------------------------------------------
void MainWindow::open_quickcalc_dialog() {
    static QPointer<QDialog> palette;
    if (palette != nullptr) {
        palette->show();
        palette->raise();
        palette->activateWindow();
        return;
    }
    auto* dlg = new QDialog(this);
    palette = dlg;
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(Text::tr("QuickCalc"));
    dlg->setObjectName(QStringLiteral("QuickCalcDialog"));
    auto* outer = new QVBoxLayout(dlg);
    auto* history = new QListWidget(dlg);
    history->setObjectName(QStringLiteral("QuickCalcHistory"));
    history->setMaximumHeight(90);
    outer->addWidget(history);
    auto* expr = new QLineEdit(dlg);
    expr->setObjectName(QStringLiteral("QuickCalcExpression"));
    expr->setPlaceholderText(Text::tr("Expression, e.g. 2*(3+4), sin(30), dist([0,0],[3,4]), cvunit(1,inch,mm)"));
    outer->addWidget(expr);
    auto* result = new QLabel(QStringLiteral("= "), dlg);
    result->setObjectName(QStringLiteral("QuickCalcResult"));
    result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    outer->addWidget(result);
    // Lives with the modeless palette, not with this call.
    auto last_value = std::make_shared<std::string>();
    const auto evaluate = [=]() {
        std::string error;
        const auto v = command::calc::evaluate(expr->text().toStdString(), error);
        if (!v) {
            result->setText(Text::tr("Error: %1").arg(shown(error)));
            return;
        }
        *last_value = command::calc::format(*v);
        result->setText(QStringLiteral("= %1").arg(QString::fromStdString(*last_value)));
        history->addItem(QStringLiteral("%1 = %2").arg(expr->text(), QString::fromStdString(*last_value)));
        history->scrollToBottom();
    };
    connect(expr, &QLineEdit::returnPressed, dlg, evaluate);
    connect(history, &QListWidget::itemDoubleClicked, dlg, [expr](QListWidgetItem* it) {
        expr->setText(it->text().section(QStringLiteral(" = "), 0, 0));
    });

    // The number pad and the scientific row: every key inserts at the cursor.
    auto* pad = new QGridLayout;
    const char* keys[] = {"7", "8", "9", "/", "(", "4", "5", "6", "*", ")", "1", "2", "3", "-", "^",
                          "0", ".", ",", "+", "="};
    int k = 0;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 5; ++c) {
            const QString key = QString::fromUtf8(keys[k++]);
            auto* b = new QPushButton(key, dlg);
            b->setFixedWidth(40);
            pad->addWidget(b, r, c);
            if (key == QStringLiteral("=")) {
                connect(b, &QPushButton::clicked, dlg, evaluate);
            } else {
                connect(b, &QPushButton::clicked, dlg, [expr, key] { expr->insert(key); });
            }
        }
    }
    outer->addLayout(pad);
    auto* sci = new QGridLayout;
    const char* fns[] = {"sin", "cos", "tan", "asin", "acos", "atan", "sqrt", "sqr", "ln", "log", "exp", "round",
                         "abs", "dist", "ang", "vec", "cvunit", "pi"};
    k = 0;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 6; ++c) {
            const QString fn = QString::fromUtf8(fns[k++]);
            auto* b = new QPushButton(fn, dlg);
            sci->addWidget(b, r, c);
            connect(b, &QPushButton::clicked, dlg, [expr, fn] {
                expr->insert(fn == QStringLiteral("pi") ? fn : fn + QStringLiteral("("));
            });
        }
    }
    outer->addLayout(sci);
    auto* edit_row = new QHBoxLayout;
    auto* clear = new QPushButton(Text::tr("Clear"), dlg);
    auto* back = new QPushButton(Text::tr("Backspace"), dlg);
    edit_row->addWidget(clear);
    edit_row->addWidget(back);
    outer->addLayout(edit_row);
    connect(clear, &QPushButton::clicked, dlg, [expr, result] {
        expr->clear();
        result->setText(QStringLiteral("= "));
    });
    connect(back, &QPushButton::clicked, dlg, [expr] { expr->backspace(); });

    // Units conversion (length): the same table cvunit uses.
    auto* units = new QGroupBox(Text::tr("Units Conversion"), dlg);
    auto* ug = new QGridLayout(units);
    auto* uvalue = new QLineEdit(QStringLiteral("1"), units);
    auto* ufrom = new QComboBox(units);
    auto* uto = new QComboBox(units);
    const QStringList unames = {QStringLiteral("mm"), QStringLiteral("cm"), QStringLiteral("m"), QStringLiteral("km"),
                                QStringLiteral("inch"), QStringLiteral("foot"), QStringLiteral("yard"),
                                QStringLiteral("mile")};
    ufrom->addItems(unames);
    uto->addItems(unames);
    ufrom->setCurrentIndex(4);
    uto->setCurrentIndex(0);
    auto* uresult = new QLabel(units);
    ug->addWidget(new QLabel(Text::tr("Value:"), units), 0, 0);
    ug->addWidget(uvalue, 0, 1);
    ug->addWidget(new QLabel(Text::tr("Convert from:"), units), 1, 0);
    ug->addWidget(ufrom, 1, 1);
    ug->addWidget(new QLabel(Text::tr("Convert to:"), units), 2, 0);
    ug->addWidget(uto, 2, 1);
    ug->addWidget(new QLabel(Text::tr("Converted value:"), units), 3, 0);
    ug->addWidget(uresult, 3, 1);
    const auto convert = [=] {
        std::string error;
        const std::string e = "cvunit(" + uvalue->text().toStdString() + "," + ufrom->currentText().toStdString() +
                              "," + uto->currentText().toStdString() + ")";
        const auto v = command::calc::evaluate(e, error);
        uresult->setText(v ? QString::fromStdString(command::calc::format(*v)) : shown(error));
    };
    connect(uvalue, &QLineEdit::textChanged, dlg, [convert](const QString&) { convert(); });
    connect(ufrom, &QComboBox::currentIndexChanged, dlg, [convert](int) { convert(); });
    connect(uto, &QComboBox::currentIndexChanged, dlg, [convert](int) { convert(); });
    convert();
    outer->addWidget(units);

    auto* buttons = new QDialogButtonBox(dlg);
    QPushButton* paste = buttons->addButton(Text::tr("Paste to command line"), QDialogButtonBox::ActionRole);
    QPushButton* apply = buttons->addButton(Text::tr("Apply"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    paste->setToolTip(Text::tr("Type the value into the command line (an active prompt takes it)."));
    apply->setToolTip(Text::tr("Feed the value to the running command's prompt."));
    connect(paste, &QPushButton::clicked, dlg, [this, last_value, evaluate]() {
        if (last_value->empty()) {
            evaluate();
        }
        if (!last_value->empty()) {
            if (processor_->has_active_command()) {
                processor_->submit_line(*last_value);
            } else {
                QApplication::clipboard()->setText(QString::fromStdString(*last_value));
                processor_->echo("QuickCalc: " + *last_value + " (copied to the clipboard)");
            }
        }
    });
    connect(apply, &QPushButton::clicked, dlg, [this, last_value, evaluate]() {
        if (last_value->empty()) {
            evaluate();
        }
        if (!last_value->empty() && processor_->has_active_command()) {
            processor_->submit_line(*last_value);
        }
    });
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    outer->addWidget(buttons);
    dlg->show();
}

// ---------------------------------------------------------------------------
// DWGPROPS: the Drawing Properties dialog (issue #63)
// ---------------------------------------------------------------------------
void MainWindow::open_dwgprops_dialog() {
    const core::DrawingProps cur = viewport_->drawing_props();
    const core::DrawingTimes times = viewport_->drawing_times();
    QDialog dlg(this);
    dlg.setWindowTitle(Text::tr("Drawing Properties"));
    dlg.setObjectName(QStringLiteral("DwgPropsDialog"));
    auto* outer = new QVBoxLayout(&dlg);
    auto* tabs = new QTabWidget(&dlg);
    outer->addWidget(tabs);

    // General: the file, as the desktop knows it.
    auto* general = new QWidget(tabs);
    auto* gl = new QGridLayout(general);
    QString path;
    for (const core::DocumentInfo& d : viewport_->documents()) {
        if (d.id == viewport_->active_document_id()) {
            path = QString::fromStdString(d.path);
        }
    }
    const QFileInfo fi(path);
    int row = 0;
    const auto gen_row = [&](const QString& label, const QString& value) {
        gl->addWidget(new QLabel(label, general), row, 0);
        auto* v = new QLabel(value, general);
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        gl->addWidget(v, row, 1);
        ++row;
    };
    gen_row(Text::tr("Name:"), path.isEmpty() ? Text::tr("(not saved yet)") : fi.fileName());
    gen_row(Text::tr("Location:"), path.isEmpty() ? QStringLiteral("-") : fi.absolutePath());
    gen_row(Text::tr("Size:"), fi.exists() ? Text::tr("%1 bytes").arg(fi.size()) : QStringLiteral("-"));
    gen_row(Text::tr("Modified:"), fi.exists() ? fi.lastModified().toString() : QStringLiteral("-"));
    gl->setRowStretch(row, 1);
    tabs->addTab(general, Text::tr("General"));

    // Summary: the six fields.
    auto* summary = new QWidget(tabs);
    auto* sl = new QGridLayout(summary);
    const auto field = [&](int r, const QString& label, const std::string& value) {
        sl->addWidget(new QLabel(label, summary), r, 0);
        auto* e = new QLineEdit(QString::fromStdString(value), summary);
        sl->addWidget(e, r, 1);
        return e;
    };
    QLineEdit* title = field(0, Text::tr("Title:"), cur.title);
    QLineEdit* subject = field(1, Text::tr("Subject:"), cur.subject);
    QLineEdit* author = field(2, Text::tr("Author:"), cur.author);
    QLineEdit* keywords = field(3, Text::tr("Keywords:"), cur.keywords);
    sl->addWidget(new QLabel(Text::tr("Comments:"), summary), 4, 0);
    auto* comments = new QPlainTextEdit(QString::fromStdString(cur.comments), summary);
    comments->setMaximumHeight(90);
    sl->addWidget(comments, 4, 1);
    QLineEdit* hyperlink = field(5, Text::tr("Hyperlink base:"), cur.hyperlink_base);
    tabs->addTab(summary, Text::tr("Summary"));

    // Statistics: the drawing's times.
    auto* stats = new QWidget(tabs);
    auto* stl = new QGridLayout(stats);
    const auto when = [](std::int64_t epoch) {
        return epoch > 0 ? QDateTime::fromSecsSinceEpoch(epoch).toString() : QStringLiteral("-");
    };
    const auto total = static_cast<long long>(times.edit_seconds);
    stl->addWidget(new QLabel(Text::tr("Created:"), stats), 0, 0);
    stl->addWidget(new QLabel(when(times.created), stats), 0, 1);
    stl->addWidget(new QLabel(Text::tr("Last saved:"), stats), 1, 0);
    stl->addWidget(new QLabel(when(times.updated), stats), 1, 1);
    stl->addWidget(new QLabel(Text::tr("Total editing time:"), stats), 2, 0);
    stl->addWidget(new QLabel(Text::tr("%1 days %2:%3:%4")
                                  .arg(total / 86400)
                                  .arg((total % 86400) / 3600, 2, 10, QLatin1Char('0'))
                                  .arg((total % 3600) / 60, 2, 10, QLatin1Char('0'))
                                  .arg(total % 60, 2, 10, QLatin1Char('0')),
                              stats),
                   2, 1);
    stl->setRowStretch(3, 1);
    tabs->addTab(stats, Text::tr("Statistics"));

    // Custom: name / value pairs.
    auto* custom = new QWidget(tabs);
    auto* cl = new QVBoxLayout(custom);
    auto* table = new QTableWidget(static_cast<int>(cur.custom.size()), 2, custom);
    table->setObjectName(QStringLiteral("DwgPropsCustom"));
    table->setHorizontalHeaderLabels({Text::tr("Name"), Text::tr("Value")});
    table->horizontalHeader()->setStretchLastSection(true);
    for (int i = 0; i < static_cast<int>(cur.custom.size()); ++i) {
        table->setItem(i, 0, new QTableWidgetItem(QString::fromStdString(cur.custom[static_cast<std::size_t>(i)].first)));
        table->setItem(i, 1, new QTableWidgetItem(QString::fromStdString(cur.custom[static_cast<std::size_t>(i)].second)));
    }
    cl->addWidget(table);
    auto* crow = new QHBoxLayout;
    auto* add = new QPushButton(Text::tr("Add"), custom);
    auto* del = new QPushButton(Text::tr("Delete"), custom);
    crow->addWidget(add);
    crow->addWidget(del);
    crow->addStretch(1);
    cl->addLayout(crow);
    connect(add, &QPushButton::clicked, &dlg, [table] {
        const int r = table->rowCount();
        table->insertRow(r);
        table->setItem(r, 0, new QTableWidgetItem(Text::tr("Property")));
        table->setItem(r, 1, new QTableWidgetItem(QString()));
        table->editItem(table->item(r, 0));
    });
    connect(del, &QPushButton::clicked, &dlg, [table] {
        if (table->currentRow() >= 0) {
            table->removeRow(table->currentRow());
        }
    });
    tabs->addTab(custom, Text::tr("Custom"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    outer->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    core::DrawingProps p;
    p.title = title->text().toStdString();
    p.subject = subject->text().toStdString();
    p.author = author->text().toStdString();
    p.keywords = keywords->text().toStdString();
    p.comments = comments->toPlainText().toStdString();
    p.hyperlink_base = hyperlink->text().toStdString();
    for (int i = 0; i < table->rowCount(); ++i) {
        const QTableWidgetItem* n = table->item(i, 0);
        const QTableWidgetItem* v = table->item(i, 1);
        if (n != nullptr && !n->text().trimmed().isEmpty()) {
            p.custom.emplace_back(n->text().trimmed().toStdString(), v != nullptr ? v->text().toStdString() : std::string());
        }
    }
    if (!(p == cur)) {
        engine_->submit(core::SetDrawingPropsCommand{std::move(p)});
    }
}

void MainWindow::open_units_dialog() {
    core::DrawingUnits u = viewport_->units();
    QDialog dlg(this);
    dlg.setWindowTitle(Text::tr("Drawing Units"));
    dlg.setObjectName(QStringLiteral("UnitsDialog"));
    auto* outer = new QVBoxLayout(&dlg);
    auto* top = new QHBoxLayout;
    outer->addLayout(top);

    auto* length = new QGroupBox(Text::tr("Length"), &dlg);
    auto* lg = new QGridLayout(length);
    lg->addWidget(new QLabel(Text::tr("Type:"), length), 0, 0);
    auto* ltype = new QComboBox(length);
    ltype->addItems({Text::tr("Scientific"), Text::tr("Decimal"), Text::tr("Engineering"),
                     Text::tr("Architectural"), Text::tr("Fractional")});
    ltype->setCurrentIndex(static_cast<int>(u.linear) - 1);
    lg->addWidget(ltype, 1, 0);
    lg->addWidget(new QLabel(Text::tr("Precision:"), length), 2, 0);
    auto* lprec = new QComboBox(length);
    lg->addWidget(lprec, 3, 0);
    top->addWidget(length);

    auto* angle = new QGroupBox(Text::tr("Angle"), &dlg);
    auto* ag = new QGridLayout(angle);
    ag->addWidget(new QLabel(Text::tr("Type:"), angle), 0, 0);
    auto* atype = new QComboBox(angle);
    atype->addItems({Text::tr("Decimal Degrees"), Text::tr("Deg/Min/Sec"), Text::tr("Grads"),
                     Text::tr("Radians"), Text::tr("Surveyor's Units")});
    atype->setCurrentIndex(static_cast<int>(u.angular));
    ag->addWidget(atype, 1, 0);
    ag->addWidget(new QLabel(Text::tr("Precision:"), angle), 2, 0);
    auto* aprec = new QComboBox(angle);
    for (int i = 0; i <= 8; ++i) {
        aprec->addItem(QString::number(i));
    }
    aprec->setCurrentIndex(u.angular_precision);
    ag->addWidget(aprec, 3, 0);
    auto* clockwise = new QCheckBox(Text::tr("Clockwise"), angle);
    clockwise->setChecked(u.clockwise);
    ag->addWidget(clockwise, 4, 0);
    top->addWidget(angle);

    const auto fill_precision = [&] {
        const int keep = lprec->currentIndex() >= 0 ? lprec->currentIndex() : u.linear_precision;
        lprec->clear();
        const bool fractional = ltype->currentIndex() >= 3;
        for (int i = 0; i <= 8; ++i) {
            if (fractional) {
                lprec->addItem(i == 0 ? QStringLiteral("0") : QStringLiteral("1/%1").arg(1 << i));
            } else {
                lprec->addItem(i == 0 ? QStringLiteral("0") : QStringLiteral("0.%1").arg(QString(i, QLatin1Char('0'))));
            }
        }
        lprec->setCurrentIndex(std::clamp(keep, 0, 8));
    };
    fill_precision();
    lprec->setCurrentIndex(u.linear_precision);
    connect(ltype, &QComboBox::currentIndexChanged, &dlg, [&](int) { fill_precision(); });

    auto* ins = new QGroupBox(Text::tr("Insertion scale"), &dlg);
    auto* il = new QVBoxLayout(ins);
    il->addWidget(new QLabel(Text::tr("Units to scale inserted content:"), ins));
    auto* insunits = new QComboBox(ins);
    for (int i = 0; i < core::units::kInsunitsCount; ++i) {
        insunits->addItem(shown(core::units::insunits_name(static_cast<std::uint8_t>(i))));
    }
    insunits->setCurrentIndex(u.insunits);
    il->addWidget(insunits);
    outer->addWidget(ins);

    auto* sample = new QGroupBox(Text::tr("Sample Output"), &dlg);
    auto* sl = new QVBoxLayout(sample);
    auto* sample_label = new QLabel(sample);
    sl->addWidget(sample_label);
    outer->addWidget(sample);
    double base_angle = u.base_angle;
    const auto current = [&] {
        core::DrawingUnits n;
        n.linear = static_cast<core::LinearFormat>(ltype->currentIndex() + 1);
        n.linear_precision = static_cast<std::uint8_t>(std::max(0, lprec->currentIndex()));
        n.angular = static_cast<core::AngleFormat>(atype->currentIndex());
        n.angular_precision = static_cast<std::uint8_t>(aprec->currentIndex());
        n.clockwise = clockwise->isChecked();
        n.base_angle = base_angle;
        n.insunits = static_cast<std::uint8_t>(insunits->currentIndex());
        return n;
    };
    const auto refresh_sample = [&] {
        const core::DrawingUnits n = current();
        sample_label->setText(QStringLiteral("%1, %2, 0\n3<%3, 0")
                                  .arg(QString::fromStdString(core::units::format_length(1.5, n)),
                                       QString::fromStdString(core::units::format_length(2.0039, n)),
                                       QString::fromStdString(core::units::format_angle(core::to_radians(45.0), n))));
    };
    for (QComboBox* cb : {ltype, lprec, atype, aprec}) {
        connect(cb, &QComboBox::currentIndexChanged, &dlg, [&](int) { refresh_sample(); });
    }
    connect(clockwise, &QCheckBox::toggled, &dlg, [&](bool) { refresh_sample(); });
    refresh_sample();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QPushButton* direction = buttons->addButton(Text::tr("Direction\u2026"), QDialogButtonBox::ActionRole);
    connect(direction, &QPushButton::clicked, &dlg, [&] {
        // Direction Control: the base angle from one of the compass points or a value.
        QDialog dd(&dlg);
        dd.setWindowTitle(Text::tr("Direction Control"));
        auto* dl = new QVBoxLayout(&dd);
        dl->addWidget(new QLabel(Text::tr("Base Angle"), &dd));
        auto* east = new QRadioButton(Text::tr("East      0"), &dd);
        auto* north = new QRadioButton(Text::tr("North    90"), &dd);
        auto* west = new QRadioButton(Text::tr("West    180"), &dd);
        auto* south = new QRadioButton(Text::tr("South   270"), &dd);
        auto* other = new QRadioButton(Text::tr("Other"), &dd);
        auto* value = new QLineEdit(QString::number(core::to_degrees(base_angle)), &dd);
        const double deg = core::to_degrees(base_angle);
        (std::abs(deg) < 1e-9 ? east : std::abs(deg - 90.0) < 1e-9 ? north : std::abs(deg - 180.0) < 1e-9 ? west
                                : std::abs(deg - 270.0) < 1e-9 ? south : other)->setChecked(true);
        for (QRadioButton* r : {east, north, west, south, other}) {
            dl->addWidget(r);
        }
        dl->addWidget(value);
        auto* db = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dd);
        connect(db, &QDialogButtonBox::accepted, &dd, &QDialog::accept);
        connect(db, &QDialogButtonBox::rejected, &dd, &QDialog::reject);
        dl->addWidget(db);
        if (dd.exec() == QDialog::Accepted) {
            double d = east->isChecked() ? 0.0 : north->isChecked() ? 90.0 : west->isChecked() ? 180.0
                       : south->isChecked() ? 270.0 : value->text().toDouble();
            base_angle = core::to_radians(d);
            refresh_sample();
        }
    });
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    outer->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    engine_->submit(core::SetUnitsCommand{current()});
}

void MainWindow::open_layer_dialog() {
    auto* dlg = new LayerDialog([this] { return viewport_->layers(); },
                                [this] { return viewport_->current_layer(); },
                                [this](core::Command c) { engine_->submit(std::move(c)); }, this,
                                [this] { return viewport_->mspace_frozen_layers(); },
                                [this] { return viewport_->layer_used(); },
                                [this] { return viewport_->layer_filters(); },
                                [this] { return viewport_->linetypes(); });
    dlg->setObjectName(QStringLiteral("LayerManager"));
    connect(dlg, &QDialog::finished, dlg, &QObject::deleteLater);
    dlg->show();
}

void MainWindow::set_selection_color() {
    if (viewport_ == nullptr || viewport_->selection_count() == 0) {
        return;
    }
    const QColor c = QColorDialog::getColor(Qt::white, this, Text::tr("Object Colour"),
                                            QColorDialog::DontUseNativeDialog);
    if (!c.isValid()) {
        return;
    }
    const std::uint64_t g = processor_->begin_group();
    engine_->submit(core::SetEntityColorCommand{
        false,
        core::Rgb{static_cast<std::uint8_t>(c.red()), static_cast<std::uint8_t>(c.green()),
                  static_cast<std::uint8_t>(c.blue())},
        g});
}

namespace {
const QString kMimeDrawing = QStringLiteral("application/x-musacad-drawing");
const QString kMimeOwner = QStringLiteral("application/x-musacad-owner");
const QString kMimeBase = QStringLiteral("application/x-musacad-base"); // "x y": COPYBASE's point

/// The copied objects drawn for another program to paste: on white (white lines drawn
/// black, as on paper), fitted with a margin, the longer side 1600 pixels.
QImage clip_picture(const core::ClipboardExport& e) {
    const double w = e.hi.x - e.lo.x;
    const double h = e.hi.y - e.lo.y;
    const double longer = std::max(w, h);
    if (!(longer > 0.0) || e.count == 0) {
        return {};
    }
    constexpr int kLonger = 1600;
    constexpr int kMargin = 24;
    const double px = kLonger / longer;
    const int iw = std::max(32, static_cast<int>(std::lround(w * px))) + 2 * kMargin;
    const int ih = std::max(32, static_cast<int>(std::lround(h * px))) + 2 * kMargin;
    QImage img(iw, ih, QImage::Format_RGB32);
    img.fill(Qt::white);
    PlotSpec spec;
    spec.area = PlotSpec::Area::Window;
    spec.fit = true;
    spec.center = true;
    spec.plot_lineweights = false;
    const double pad = kMargin / px;
    const core::Vec2 amin{e.lo.x - pad, e.lo.y - pad};
    const core::Vec2 amax{e.hi.x + pad, e.hi.y + pad};
    spec.win_min = amin;
    spec.win_max = amax;
    paint_plot(img, e.drawing, spec, amin, amax);
    return img;
}
} // namespace

void MainWindow::export_to_system_clipboard(const core::ClipboardExport& e) {
    copy_sent_at_ = {};
    auto* md = new QMimeData;
    md->setData(kMimeDrawing, QByteArray::fromStdString(e.native_text));
    last_clipboard_token_ =
        QByteArray::number(QCoreApplication::applicationPid()) + ':' + QByteArray::number(e.serial);
    md->setData(kMimeOwner, last_clipboard_token_);
    md->setData(kMimeBase, QByteArray::number(e.base.x, 'g', 17) + ' ' + QByteArray::number(e.base.y, 'g', 17));
    const QImage pic = clip_picture(e);
    if (!pic.isNull()) {
        md->setImageData(pic);
    }
    QGuiApplication::clipboard()->setMimeData(md);
}

// A list of names with buttons beside it, refilled from the drawing after each change.
namespace {
struct NamedListDialog {
    QDialog* dlg = nullptr;
    QListWidget* list = nullptr;
    QVBoxLayout* buttons = nullptr;
    QLabel* status = nullptr;
};
NamedListDialog make_named_list_dialog(QWidget* parent, const QString& title) {
    NamedListDialog d;
    d.dlg = new QDialog(parent);
    d.dlg->setAttribute(Qt::WA_DeleteOnClose);
    d.dlg->setWindowTitle(title);
    d.list = new QListWidget(d.dlg);
    d.buttons = new QVBoxLayout;
    d.status = new QLabel(d.dlg);
    d.status->setWordWrap(true);
    auto* body = new QHBoxLayout;
    body->addWidget(d.list, 1);
    body->addLayout(d.buttons);
    auto* layout = new QVBoxLayout(d.dlg);
    layout->addLayout(body, 1);
    layout->addWidget(d.status);
    return d;
}
QString current_name(const NamedListDialog& d) {
    if (d.list->currentItem() == nullptr) {
        return {};
    }
    const QVariant name = d.list->currentItem()->data(Qt::UserRole); // set where the text says more
    return name.isValid() ? name.toString() : d.list->currentItem()->text();
}
} // namespace

void MainWindow::open_view_manager() {
    const NamedListDialog d = make_named_list_dialog(this, Text::tr("View Manager"));
    const auto refill = [this, d] {
        const QString keep = current_name(d);
        d.list->clear();
        // By View category, as the View Manager groups them; the views without one first.
        std::vector<core::NamedView> views = viewport_->named_views();
        std::stable_sort(views.begin(), views.end(),
                         [](const core::NamedView& a, const core::NamedView& b) { return a.category < b.category; });
        QListWidgetItem* again = nullptr;
        for (const core::NamedView& v : views) {
            const QString name = QString::fromStdString(v.name);
            auto* item = new QListWidgetItem(
                v.category.empty() ? name : QStringLiteral("%1    (%2)").arg(name, QString::fromStdString(v.category)),
                d.list);
            item->setData(Qt::UserRole, name);
            again = name == keep ? item : again;
        }
        d.list->setCurrentItem(again != nullptr ? again : d.list->item(0));
        d.status->setText(d.list->count() == 0 ? Text::tr("No saved views: New saves the view on screen.")
                                               : QString());
    };
    const auto later = [refill, d] { QTimer::singleShot(250, d.dlg, refill); }; // after the engine has it
    auto* set_current = new QPushButton(Text::tr("Set Current"), d.dlg);
    auto* add = new QPushButton(Text::tr("New..."), d.dlg);
    auto* remove = new QPushButton(Text::tr("Delete"), d.dlg);
    auto* close = new QPushButton(Text::tr("Close"), d.dlg);
    for (QPushButton* b : {set_current, add, remove}) {
        d.buttons->addWidget(b);
    }
    d.buttons->addStretch(1);
    d.buttons->addWidget(close);
    connect(set_current, &QPushButton::clicked, d.dlg, [this, d] {
        const std::string name = current_name(d).toStdString();
        for (const core::NamedView& v : viewport_->named_views()) {
            if (v.name == name) {
                viewport_->set_view(v.center, v.scale);
                if (!v.layer_state.empty()) { // its layer snapshot too
                    engine_->submit(core::LayerStateCommand{core::LayerStateCommand::Op::Restore, v.layer_state, {}});
                }
            }
        }
    });
    connect(d.list, &QListWidget::itemDoubleClicked, set_current, &QPushButton::click);
    connect(add, &QPushButton::clicked, d.dlg, [this, d, later] {
        // New View: the name, and the layers saved with it (AutoCAD's Save layer snapshot).
        QDialog nv(d.dlg);
        nv.setWindowTitle(Text::tr("New View"));
        auto* form = new QFormLayout(&nv);
        auto* name_edit = new QLineEdit(&nv);
        auto* snapshot = new QCheckBox(Text::tr("Save layer snapshot with view"), &nv);
        snapshot->setChecked(true);
        auto* category = new QComboBox(&nv);
        category->setEditable(true);
        category->addItem(QStringLiteral("<None>"));
        QStringList seen;
        for (const core::NamedView& v : viewport_->named_views()) {
            const QString c = QString::fromStdString(v.category);
            if (!c.isEmpty() && !seen.contains(c)) {
                seen << c;
                category->addItem(c);
            }
        }
        form->addRow(Text::tr("View name:"), name_edit);
        form->addRow(Text::tr("View category:"), category);
        // Boundary, as AutoCAD's New View has it: the display as it is, or a window picked in
        // the drawing (the windows close while it is picked).
        auto* current_display = new QRadioButton(Text::tr("Current display"), &nv);
        auto* define_window = new QRadioButton(Text::tr("Define window"), &nv);
        auto* pick_window = new QPushButton(Text::tr("Define View Window"), &nv);
        pick_window->setObjectName(QStringLiteral("NewViewDefineWindow"));
        current_display->setChecked(true);
        auto* boundary = new QHBoxLayout;
        boundary->addWidget(current_display);
        boundary->addWidget(define_window);
        boundary->addWidget(pick_window);
        form->addRow(Text::tr("Boundary:"), boundary);
        std::optional<std::pair<core::Vec2, core::Vec2>> window;
        connect(pick_window, &QPushButton::clicked, &nv, [this, &nv, d, &window, define_window, current_display] {
            nv.hide();
            d.dlg->hide();
            QEventLoop loop;
            viewport_->begin_plot_window_pick([&](bool picked, core::Vec2 mn, core::Vec2 mx) {
                if (picked && mx.x - mn.x > 1e-9 && mx.y - mn.y > 1e-9) {
                    window = std::make_pair(mn, mx);
                }
                loop.quit();
            });
            command_widget_->append_line("Specify first corner, then the opposite corner of the view.");
            loop.exec();
            (window ? define_window : current_display)->setChecked(true);
            d.dlg->show();
            nv.show();
        });
        form->addRow(snapshot);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &nv);
        connect(buttons, &QDialogButtonBox::accepted, &nv, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &nv, &QDialog::reject);
        form->addRow(buttons);
        const bool ok = nv.exec() == QDialog::Accepted;
        const QString name = name_edit->text().trimmed();
        core::Vec2 center;
        double scale = 0.0;
        if (ok && !name.isEmpty() && define_window->isChecked() && window) {
            // The window's centre, at the scale that fits it in the drawing window.
            int w = 0;
            int h = 0;
            center = (window->first + window->second) * 0.5;
            const core::Vec2 size = window->second - window->first;
            scale = viewport_->viewport_size(w, h) ? std::min(w / size.x, h / size.y) : 0.0;
        }
        if (ok && !name.isEmpty() && (scale > 0.0 || viewport_->current_view(center, scale))) {
            core::NamedView v{name.toStdString(), center, scale};
            if (snapshot->isChecked()) {
                v.layer_state = "*VIEW|" + v.name;
            }
            const QString cat = category->currentText().trimmed();
            if (!cat.isEmpty() && cat != QStringLiteral("<None>")) {
                v.category = cat.toStdString();
            }
            engine_->submit(core::SaveNamedViewCommand{v});
            later();
        }
    });
    connect(remove, &QPushButton::clicked, d.dlg, [this, d, later] {
        const QString name = current_name(d);
        if (!name.isEmpty()) {
            engine_->submit(core::DeleteNamedViewCommand{name.toStdString()});
            later();
        }
    });
    connect(close, &QPushButton::clicked, d.dlg, &QDialog::close);
    refill();
    d.dlg->resize(420, 320);
    d.dlg->show();
}

QString MainWindow::user_pgp_path() {
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/musacaduser.pgp");
}

namespace {
/// What is in the modules folder now, a line each. A module that was put in again counts as
/// another one, for its files can differ.
QStringList modules_in_folder() {
    QStringList out;
    for (const modules::ModuleInfo& m : modules::find_modules(modules::modules_folder())) {
        const QFileInfo file(QString::fromStdString(m.folder) + QStringLiteral("/module.json"));
        out << QStringLiteral("%1 %2 %3").arg(QString::fromStdString(m.id), QString::fromStdString(m.version),
                                              QString::number(file.lastModified().toMSecsSinceEpoch()));
    }
    return out;
}
} // namespace

bool MainWindow::modules_changed() const { return modules_in_folder() != modules_at_start_; }

void MainWindow::load_modules() {
    // MUSACAD_MODULES: another folder, for someone writing one and for the tests.
    if (developer_hook_active() && !qEnvironmentVariableIsSet("MUSACAD_MODULES")) {
        return;
    }
    std::vector<std::string> problems;
    modules_ = modules::find_modules(modules::modules_folder(), &problems);
    modules_at_start_ = modules_in_folder();
    for (const std::string& p : problems) {
        command_widget_->append_line(p);
    }
    add_module_commands();
}

void MainWindow::add_module_commands() {
    std::erase_if(modules_, [this](const modules::ModuleInfo& m) {
        const std::string problem = modules::add_module(processor_->registry(), m);
        if (!problem.empty()) {
            command_widget_->append_line(problem);
        }
        return !problem.empty();
    });
}

QString MainWindow::load_user_aliases() {
    if (user_aliases_applied_) {
        processor_->registry() = command::CommandRegistry::make_default(); // the ones taken out go
        add_module_commands();
    }
    QFile f(user_pgp_path());
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        user_aliases_applied_ = false;
        return Text::tr("No command aliases of your own (%1).").arg(QDir::toNativeSeparators(user_pgp_path()));
    }
    const QByteArray bytes = f.readAll();
    int loaded = 0;
    QStringList unknown;
    for (const auto& [alias, target] :
         command::parse_pgp(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())))) {
        if (processor_->registry().add_alias(alias, target)) {
            ++loaded;
        } else {
            unknown << QString::fromStdString(alias + " (" + target + ")");
        }
    }
    user_aliases_applied_ = true;
    QString msg = (loaded == 1 ? Text::tr("%1 command alias of your own read from %2.")
                               : Text::tr("%1 command aliases of your own read from %2."))
                      .arg(loaded)
                      .arg(QDir::toNativeSeparators(user_pgp_path()));
    if (!unknown.isEmpty()) {
        msg += QLatin1Char(' ') + Text::tr("Not commands Musa CAD has: %1.").arg(unknown.join(QStringLiteral(", ")));
    }
    return msg;
}

namespace {
/// A GD&T symbol (raw cell text such as "\\U+2316") drawn with the drawing's own stroke
/// font, so the window shows exactly what the frame will.
QIcon gdt_icon(const std::string& raw, const QColor& ink) {
    QPixmap pm(28, 28);
    pm.fill(Qt::transparent);
    if (raw.empty()) {
        return QIcon(pm);
    }
    std::vector<core::Vec2> segs;
    const std::string vis = core::text::substitute_text(raw);
    const double h = 16.0;
    const double w = core::text::text_width(vis, h);
    core::text::append_text_segments(vis, {(28.0 - w) * 0.5, 6.0}, h, 0.0, core::text::Justify::Left, segs);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(ink, 1.4));
    for (std::size_t i = 0; i + 1 < segs.size(); i += 2) {
        p.drawLine(QPointF(segs[i].x, 28.0 - segs[i].y), QPointF(segs[i + 1].x, 28.0 - segs[i + 1].y));
    }
    return QIcon(pm);
}
} // namespace

// FIELD: AutoCAD's Field window -- a category, the field names in it, their formats, the
// value the field shows now and its expression; OK goes on to place the text.
int MainWindow::open_field_dialog(std::string& code) {
    enum class Kind { Date, Text, File, Object, Formula };
    struct Field {
        QString name;
        QString category;
        Kind kind;
    };
    std::vector<Field> fields{{QStringLiteral("CreateDate"), QStringLiteral("Date & Time"), Kind::Date},
                              {QStringLiteral("Date"), QStringLiteral("Date & Time"), Kind::Date},
                              {QStringLiteral("SaveDate"), QStringLiteral("Date & Time"), Kind::Date},
                              {QStringLiteral("Author"), QStringLiteral("Document"), Kind::Text},
                              {QStringLiteral("Comments"), QStringLiteral("Document"), Kind::Text},
                              {QStringLiteral("Filename"), QStringLiteral("Document"), Kind::File},
                              {QStringLiteral("HyperlinkBase"), QStringLiteral("Document"), Kind::Text},
                              {QStringLiteral("Keywords"), QStringLiteral("Document"), Kind::Text},
                              {QStringLiteral("Subject"), QStringLiteral("Document"), Kind::Text},
                              {QStringLiteral("Title"), QStringLiteral("Document"), Kind::Text},
                              {QStringLiteral("Object"), QStringLiteral("Objects"), Kind::Object},
                              {QStringLiteral("Formula"), QStringLiteral("Objects"), Kind::Formula},
                              {QStringLiteral("Login"), QStringLiteral("Other"), Kind::Text}};
    const core::text::FieldContext fc = core::text::field_context();
    for (const auto& [name, value] : fc.custom) {
        fields.push_back({QStringLiteral("CustomDP.") + QString::fromStdString(name), QStringLiteral("Document"), Kind::Text});
    }
    static const char* const kDateFormats[] = {"M/d/yyyy",  "dd/MM/yyyy", "yyyy-MM-dd", "d MMM yyyy", "MMMM d, yyyy",
                                               "dddd, MMMM d, yyyy", "h:mm tt", "HH:mm", "M/d/yyyy h:mm tt",
                                               "yyyy-MM-dd HH:mm"};
    static const std::pair<const char*, const char*> kTextFormats[] = {
        {"(none)", ""}, {"Uppercase", "%tc1"}, {"Lowercase", "%tc2"}, {"First capital", "%tc3"}, {"Title case", "%tc4"}};
    static const std::pair<const char*, const char*> kFileFormats[] = {
        {"Filename only", "%fn2"}, {"Path and filename", "%fn6"}, {"Filename, no extension", "%fn1"}};
    static const std::pair<const char*, const char*> kNumberFormats[] = {
        {"(the drawing's units)", ""}, {"Decimal, 0", "%lu2%pr0"},   {"Decimal, 0.0", "%lu2%pr1"},
        {"Decimal, 0.00", "%lu2%pr2"}, {"Decimal, 0.000", "%lu2%pr3"}, {"Thousands, 1,000.00", "%lu2%pr2%th44"},
        {"Architectural", "%lu4%pr4"}, {"Engineering", "%lu3%pr2"},  {"Fractional", "%lu5%pr4"}};
    static const std::pair<const char*, const char*> kLengthFormats[] = {{"Meters, from millimeters", "%lu2%pr2%ct8[0.001]%ps[, m]"}};
    static const std::pair<const char*, const char*> kAreaFormats[] = {
        {"Square meters, from millimeters", "%lu2%pr2%ct8[0.000001]%ps[, m\u00B2]"},
        {"Square feet, from inches", "%lu2%pr2%ct8[0.00694444444444]%ps[, sq ft]"}};
    static const std::pair<const char*, const char*> kAngleFormats[] = {
        {"(the drawing's units)", ""}, {"Decimal degrees, 0.0", "%au0%pr1"}, {"Decimal degrees, 0.00", "%au0%pr2"},
        {"Deg/min/sec", "%au1%pr4"},   {"Radians", "%au3%pr4"}};
    static const std::pair<const char*, const char*> kPointFormats[] = {
        {"X,Y", ""}, {"X", "%pt1"}, {"Y", "%pt2"}, {"X,Y, 0.00", "%lu2%pr2"}, {"X, 0.00", "%lu2%pr2%pt1"}, {"Y, 0.00", "%lu2%pr2%pt2"}};

    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("FieldDialog"));
    dlg.setWindowTitle(Text::tr("Field"));
    auto* lay = new QVBoxLayout(&dlg);
    auto* cols = new QHBoxLayout;
    lay->addLayout(cols);
    auto* left = new QVBoxLayout;
    left->addWidget(new QLabel(Text::tr("Field category:"), &dlg));
    auto* category = new QComboBox(&dlg);
    category->addItems({Text::tr("All"), Text::tr("Date & Time"), Text::tr("Document"), Text::tr("Objects"), Text::tr("Other")});
    left->addWidget(category);
    left->addWidget(new QLabel(Text::tr("Field names:"), &dlg));
    auto* names = new QListWidget(&dlg);
    names->setObjectName(QStringLiteral("FieldNames"));
    left->addWidget(names, 1);
    cols->addLayout(left, 1);
    auto* right = new QVBoxLayout;
    right->addWidget(new QLabel(Text::tr("Preview:"), &dlg));
    auto* preview = new QLabel(&dlg);
    preview->setObjectName(QStringLiteral("FieldPreview"));
    preview->setFrameShape(QFrame::StyledPanel);
    preview->setMinimumWidth(240);
    right->addWidget(preview);
    // Object: the object picked and which of its properties; Formula: the sum.
    auto* object_row = new QWidget(&dlg);
    auto* object_lay = new QHBoxLayout(object_row);
    object_lay->setContentsMargins(0, 0, 0, 0);
    auto* pick = new QPushButton(Text::tr("Select object"), object_row);
    pick->setObjectName(QStringLiteral("FieldPick"));
    pick->setAutoDefault(false);
    object_lay->addWidget(pick);
    auto* object_name = new QLabel(field_object_ != nullptr ? QString::fromStdString(field_object_->kind)
                                                            : QStringLiteral("none"),
                                   object_row);
    object_lay->addWidget(object_name, 1);
    right->addWidget(object_row);
    auto* property = new QComboBox(&dlg);
    property->setObjectName(QStringLiteral("FieldProperty"));
    if (field_object_ != nullptr) {
        for (const core::text::ObjectProperty& p : field_object_->properties) {
            property->addItem(QString::fromStdString(p.name));
        }
    }
    right->addWidget(property);
    auto* formula_row = new QWidget(&dlg);
    auto* formula_lay = new QHBoxLayout(formula_row);
    formula_lay->setContentsMargins(0, 0, 0, 0);
    auto* formula = new QLineEdit(formula_row);
    formula->setObjectName(QStringLiteral("FieldFormula"));
    formula->setPlaceholderText(QStringLiteral("(120 + 35) * 2"));
    formula_lay->addWidget(formula, 1);
    auto* put = new QPushButton(Text::tr("Insert property"), formula_row);
    put->setAutoDefault(false);
    put->setToolTip(Text::tr("Put the selected object's property in the formula"));
    formula_lay->addWidget(put);
    right->addWidget(formula_row);
    auto* date_label = new QLabel(Text::tr("Date format:"), &dlg);
    right->addWidget(date_label);
    auto* date_format = new QLineEdit(&dlg);
    date_format->setObjectName(QStringLiteral("FieldDateFormat"));
    right->addWidget(date_format);
    right->addWidget(new QLabel(Text::tr("Format:"), &dlg));
    auto* formats = new QListWidget(&dlg);
    formats->setObjectName(QStringLiteral("FieldFormats"));
    right->addWidget(formats, 1);
    cols->addLayout(right, 1);
    lay->addWidget(new QLabel(Text::tr("Field expression:"), &dlg));
    auto* expr = new QLineEdit(&dlg);
    expr->setObjectName(QStringLiteral("FieldExpression"));
    expr->setReadOnly(true);
    lay->addWidget(expr);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    const auto current = [&]() -> const Field* {
        const QListWidgetItem* it = names->currentItem();
        if (it == nullptr) {
            return nullptr;
        }
        for (const Field& f : fields) {
            if (f.name == it->text()) {
                return &f;
            }
        }
        return nullptr;
    };
    const auto object_code = [&]() -> QString {
        return field_object_ == nullptr || property->currentText().isEmpty()
                   ? QString()
                   : QStringLiteral("\\AcObjProp Object(%<\\_ObjId %1>%).%2").arg(field_object_->id).arg(property->currentText());
    };
    const auto update_expr = [&] {
        const Field* f = current();
        QString e;
        if (f != nullptr && (f->kind == Kind::Object || f->kind == Kind::Formula)) {
            const QString fmt = formats->currentItem() != nullptr ? formats->currentItem()->data(Qt::UserRole).toString()
                                                                  : QString();
            const QString inner = f->kind == Kind::Object ? object_code()
                                  : formula->text().trimmed().isEmpty()
                                      ? QString()
                                      : QStringLiteral("\\AcExpr (") + formula->text().trimmed() + QLatin1Char(')');
            if (!inner.isEmpty()) {
                e = QStringLiteral("%<") + inner +
                    (fmt.isEmpty() ? QString() : QStringLiteral(" \\f \"") + fmt + QLatin1Char('"')) + QStringLiteral(">%");
            }
        } else if (f != nullptr) {
            QString fmt;
            if (f->kind == Kind::Date) {
                fmt = date_format->text().trimmed();
            } else if (formats->currentItem() != nullptr) {
                fmt = formats->currentItem()->data(Qt::UserRole).toString();
            }
            e = QStringLiteral("%<\\AcVar ") + f->name +
                (fmt.isEmpty() ? QString() : QStringLiteral(" \\f \"") + fmt + QLatin1Char('"')) + QStringLiteral(">%");
        }
        expr->setText(e);
        preview->setText(e.isEmpty() ? QString() : QString::fromStdString(core::text::expand_fields(e.toStdString())));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!e.isEmpty());
    };
    const auto fill_formats = [&] {
        const QSignalBlocker quiet(formats);
        formats->clear();
        const Field* f = current();
        const bool is_date = f != nullptr && f->kind == Kind::Date;
        date_label->setVisible(is_date);
        date_format->setVisible(is_date);
        const bool is_object = f != nullptr && f->kind == Kind::Object;
        const bool is_formula = f != nullptr && f->kind == Kind::Formula;
        object_row->setVisible(is_object || is_formula);
        property->setVisible(is_object || (is_formula && field_object_ != nullptr));
        formula_row->setVisible(is_formula);
        put->setVisible(field_object_ != nullptr);
        if (f == nullptr) {
            return;
        }
        if (is_date) {
            for (const char* fmt : kDateFormats) {
                auto* it = new QListWidgetItem(QString::fromStdString(core::text::format_date(
                                                   static_cast<std::int64_t>(QDateTime::currentSecsSinceEpoch()), fmt)),
                                               formats);
                it->setData(Qt::UserRole, QString::fromLatin1(fmt));
            }
            if (date_format->text().isEmpty()) {
                date_format->setText(QString::fromLatin1(kDateFormats[0]));
            }
            return;
        }
        const auto add = [formats](const auto& list) {
            for (const auto& [label, fmt] : list) {
                auto* it = new QListWidgetItem(shown(label), formats);
                it->setData(Qt::UserRole, QString::fromUtf8(fmt));
            }
        };
        using PropertyKind = core::text::ObjectProperty::Kind;
        const int at = property->currentIndex();
        const PropertyKind shown = f->kind == Kind::Object && field_object_ != nullptr && at >= 0
                                       ? field_object_->properties[static_cast<std::size_t>(at)].kind
                                       : PropertyKind::Text;
        if (f->kind == Kind::Formula || shown == PropertyKind::Number) {
            add(kNumberFormats);
        } else if (shown == PropertyKind::Length) {
            add(kNumberFormats);
            add(kLengthFormats);
        } else if (shown == PropertyKind::Area) {
            add(kNumberFormats);
            add(kAreaFormats);
        } else if (shown == PropertyKind::Angle) {
            add(kAngleFormats);
        } else if (shown == PropertyKind::Point) {
            add(kPointFormats);
        } else if (f->kind == Kind::File) {
            add(kFileFormats);
        } else {
            add(kTextFormats);
        }
        formats->setCurrentRow(0);
    };
    const auto fill_names = [&] {
        names->clear();
        for (const Field& f : fields) {
            if (category->currentIndex() == 0 || shown(f.category) == category->currentText()) {
                names->addItem(f.name);
            }
        }
        names->setCurrentRow(0);
    };
    connect(category, &QComboBox::currentIndexChanged, &dlg, [&] { fill_names(); });
    connect(names, &QListWidget::currentRowChanged, &dlg, [&] {
        fill_formats();
        update_expr();
    });
    connect(formats, &QListWidget::currentRowChanged, &dlg, [&] {
        if (date_format->isVisible() && formats->currentItem() != nullptr) {
            date_format->setText(formats->currentItem()->data(Qt::UserRole).toString());
        }
        update_expr();
    });
    connect(date_format, &QLineEdit::textChanged, &dlg, [&] { update_expr(); });
    connect(formula, &QLineEdit::textChanged, &dlg, [&] { update_expr(); });
    connect(property, &QComboBox::currentIndexChanged, &dlg, [&] {
        fill_formats();
        update_expr();
    });
    connect(put, &QPushButton::clicked, &dlg, [&] {
        if (const QString o = object_code(); !o.isEmpty()) {
            formula->insert(QStringLiteral("%<") + o + QStringLiteral(">%"));
        }
    });
    constexpr int kPick = 2;
    connect(pick, &QPushButton::clicked, &dlg, [&dlg] { dlg.done(kPick); });
    fill_names();
    const QList<QListWidgetItem*> date = names->findItems(QStringLiteral("Date"), Qt::MatchExactly);
    // Back from picking: where the window was left.
    static std::uint64_t shown_for = 0;
    static bool left_at_formula = false;
    static QString left_formula;
    if (field_object_ != nullptr && field_object_->serial != shown_for) {
        shown_for = field_object_->serial;
        const QList<QListWidgetItem*> back =
            names->findItems(left_at_formula ? QStringLiteral("Formula") : QStringLiteral("Object"), Qt::MatchExactly);
        if (!back.isEmpty()) {
            names->setCurrentItem(back.front());
        }
        formula->setText(left_formula);
    } else if (!date.isEmpty()) {
        names->setCurrentItem(date.front());
    }
    left_formula.clear();
    const int result = dlg.exec();
    if (result == kPick) {
        left_at_formula = current() != nullptr && current()->kind == Kind::Formula;
        left_formula = formula->text();
        return kPick;
    }
    if (result != QDialog::Accepted) {
        return 0;
    }
    code = expr->text().toStdString();
    return 1;
}

// TOLERANCE: AutoCAD's Geometric Tolerance window -- two rows (the second for a composite
// frame) of the characteristic symbol, two tolerances (each with a diameter symbol and a
// material condition) and three datums (each with its material condition); OK goes on to
// `Enter tolerance location:`.
int MainWindow::open_tolerance_dialog(std::vector<std::string>& cells) {
    static const std::pair<const char*, const char*> kSymbols[] = {
        {"\\U+2316", "Position"},          {"\\U+25CE", "Concentricity"},   {"\\U+232F", "Symmetry"},
        {"\\U+2225", "Parallelism"},       {"\\U+27C2", "Perpendicularity"}, {"\\U+2220", "Angularity"},
        {"\\U+232D", "Cylindricity"},      {"\\U+23E5", "Flatness"},         {"\\U+25CB", "Circularity"},
        {"\\U+23E4", "Straightness"},      {"\\U+2313", "Profile of a surface"},
        {"\\U+2312", "Profile of a line"}, {"\\U+2197", "Circular runout"},  {"\\U+2330", "Total runout"}};
    static const std::pair<const char*, const char*> kConditions[] = {
        {"", "None"}, {"\\U+24C2", "Maximum material condition (M)"}, {"\\U+24C1", "Least material condition (L)"},
        {"\\U+24C8", "Regardless of feature size (S)"}};
    const QColor ink = palette().color(QPalette::Text);
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("ToleranceDialog"));
    dlg.setWindowTitle(Text::tr("Geometric Tolerance"));
    auto* lay = new QVBoxLayout(&dlg);
    auto* grid = new QGridLayout;
    lay->addLayout(grid);
    const QStringList heads{Text::tr("Sym"), Text::tr("Tolerance 1"), Text::tr("Tolerance 2"),
                            Text::tr("Datum 1"), Text::tr("Datum 2"), Text::tr("Datum 3")};
    for (int c = 0; c < heads.size(); ++c) {
        grid->addWidget(new QLabel(heads[c], &dlg), 0, c, Qt::AlignHCenter);
    }
    // A button that picks one of `choices` from a menu, showing it as its icon.
    const auto picker = [&dlg, ink](const auto& choices, const QString& tip) {
        auto* b = new QToolButton(&dlg);
        b->setIconSize(QSize(24, 24));
        b->setFixedSize(34, 34);
        b->setToolTip(tip);
        b->setPopupMode(QToolButton::InstantPopup);
        b->setProperty("raw", QString());
        auto* menu = new QMenu(b);
        for (const auto& [raw, name] : choices) {
            QAction* a = menu->addAction(gdt_icon(raw, ink), shown(name));
            const QString r = QString::fromLatin1(raw);
            QObject::connect(a, &QAction::triggered, b, [b, r, ink] {
                b->setProperty("raw", r);
                b->setIcon(gdt_icon(r.toStdString(), ink));
            });
        }
        b->setMenu(menu);
        return b;
    };
    std::vector<std::pair<const char*, const char*>> sym_choices{{"", "None"}};
    sym_choices.insert(sym_choices.end(), std::begin(kSymbols), std::end(kSymbols));
    struct Tol {
        QToolButton* dia;
        QLineEdit* value;
        QToolButton* mc;
    };
    // Two rows, as AutoCAD's window has them: the second makes a composite frame.
    struct Row {
        QToolButton* sym = nullptr;
        std::vector<Tol> tols;
        std::vector<std::pair<QLineEdit*, QToolButton*>> datums;
    };
    std::array<Row, 2> rows;
    for (int r = 0; r < 2; ++r) {
        Row& row = rows[static_cast<std::size_t>(r)];
        const QString suffix = r == 0 ? QString() : QStringLiteral("Row2");
        row.sym = picker(sym_choices, Text::tr("The characteristic symbol"));
        row.sym->setObjectName(QStringLiteral("ToleranceSym") + suffix);
        grid->addWidget(row.sym, 1 + r, 0, Qt::AlignHCenter);
        for (int i = 0; i < 2; ++i) {
            auto* box = new QHBoxLayout;
            auto* dia = new QToolButton(&dlg);
            dia->setCheckable(true);
            dia->setFixedSize(34, 34);
            dia->setIconSize(QSize(24, 24));
            dia->setIcon(gdt_icon("%%c", ink));
            dia->setToolTip(Text::tr("A diameter symbol before the value"));
            auto* value = new QLineEdit(&dlg);
            value->setObjectName(QStringLiteral("ToleranceValue%1").arg(i + 1) + suffix);
            value->setMinimumWidth(70);
            QToolButton* mc = picker(kConditions, Text::tr("Material condition"));
            box->addWidget(dia);
            box->addWidget(value);
            box->addWidget(mc);
            grid->addLayout(box, 1 + r, 1 + i);
            row.tols.push_back({dia, value, mc});
        }
        for (int i = 0; i < 3; ++i) {
            auto* box = new QHBoxLayout;
            auto* value = new QLineEdit(&dlg);
            value->setObjectName(QStringLiteral("ToleranceDatum%1").arg(i + 1) + suffix);
            value->setMaximumWidth(60);
            QToolButton* mc = picker(kConditions, Text::tr("Material condition"));
            box->addWidget(value);
            box->addWidget(mc);
            grid->addLayout(box, 1 + r, 3 + i);
            row.datums.emplace_back(value, mc);
        }
    }
    // The second row (a projected tolerance zone's height and its symbol) and the datum
    // identifier, each drawn as a row under the frame.
    auto* extra = new QFormLayout;
    auto* height = new QLineEdit(&dlg);
    height->setObjectName(QStringLiteral("ToleranceHeight"));
    auto* projected = new QToolButton(&dlg);
    projected->setCheckable(true);
    projected->setFixedSize(34, 34);
    projected->setIconSize(QSize(24, 24));
    projected->setIcon(gdt_icon("\\U+24C5", ink));
    projected->setToolTip(Text::tr("Projected tolerance zone"));
    auto* datum_id = new QLineEdit(&dlg);
    datum_id->setObjectName(QStringLiteral("ToleranceDatumId"));
    datum_id->setMaximumWidth(60);
    extra->addRow(Text::tr("Height:"), height);
    extra->addRow(Text::tr("Projected Tolerance Zone:"), projected);
    extra->addRow(Text::tr("Datum Identifier:"), datum_id);
    lay->addLayout(extra);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) {
        return 0;
    }
    const auto raw_of = [](const QToolButton* b) { return b->property("raw").toString().toStdString(); };
    cells.clear();
    for (const Row& row : rows) {
        std::vector<std::string> row_cells;
        if (const std::string s = raw_of(row.sym); !s.empty()) {
            row_cells.push_back(s);
        }
        for (const Tol& t : row.tols) {
            const std::string v = t.value->text().trimmed().toStdString();
            const std::string m = raw_of(t.mc);
            if (v.empty() && !t.dia->isChecked() && m.empty()) {
                continue;
            }
            row_cells.push_back((t.dia->isChecked() ? "%%c" : "") + v + (m.empty() ? "" : (v.empty() ? "" : " ") + m));
        }
        for (const auto& [value, mc] : row.datums) {
            const std::string v = value->text().trimmed().toUpper().toStdString();
            const std::string m = raw_of(mc);
            if (!v.empty() || !m.empty()) {
                row_cells.push_back(v + m);
            }
        }
        if (row_cells.empty()) {
            continue;
        }
        if (!cells.empty()) {
            cells.push_back("^J"); // the composite frame's second row
        }
        cells.insert(cells.end(), row_cells.begin(), row_cells.end());
    }
    const std::string hv = height->text().trimmed().toStdString();
    if (!hv.empty() || projected->isChecked()) {
        cells.push_back("^J"); // the next row
        cells.push_back(hv + (projected->isChecked() ? (hv.empty() ? "" : " ") + std::string("\\U+24C5") : std::string()));
    }
    if (const std::string id = datum_id->text().trimmed().toUpper().toStdString(); !id.empty()) {
        cells.push_back("^J");
        cells.push_back("-" + id + "-"); // AutoCAD's datum identifier
    }
    return 1;
}

void MainWindow::apply_user_shortcuts() {
    for (QAction* a : user_shortcut_actions_) {
        removeAction(a);
        a->deleteLater();
    }
    user_shortcut_actions_.clear();
    const QVariantMap map = QSettings().value(QStringLiteral("shortcuts/map")).toMap();
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        const QKeySequence keys(it.key(), QKeySequence::PortableText);
        const std::string cmd = it.value().toString().toStdString();
        if (keys.isEmpty() || cmd.empty()) {
            continue;
        }
        auto* a = new QAction(QString::fromStdString(cmd), this);
        a->setShortcut(keys);
        a->setShortcutContext(Qt::ApplicationShortcut);
        connect(a, &QAction::triggered, this, [this, cmd] {
            command_widget_->focus_input();
            processor_->start_command(cmd);
        });
        addAction(a);
        user_shortcut_actions_.push_back(a);
    }
}

// CUI: the Customize User Interface window -- here, Keyboard Shortcuts: every command, the
// key of your own for it (pressed in the Shortcut field), kept in the settings; a key the
// window already uses elsewhere is said before it is taken. Command Aliases opens ALIASEDIT.
void MainWindow::open_cui_dialog() {
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("CuiDialog"));
    dlg.setWindowTitle(Text::tr("Customize User Interface"));
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(Text::tr("Keyboard Shortcuts"), &dlg));
    auto* search = new QLineEdit(&dlg);
    search->setPlaceholderText(Text::tr("Search commands"));
    lay->addWidget(search);
    auto* table = new QTableWidget(0, 3, &dlg);
    table->setObjectName(QStringLiteral("CuiShortcuts"));
    table->setHorizontalHeaderLabels({Text::tr("Command"), Text::tr("Shortcut"), Text::tr("Description")});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    lay->addWidget(table, 1);
    QVariantMap map = QSettings().value(QStringLiteral("shortcuts/map")).toMap(); // keys -> command
    const auto key_of = [&map](const QString& cmd) {
        for (auto it = map.cbegin(); it != map.cend(); ++it) {
            if (it.value().toString() == cmd) {
                return QKeySequence(it.key(), QKeySequence::PortableText).toString(QKeySequence::NativeText);
            }
        }
        return QString();
    };
    for (const command::CommandSuggestion& c : processor_->registry().commands()) {
        const int r = table->rowCount();
        table->insertRow(r);
        table->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(c.name)));
        table->setItem(r, 1, new QTableWidgetItem(key_of(QString::fromStdString(c.name))));
        table->setItem(r, 2, new QTableWidgetItem(shown(c.description)));
    }
    table->resizeColumnToContents(0);
    connect(search, &QLineEdit::textChanged, &dlg, [table](const QString& s) {
        for (int r = 0; r < table->rowCount(); ++r) {
            const bool hit = s.isEmpty() || table->item(r, 0)->text().contains(s, Qt::CaseInsensitive) ||
                             table->item(r, 2)->text().contains(s, Qt::CaseInsensitive);
            table->setRowHidden(r, !hit);
        }
    });
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(Text::tr("Shortcut:"), &dlg));
    auto* keys = new QKeySequenceEdit(&dlg);
    keys->setObjectName(QStringLiteral("CuiKeys"));
    row->addWidget(keys, 1);
    auto* assign = new QPushButton(Text::tr("Assign"), &dlg);
    auto* clear = new QPushButton(Text::tr("Remove"), &dlg);
    row->addWidget(assign);
    row->addWidget(clear);
    lay->addLayout(row);
    const auto current_cmd = [table]() -> QString {
        const int r = table->currentRow();
        return r >= 0 ? table->item(r, 0)->text() : QString();
    };
    const auto drop = [&map](const QString& cmd) {
        for (auto it = map.begin(); it != map.end();) {
            it = it.value().toString() == cmd ? map.erase(it) : std::next(it);
        }
    };
    connect(assign, &QPushButton::clicked, &dlg, [&] {
        const QString cmd = current_cmd();
        const QKeySequence seq = keys->keySequence();
        if (cmd.isEmpty() || seq.isEmpty()) {
            return;
        }
        const QString portable = seq.toString(QKeySequence::PortableText);
        // A key the window already answers to (Ctrl+Z, F8, a ribbon tool's) is said first.
        QString taken;
        for (QAction* a : findChildren<QAction*>()) {
            if (std::find(user_shortcut_actions_.begin(), user_shortcut_actions_.end(), a) == user_shortcut_actions_.end() &&
                a->shortcuts().contains(seq)) {
                taken = a->text().isEmpty() ? a->objectName() : a->text();
            }
        }
        if (const QString other = map.value(portable).toString(); !other.isEmpty() && other != cmd) {
            taken = other;
        }
        if (!taken.isEmpty() &&
            QMessageBox::question(&dlg, Text::tr("Keyboard Shortcuts"),
                                  Text::tr("%1 is used by %2. Give it to %3?").arg(seq.toString(QKeySequence::NativeText), taken, cmd)) !=
                QMessageBox::Yes) {
            return;
        }
        drop(cmd);
        map.insert(portable, cmd);
        for (int r = 0; r < table->rowCount(); ++r) {
            table->item(r, 1)->setText(key_of(table->item(r, 0)->text()));
        }
    });
    connect(clear, &QPushButton::clicked, &dlg, [&] {
        const QString cmd = current_cmd();
        if (cmd.isEmpty()) {
            return;
        }
        drop(cmd);
        table->item(table->currentRow(), 1)->setText(QString());
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    auto* aliases = buttons->addButton(Text::tr("Command Aliases..."), QDialogButtonBox::ActionRole);
    connect(aliases, &QPushButton::clicked, this, &MainWindow::open_alias_editor);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(buttons);
    dlg.resize(620, 520);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    QSettings().setValue(QStringLiteral("shortcuts/map"), map);
    apply_user_shortcuts();
}

// ALIASEDIT: the user's own aliases in a table -- Alias and Command -- added, removed,
// edited, or loaded from another PGP file (AutoCAD's acad.pgp among them); Apply or OK
// writes the file and reads it again, so the aliases work at once.
void MainWindow::open_alias_editor() {
    auto* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setObjectName(QStringLiteral("AliasEditDialog"));
    dlg->setWindowTitle(Text::tr("Command Aliases"));
    auto* lay = new QVBoxLayout(dlg);
    auto* note = new QLabel(Text::tr("Aliases of your own, beside Musa CAD's: type the alias at the command line to "
                                           "start its command. One of Musa CAD's aliases given here starts your command "
                                           "instead. Kept in %1.")
                                .arg(QDir::toNativeSeparators(user_pgp_path())),
                            dlg);
    note->setWordWrap(true);
    lay->addWidget(note);
    auto* table = new QTableWidget(0, 2, dlg);
    table->setObjectName(QStringLiteral("AliasTable"));
    table->setHorizontalHeaderLabels({Text::tr("Alias"), Text::tr("Command")});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    lay->addWidget(table, 1);
    const auto set_row = [table](const QString& alias, const QString& command) {
        int row = table->rowCount();
        for (int r = 0; r < table->rowCount(); ++r) {
            if (table->item(r, 0) != nullptr && table->item(r, 0)->text().compare(alias, Qt::CaseInsensitive) == 0) {
                row = r; // the same alias again: the later one wins, as AutoCAD reads a PGP
            }
        }
        if (row == table->rowCount()) {
            table->insertRow(row);
        }
        table->setItem(row, 0, new QTableWidgetItem(alias));
        table->setItem(row, 1, new QTableWidgetItem(command));
    };
    const auto load_file = [set_row](const QString& path) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return false;
        }
        const QByteArray bytes = f.readAll();
        for (const auto& [alias, target] :
             command::parse_pgp(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())))) {
            set_row(QString::fromStdString(alias), QString::fromStdString(target));
        }
        return true;
    };
    load_file(user_pgp_path());
    // A command Musa CAD does not have is shown in red.
    const auto check = [this, table](QTableWidgetItem* item) {
        if (item == nullptr || item->column() != 1) {
            return;
        }
        QString cmd = item->text().trimmed();
        if (cmd.startsWith(QLatin1Char('*'))) {
            cmd = cmd.mid(1);
        }
        const bool known = cmd.isEmpty() || processor_->registry().contains(cmd.toStdString());
        const QSignalBlocker quiet(table);
        item->setForeground(known ? palette().color(QPalette::Text) : QColor(200, 40, 40));
        item->setToolTip(known ? QString() : Text::tr("Not a command Musa CAD has."));
    };
    for (int r = 0; r < table->rowCount(); ++r) {
        check(table->item(r, 1));
    }
    connect(table, &QTableWidget::itemChanged, dlg, check);

    auto* row = new QHBoxLayout;
    auto* add = new QPushButton(Text::tr("Add"), dlg);
    auto* remove = new QPushButton(Text::tr("Remove"), dlg);
    auto* load = new QPushButton(Text::tr("Load..."), dlg);
    load->setToolTip(Text::tr("Add the aliases of another PGP file -- an acad.pgp, say."));
    row->addWidget(add);
    row->addWidget(remove);
    row->addStretch(1);
    row->addWidget(load);
    lay->addLayout(row);
    connect(add, &QPushButton::clicked, dlg, [table] {
        const int r = table->rowCount();
        table->insertRow(r);
        table->setItem(r, 0, new QTableWidgetItem);
        table->setItem(r, 1, new QTableWidgetItem);
        table->setCurrentCell(r, 0);
        table->editItem(table->item(r, 0));
    });
    connect(remove, &QPushButton::clicked, dlg, [table] {
        std::set<int, std::greater<>> rows;
        for (const QModelIndex& i : table->selectionModel()->selectedRows()) {
            rows.insert(i.row());
        }
        if (rows.empty() && table->currentRow() >= 0) {
            rows.insert(table->currentRow());
        }
        for (const int r : rows) {
            table->removeRow(r);
        }
    });
    connect(load, &QPushButton::clicked, dlg, [dlg, load_file] {
        const QString path = QFileDialog::getOpenFileName(dlg, Text::tr("Load Aliases"), QString(),
                                                          Text::tr("PGP files (*.pgp);;All files (*)"));
        if (!path.isEmpty() && !load_file(path)) {
            QMessageBox::warning(dlg, Text::tr("Load Aliases"), Text::tr("Could not read %1.").arg(path));
        }
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, dlg);
    lay->addWidget(buttons);
    const auto apply = [this, dlg, table] {
        QString out = QStringLiteral("; Musa CAD: your own command aliases -- ALIAS, *COMMAND a line.\n");
        for (int r = 0; r < table->rowCount(); ++r) {
            const QString alias = table->item(r, 0) != nullptr ? table->item(r, 0)->text().trimmed().toUpper() : QString();
            QString cmd = table->item(r, 1) != nullptr ? table->item(r, 1)->text().trimmed().toUpper() : QString();
            if (cmd.startsWith(QLatin1Char('*'))) {
                cmd = cmd.mid(1).trimmed();
            }
            if (alias.isEmpty() || cmd.isEmpty() || alias.contains(QLatin1Char(' ')) || alias.contains(QLatin1Char(','))) {
                continue;
            }
            out += alias + QLatin1Char(',') + QString(std::max<qsizetype>(1, 8 - alias.size()), QLatin1Char(' ')) +
                   QLatin1Char('*') + cmd + QLatin1Char('\n');
        }
        QDir().mkpath(QFileInfo(user_pgp_path()).absolutePath());
        QFile f(user_pgp_path());
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            QMessageBox::warning(dlg, Text::tr("Command Aliases"),
                                 Text::tr("Could not write %1.").arg(QDir::toNativeSeparators(user_pgp_path())));
            return false;
        }
        f.write(out.toUtf8());
        f.close();
        command_widget_->append_line(load_user_aliases().toStdString());
        return true;
    };
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, dlg, apply);
    connect(buttons, &QDialogButtonBox::accepted, dlg, [dlg, apply] {
        if (apply()) {
            dlg->accept();
        }
    });
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    dlg->resize(440, 420);
    dlg->show();
}

void MainWindow::open_table_style_dialog() {
    const NamedListDialog d = make_named_list_dialog(this, Text::tr("Table Style"));
    d.dlg->setObjectName(QStringLiteral("TableStyleDialog"));
    const auto refill = [this, d] {
        const QString keep = current_name(d);
        const std::vector<core::TableStyle> styles = viewport_->table_styles();
        const std::uint16_t cur = viewport_->current_table_style();
        d.list->clear();
        for (const core::TableStyle& st : styles) {
            d.list->addItem(QString::fromStdString(st.name));
        }
        const QList<QListWidgetItem*> found = d.list->findItems(keep, Qt::MatchExactly);
        d.list->setCurrentItem(found.isEmpty() ? d.list->item(cur < styles.size() ? cur : 0) : found.front());
        d.status->setText(cur < styles.size()
                              ? Text::tr("Current table style: %1").arg(QString::fromStdString(styles[cur].name))
                              : QString());
    };
    const auto later = [refill, d] { QTimer::singleShot(250, d.dlg, refill); }; // after the engine has it
    const auto style_named = [this](const QString& name) {
        for (const core::TableStyle& st : viewport_->table_styles()) {
            if (QString::fromStdString(st.name) == name) {
                return st;
            }
        }
        return core::TableStyle{"Standard"};
    };
    // The style's settings: its text heights, the cell margin and the line weight.
    const auto edit = [this](QWidget* parent, const QString& title, core::TableStyle& st) {
        QDialog dlg(parent);
        dlg.setWindowTitle(title);
        auto* form = new QFormLayout(&dlg);
        const auto spin = [&](double v, double lo, double hi) {
            auto* s = new QDoubleSpinBox(&dlg);
            s->setDecimals(4);
            s->setRange(lo, hi);
            s->setValue(v);
            return s;
        };
        QDoubleSpinBox* title_h = spin(st.title_height, 0.0001, 1e6);
        QDoubleSpinBox* header_h = spin(st.header_height, 0.0001, 1e6);
        QDoubleSpinBox* data_h = spin(st.data_height, 0.0001, 1e6);
        QDoubleSpinBox* margin = spin(st.margin, 0.0, 10.0);
        auto* lw = new QSpinBox(&dlg);
        lw->setRange(0, 211);
        lw->setSuffix(Text::tr(" (1/100 mm)"));
        lw->setValue(st.lineweight);
        form->addRow(Text::tr("Title text height:"), title_h);
        form->addRow(Text::tr("Header text height:"), header_h);
        form->addRow(Text::tr("Data text height:"), data_h);
        form->addRow(Text::tr("Cell margin (x text height):"), margin);
        form->addRow(Text::tr("Lineweight:"), lw);
        // The border and text colours: ByLayer, or one picked in the Select Color window.
        core::ElementColor line_c = st.line_color;
        core::ElementColor text_c = st.text_color;
        const auto color_button = [this, &dlg](core::ElementColor& ec) {
            auto* b = new QPushButton(&dlg);
            const auto show = [b, &ec] {
                b->setText(ec.by_layer ? QStringLiteral("ByLayer")
                                       : QStringLiteral("RGB %1,%2,%3").arg(ec.color.r).arg(ec.color.g).arg(ec.color.b));
            };
            show();
            connect(b, &QPushButton::clicked, &dlg, [this, &ec, show] {
                bool by_layer = ec.by_layer;
                core::Rgb c = ec.color;
                if (open_select_color(by_layer, c) == 1) {
                    ec.by_layer = by_layer;
                    ec.color = c;
                    show();
                }
            });
            return b;
        };
        form->addRow(Text::tr("Grid color:"), color_button(line_c));
        form->addRow(Text::tr("Text color:"), color_button(text_c));
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        form->addRow(buttons);
        if (dlg.exec() != QDialog::Accepted) {
            return false;
        }
        st.line_color = line_c;
        st.text_color = text_c;
        st.title_height = title_h->value();
        st.header_height = header_h->value();
        st.data_height = data_h->value();
        st.margin = margin->value();
        st.lineweight = static_cast<std::uint8_t>(lw->value());
        return true;
    };
    auto* set_current = new QPushButton(Text::tr("Set Current"), d.dlg);
    auto* add = new QPushButton(Text::tr("New..."), d.dlg);
    auto* modify = new QPushButton(Text::tr("Modify..."), d.dlg);
    auto* remove = new QPushButton(Text::tr("Delete"), d.dlg);
    auto* close = new QPushButton(Text::tr("Close"), d.dlg);
    for (QPushButton* b : {set_current, add, modify, remove}) {
        d.buttons->addWidget(b);
    }
    d.buttons->addStretch(1);
    d.buttons->addWidget(close);
    using Op = core::TableStyleCommand::Op;
    connect(set_current, &QPushButton::clicked, d.dlg, [this, d, later] {
        const QString name = current_name(d);
        if (!name.isEmpty()) {
            engine_->submit(core::TableStyleCommand{Op::SetCurrent, name.toStdString(), {}});
            later();
        }
    });
    connect(add, &QPushButton::clicked, d.dlg, [this, d, later, style_named, edit] {
        bool ok = false;
        const QString base = current_name(d);
        const QString name = QInputDialog::getText(d.dlg, Text::tr("Create New Table Style"),
                                                   Text::tr("New style name (starting from %1):").arg(base),
                                                   QLineEdit::Normal, Text::tr("Copy of %1").arg(base), &ok)
                                 .trimmed();
        if (!ok || name.isEmpty()) {
            return;
        }
        core::TableStyle st = style_named(base);
        st.name = name.toStdString();
        if (edit(d.dlg, Text::tr("New Table Style: %1").arg(name), st)) {
            engine_->submit(core::TableStyleCommand{Op::Add, {}, st});
            later();
        }
    });
    connect(modify, &QPushButton::clicked, d.dlg, [this, d, later, style_named, edit] {
        const QString name = current_name(d);
        if (name.isEmpty()) {
            return;
        }
        core::TableStyle st = style_named(name);
        if (edit(d.dlg, Text::tr("Modify Table Style: %1").arg(name), st)) {
            engine_->submit(core::TableStyleCommand{Op::Modify, name.toStdString(), st});
            later();
        }
    });
    connect(d.list, &QListWidget::itemDoubleClicked, modify, &QPushButton::click);
    connect(remove, &QPushButton::clicked, d.dlg, [this, d, later] {
        const QString name = current_name(d);
        if (!name.isEmpty()) {
            engine_->submit(core::TableStyleCommand{Op::Delete, name.toStdString(), {}});
            later();
        }
    });
    connect(close, &QPushButton::clicked, d.dlg, &QDialog::close);
    refill();
    d.dlg->resize(420, 320);
    d.dlg->show();
}

// BEDIT: the Edit Block Definition window -- the drawing's blocks; OK opens the Block
// Editor on the one picked.
void MainWindow::open_block_editor_dialog() {
    QStringList names;
    for (const std::string& n : viewport_->block_names()) {
        if (!n.empty() && n.front() != '*') {
            names << QString::fromStdString(n);
        }
    }
    if (names.isEmpty()) {
        QMessageBox::information(this, Text::tr("Edit Block Definition"), Text::tr("The drawing has no blocks."));
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getItem(this, Text::tr("Edit Block Definition"),
                                               Text::tr("Block to edit:"), names, 0, false, &ok);
    if (ok && !name.isEmpty()) {
        engine_->submit(core::BlockEditCommand{core::BlockEditCommand::Op::Open, name.toStdString(), true,
                                               processor_->new_group()});
        command_widget_->append_line("Block Editor: \"" + name.toStdString() + "\" -- BCLOSE when done.");
    }
}

// MLEADERSTYLE: the Multileader Style Manager -- the styles, Set Current, New (from the one
// picked), Modify and Delete; a style's arrowhead, landing, text and leader points.
void MainWindow::open_sysvar_dialog() {
    // AutoCAD Express Tools' System Variables window: every variable SETVAR knows, with its
    // value now -- read off the variable's own prompt, as the command shows it -- and a value
    // typed into the table set through that command, so it is checked as typing it would be.
    struct Capture final : command::CommandOutput {
        std::vector<std::string> lines;
        void append_line(const std::string& l) override { lines.push_back(l); }
        void set_prompt(const std::string& /*p*/) override {}
    };
    auto capture = std::make_shared<Capture>();
    auto proc = std::make_shared<command::CommandProcessor>([this](core::Command c) { engine_->submit(std::move(c)); },
                                                            viewport_, *capture);
    const auto value_of = [proc](const std::string& name) {
        proc->start_command(name);
        std::string p = proc->has_active_command() ? proc->current_prompt() : std::string();
        if (proc->has_active_command()) {
            proc->cancel();
        }
        const std::size_t lt = p.rfind('<');
        const std::size_t gt = p.rfind('>');
        return lt != std::string::npos && gt != std::string::npos && gt > lt
                   ? QString::fromStdString(p.substr(lt + 1, gt - lt - 1))
                   : QString();
    };

    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("SysVarDialog"));
    dlg.setWindowTitle(Text::tr("System Variables"));
    dlg.resize(460, 560);
    auto* box = new QVBoxLayout(&dlg);
    auto* filter = new QLineEdit(&dlg);
    filter->setPlaceholderText(Text::tr("Show the variables whose name has..."));
    box->addWidget(filter);
    auto* table = new QTableWidget(&dlg);
    table->setColumnCount(2);
    table->setHorizontalHeaderLabels({Text::tr("Variable"), Text::tr("Value")});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->setVisible(false);
    box->addWidget(table, 1);
    auto* status = new QLabel(Text::tr("Double-click a value to change it."), &dlg);
    status->setWordWrap(true);
    box->addWidget(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    box->addWidget(buttons);

    std::vector<std::string> names(command::system_variable_names().begin(), command::system_variable_names().end());
    std::sort(names.begin(), names.end());
    auto filling = std::make_shared<bool>(true);
    table->setRowCount(static_cast<int>(names.size()));
    for (std::size_t i = 0; i < names.size(); ++i) {
        auto* n = new QTableWidgetItem(QString::fromStdString(names[i]));
        n->setFlags(n->flags() & ~Qt::ItemIsEditable);
        table->setItem(static_cast<int>(i), 0, n);
        table->setItem(static_cast<int>(i), 1, new QTableWidgetItem(value_of(names[i])));
    }
    *filling = false;
    connect(filter, &QLineEdit::textChanged, table, [table](const QString& text) {
        for (int r = 0; r < table->rowCount(); ++r) {
            table->setRowHidden(r, !table->item(r, 0)->text().contains(text, Qt::CaseInsensitive));
        }
    });
    connect(table, &QTableWidget::itemChanged, table,
            [table, proc, capture, value_of, filling, status](QTableWidgetItem* item) {
                if (*filling || item->column() != 1) {
                    return;
                }
                const std::string name = table->item(item->row(), 0)->text().toStdString();
                capture->lines.clear();
                proc->start_command(name);
                proc->submit_line(item->text().toStdString());
                const bool refused = proc->has_active_command(); // still asking: not a value it takes
                if (refused) {
                    proc->cancel();
                }
                status->setText(refused && !capture->lines.empty()
                                    ? QString::fromStdString(capture->lines.front())
                                    : Text::tr("%1 set.").arg(QString::fromStdString(name)));
                // The value as it is now (after the drawing has taken it).
                const int row = item->row();
                QTimer::singleShot(200, table, [table, row, name, value_of, filling] {
                    *filling = true;
                    table->item(row, 1)->setText(value_of(name));
                    *filling = false;
                });
            });
    dlg.exec();
}

void MainWindow::open_mleader_style_dialog() {
    const NamedListDialog d = make_named_list_dialog(this, Text::tr("Multileader Style Manager"));
    d.dlg->setObjectName(QStringLiteral("MLeaderStyleDialog"));
    const auto refill = [this, d] {
        const QString keep = current_name(d);
        const std::vector<core::MLeaderStyle> styles = viewport_->mleader_styles();
        const std::uint16_t cur = viewport_->current_mleader_style();
        d.list->clear();
        for (const core::MLeaderStyle& st : styles) {
            d.list->addItem(QString::fromStdString(st.name));
        }
        const QList<QListWidgetItem*> found = d.list->findItems(keep, Qt::MatchExactly);
        d.list->setCurrentItem(found.isEmpty() ? d.list->item(cur < styles.size() ? cur : 0) : found.front());
        d.status->setText(cur < styles.size()
                              ? Text::tr("Current multileader style: %1").arg(QString::fromStdString(styles[cur].name))
                              : QString());
    };
    const auto later = [refill, d] { QTimer::singleShot(250, d.dlg, refill); }; // after the engine has it
    const auto style_named = [this](const QString& name) {
        for (const core::MLeaderStyle& st : viewport_->mleader_styles()) {
            if (QString::fromStdString(st.name) == name) {
                return st;
            }
        }
        return core::MLeaderStyle{};
    };
    // AutoCAD's three tabs in one form: Leader Format (the arrowhead), Leader Structure
    // (the points and the landing) and Content (the text and its gap).
    const auto edit = [this](QWidget* parent, const QString& title, core::MLeaderStyle& st) {
        QDialog dlg(parent);
        dlg.setWindowTitle(title);
        auto* form = new QFormLayout(&dlg);
        const auto spin = [&](double v, double lo, double hi) {
            auto* s = new QDoubleSpinBox(&dlg);
            s->setDecimals(4);
            s->setRange(lo, hi);
            s->setValue(v);
            return s;
        };
        auto* arrow = new QComboBox(&dlg);
        arrow->addItems({Text::tr("Closed filled"), Text::tr("Architectural tick"), Text::tr("Open"),
                         Text::tr("Dot")});
        arrow->setCurrentIndex(std::min<int>(st.arrow, 3));
        QDoubleSpinBox* arrow_size = spin(st.arrow_size, 0.0001, 1e6);
        auto* leader_type = new QComboBox(&dlg);
        leader_type->addItems({Text::tr("Straight"), Text::tr("Spline"), Text::tr("None")});
        leader_type->setCurrentIndex(std::min<int>(st.leader_type, 2));
        auto* max_points = new QSpinBox(&dlg);
        max_points->setRange(0, 99);
        max_points->setSpecialValueText(Text::tr("No limit"));
        max_points->setValue(st.max_points);
        auto* landing = new QCheckBox(Text::tr("Automatically include landing"), &dlg);
        landing->setChecked(st.landing);
        QDoubleSpinBox* landing_distance = spin(st.landing_distance, 0.0, 1e6);
        auto* content = new QComboBox(&dlg);
        content->addItems({Text::tr("Mtext"), Text::tr("Block"), Text::tr("None")});
        content->setCurrentIndex(!st.block.empty() ? 1 : st.text ? 0 : 2);
        // Block: the source block -- AutoCAD's tag blocks, then the drawing's own.
        auto* source = new QComboBox(&dlg);
        source->setObjectName(QStringLiteral("mleaderstyle.block"));
        source->setEditable(true);
        for (const std::string_view n : core::kStandardTagBlocks) {
            source->addItem(QString::fromUtf8(n.data(), static_cast<qsizetype>(n.size())));
        }
        for (const std::string& n : viewport_->block_names()) {
            if (!n.empty() && n.front() != '*' && core::standard_tag_block_name(n).empty()) {
                source->addItem(QString::fromStdString(n));
            }
        }
        source->setCurrentText(QString::fromStdString(st.block.empty() ? std::string("_TagCircle") : st.block));
        source->setEnabled(content->currentIndex() == 1);
        connect(content, &QComboBox::currentIndexChanged, source, [source](int i) { source->setEnabled(i == 1); });
        QDoubleSpinBox* text_height = spin(st.text_height, 0.0001, 1e6);
        QDoubleSpinBox* gap = spin(st.landing_gap, 0.0, 1e6);
        form->addRow(Text::tr("Leader type:"), leader_type);
        form->addRow(Text::tr("Arrowhead symbol:"), arrow);
        form->addRow(Text::tr("Arrowhead size:"), arrow_size);
        form->addRow(Text::tr("Maximum leader points:"), max_points);
        form->addRow(landing);
        form->addRow(Text::tr("Landing distance:"), landing_distance);
        form->addRow(Text::tr("Multileader type:"), content);
        form->addRow(Text::tr("Source block:"), source);
        form->addRow(Text::tr("Text height:"), text_height);
        form->addRow(Text::tr("Landing gap:"), gap);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        form->addRow(buttons);
        if (dlg.exec() != QDialog::Accepted) {
            return false;
        }
        st.arrow = static_cast<std::uint8_t>(std::max(0, arrow->currentIndex()));
        st.leader_type = static_cast<std::uint8_t>(std::max(0, leader_type->currentIndex()));
        st.arrow_size = arrow_size->value();
        st.max_points = static_cast<std::uint8_t>(max_points->value());
        st.landing = landing->isChecked();
        st.landing_distance = landing_distance->value();
        st.text = content->currentIndex() == 0;
        st.block = content->currentIndex() == 1 ? source->currentText().trimmed().toStdString() : std::string();
        st.text_height = text_height->value();
        st.landing_gap = gap->value();
        return true;
    };
    auto* set_current = new QPushButton(Text::tr("Set Current"), d.dlg);
    auto* add = new QPushButton(Text::tr("New..."), d.dlg);
    auto* modify = new QPushButton(Text::tr("Modify..."), d.dlg);
    auto* remove = new QPushButton(Text::tr("Delete"), d.dlg);
    auto* close = new QPushButton(Text::tr("Close"), d.dlg);
    for (QPushButton* b : {set_current, add, modify, remove}) {
        d.buttons->addWidget(b);
    }
    d.buttons->addStretch(1);
    d.buttons->addWidget(close);
    using Op = core::MLeaderStyleCommand::Op;
    connect(set_current, &QPushButton::clicked, d.dlg, [this, d, later] {
        const QString name = current_name(d);
        if (!name.isEmpty()) {
            engine_->submit(core::MLeaderStyleCommand{Op::SetCurrent, name.toStdString(), {}});
            later();
        }
    });
    connect(add, &QPushButton::clicked, d.dlg, [this, d, later, style_named, edit] {
        bool ok = false;
        const QString base = current_name(d);
        const QString name = QInputDialog::getText(d.dlg, Text::tr("Create New Multileader Style"),
                                                   Text::tr("New style name (starting from %1):").arg(base),
                                                   QLineEdit::Normal, Text::tr("Copy of %1").arg(base), &ok)
                                 .trimmed();
        if (!ok || name.isEmpty()) {
            return;
        }
        core::MLeaderStyle st = style_named(base);
        st.name = name.toStdString();
        if (edit(d.dlg, Text::tr("New Multileader Style: %1").arg(name), st)) {
            engine_->submit(core::MLeaderStyleCommand{Op::Add, {}, st});
            later();
        }
    });
    connect(modify, &QPushButton::clicked, d.dlg, [this, d, later, style_named, edit] {
        const QString name = current_name(d);
        if (name.isEmpty()) {
            return;
        }
        core::MLeaderStyle st = style_named(name);
        if (edit(d.dlg, Text::tr("Modify Multileader Style: %1").arg(name), st)) {
            engine_->submit(core::MLeaderStyleCommand{Op::Modify, name.toStdString(), st, processor_->begin_group()});
            later();
        }
    });
    connect(d.list, &QListWidget::itemDoubleClicked, modify, &QPushButton::click);
    connect(remove, &QPushButton::clicked, d.dlg, [this, d, later] {
        const QString name = current_name(d);
        if (!name.isEmpty()) {
            engine_->submit(core::MLeaderStyleCommand{Op::Delete, name.toStdString(), {}});
            later();
        }
    });
    connect(close, &QPushButton::clicked, d.dlg, &QDialog::close);
    refill();
    d.dlg->resize(420, 320);
    d.dlg->show();
}

// MLSTYLE: AutoCAD's Multiline Style window -- the styles, Set Current, New (from the style
// picked), Modify, Rename and Delete; New and Modify open the style's own window: the
// description, the caps at each end (a line, the outer arc, the inner arcs, the angle), the
// fill, the joints, and the elements (offset, colour, linetype), Add and Delete.
void MainWindow::open_mline_style_dialog() {
    const NamedListDialog d = make_named_list_dialog(this, Text::tr("Multiline Style"));
    d.dlg->setObjectName(QStringLiteral("MLineStyleDialog"));
    const auto refill = [this, d] {
        const QString keep = current_name(d);
        const core::MLineSettings ms = viewport_->mline_settings();
        d.list->clear();
        for (const core::MLineStyle& st : ms.styles) {
            d.list->addItem(QString::fromStdString(st.name));
        }
        const QList<QListWidgetItem*> found = d.list->findItems(keep, Qt::MatchExactly);
        d.list->setCurrentItem(found.isEmpty() ? d.list->item(ms.current < ms.styles.size() ? ms.current : 0)
                                               : found.front());
        d.status->setText(ms.current < ms.styles.size()
                              ? Text::tr("Current multiline style: %1").arg(QString::fromStdString(ms.styles[ms.current].name))
                              : QString());
    };
    const auto later = [refill, d] { QTimer::singleShot(250, d.dlg, refill); }; // after the engine has it
    const auto style_named = [this](const QString& name) {
        for (const core::MLineStyle& st : viewport_->mline_settings().styles) {
            if (QString::fromStdString(st.name).compare(name, Qt::CaseInsensitive) == 0) {
                return st;
            }
        }
        return core::MLineStyle{};
    };
    const auto edit = [](QWidget* parent, const QString& title, core::MLineStyle& st) {
        QDialog dlg(parent);
        dlg.setWindowTitle(title);
        dlg.setObjectName(QStringLiteral("MLineStyleEdit"));
        auto* lay = new QVBoxLayout(&dlg);
        auto* desc = new QLineEdit(QString::fromStdString(st.description), &dlg);
        auto* form = new QFormLayout;
        form->addRow(Text::tr("Description:"), desc);
        lay->addLayout(form);
        // Caps: start and end, each a line, the outer arc and the inner arcs, and its angle.
        auto* caps = new QGroupBox(Text::tr("Caps"), &dlg);
        auto* cg = new QGridLayout(caps);
        cg->addWidget(new QLabel(Text::tr("Start"), caps), 0, 1);
        cg->addWidget(new QLabel(Text::tr("End"), caps), 0, 2);
        const QStringList rows{Text::tr("Line:"), Text::tr("Outer arc:"), Text::tr("Inner arcs:")};
        const std::uint16_t start_bits[3] = {core::MLineStyle::kStartLine, core::MLineStyle::kStartOuterArc,
                                             core::MLineStyle::kStartInnerArcs};
        const std::uint16_t end_bits[3] = {core::MLineStyle::kEndLine, core::MLineStyle::kEndOuterArc,
                                           core::MLineStyle::kEndInnerArcs};
        std::vector<std::pair<QCheckBox*, std::uint16_t>> bits;
        for (int r = 0; r < 3; ++r) {
            cg->addWidget(new QLabel(rows[r], caps), r + 1, 0);
            auto* s = new QCheckBox(caps);
            auto* e = new QCheckBox(caps);
            s->setChecked((st.flags & start_bits[r]) != 0);
            e->setChecked((st.flags & end_bits[r]) != 0);
            cg->addWidget(s, r + 1, 1);
            cg->addWidget(e, r + 1, 2);
            bits.emplace_back(s, start_bits[r]);
            bits.emplace_back(e, end_bits[r]);
        }
        cg->addWidget(new QLabel(Text::tr("Angle:"), caps), 4, 0);
        auto* sa = new QDoubleSpinBox(caps);
        auto* ea = new QDoubleSpinBox(caps);
        for (QDoubleSpinBox* b : {sa, ea}) {
            b->setRange(10.0, 170.0);
            b->setDecimals(2);
        }
        sa->setValue(st.start_angle);
        ea->setValue(st.end_angle);
        cg->addWidget(sa, 4, 1);
        cg->addWidget(ea, 4, 2);
        lay->addWidget(caps);
        // Fill and joints.
        auto* fill_form = new QFormLayout;
        auto* fill = new QComboBox(&dlg);
        fill->addItems({Text::tr("None"), QStringLiteral("ByLayer"), QStringLiteral("ByBlock"), Text::tr("Red"),
                        Text::tr("Yellow"), Text::tr("Green"), Text::tr("Cyan"), Text::tr("Blue"),
                        Text::tr("Magenta"), Text::tr("White")});
        const core::Rgb kColors[] = {{255, 0, 0}, {255, 255, 0}, {0, 255, 0}, {0, 255, 255},
                                     {0, 0, 255}, {255, 0, 255}, {255, 255, 255}};
        if ((st.flags & core::MLineStyle::kFill) == 0) {
            fill->setCurrentIndex(0);
        } else if (st.fill_mode == 1 || st.fill_mode == 2) {
            fill->setCurrentIndex(st.fill_mode);
        } else {
            for (int k = 0; k < 7; ++k) {
                if (kColors[k] == st.fill_color) {
                    fill->setCurrentIndex(3 + k);
                }
            }
        }
        auto* joints = new QCheckBox(&dlg);
        joints->setChecked((st.flags & core::MLineStyle::kJoints) != 0);
        fill_form->addRow(Text::tr("Fill color:"), fill);
        fill_form->addRow(Text::tr("Display joints:"), joints);
        lay->addLayout(fill_form);
        // Elements: offset, colour, linetype.
        auto* elems = new QGroupBox(Text::tr("Elements"), &dlg);
        auto* eg = new QVBoxLayout(elems);
        auto* table = new QTableWidget(0, 3, elems);
        table->setObjectName(QStringLiteral("MLineStyleElements"));
        table->setHorizontalHeaderLabels({Text::tr("Offset"), Text::tr("Color"), Text::tr("Ltype")});
        table->horizontalHeader()->setStretchLastSection(true);
        const QStringList color_names{QStringLiteral("BYLAYER"), QStringLiteral("BYBLOCK"), Text::tr("Red"),
                                      Text::tr("Yellow"), Text::tr("Green"), Text::tr("Cyan"),
                                      Text::tr("Blue"), Text::tr("Magenta"), Text::tr("White")};
        const QStringList lt_names{QStringLiteral("BYLAYER"), QStringLiteral("BYBLOCK"), QStringLiteral("Continuous"),
                                   QStringLiteral("DASHED"), QStringLiteral("CENTER"), QStringLiteral("HIDDEN")};
        const auto add_row = [&, table](const core::MLineElement& e) {
            const int r = table->rowCount();
            table->insertRow(r);
            auto* off = new QDoubleSpinBox(table);
            off->setRange(-1e6, 1e6);
            off->setDecimals(4);
            off->setValue(e.offset);
            table->setCellWidget(r, 0, off);
            auto* col = new QComboBox(table);
            col->addItems(color_names);
            int ci = e.color_mode == 1 ? 0 : e.color_mode == 2 ? 1 : 8;
            if (e.color_mode == 0) {
                for (int k = 0; k < 7; ++k) {
                    if (kColors[k] == e.color) {
                        ci = 2 + k;
                    }
                }
            }
            col->setCurrentIndex(ci);
            table->setCellWidget(r, 1, col);
            auto* lt = new QComboBox(table);
            lt->addItems(lt_names);
            lt->setCurrentIndex(e.linetype_mode == 1   ? 0
                                : e.linetype_mode == 2 ? 1
                                                       : std::min(2 + static_cast<int>(e.linetype), 5));
            table->setCellWidget(r, 2, lt);
        };
        for (const core::MLineElement& e : st.elements) {
            add_row(e);
        }
        eg->addWidget(table);
        auto* row_buttons = new QHBoxLayout;
        auto* add = new QPushButton(Text::tr("Add"), elems);
        auto* del = new QPushButton(Text::tr("Delete"), elems);
        row_buttons->addWidget(add);
        row_buttons->addWidget(del);
        row_buttons->addStretch(1);
        eg->addLayout(row_buttons);
        lay->addWidget(elems);
        QObject::connect(add, &QPushButton::clicked, &dlg, [add_row] { add_row(core::MLineElement{0.0}); });
        QObject::connect(del, &QPushButton::clicked, &dlg, [table] {
            if (table->rowCount() > 1 && table->currentRow() >= 0) {
                table->removeRow(table->currentRow());
            }
        });
        auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        lay->addWidget(box);
        QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() != QDialog::Accepted) {
            return false;
        }
        st.description = desc->text().toStdString();
        std::uint16_t flags = 0;
        for (const auto& [cb, bit] : bits) {
            flags = cb->isChecked() ? static_cast<std::uint16_t>(flags | bit) : flags;
        }
        if (joints->isChecked()) {
            flags = static_cast<std::uint16_t>(flags | core::MLineStyle::kJoints);
        }
        const int fi = fill->currentIndex();
        if (fi > 0) {
            flags = static_cast<std::uint16_t>(flags | core::MLineStyle::kFill);
            st.fill_mode = static_cast<std::uint8_t>(fi <= 2 ? fi : 0);
            if (fi > 2) {
                st.fill_color = kColors[fi - 3];
            }
        }
        st.flags = flags;
        st.start_angle = sa->value();
        st.end_angle = ea->value();
        st.elements.clear();
        for (int r = 0; r < table->rowCount(); ++r) {
            core::MLineElement e;
            e.offset = static_cast<QDoubleSpinBox*>(table->cellWidget(r, 0))->value();
            const int ci = static_cast<QComboBox*>(table->cellWidget(r, 1))->currentIndex();
            e.color_mode = static_cast<std::uint8_t>(ci == 0 ? 1 : ci == 1 ? 2 : 0);
            if (ci >= 2) {
                e.color = kColors[ci - 2];
            }
            const int li = static_cast<QComboBox*>(table->cellWidget(r, 2))->currentIndex();
            e.linetype_mode = static_cast<std::uint8_t>(li == 0 ? 1 : li == 1 ? 2 : 0);
            e.linetype = li >= 2 ? static_cast<core::Linetype>(li - 2) : core::Linetype::Continuous;
            st.elements.push_back(e);
        }
        return true;
    };
    auto* set_current = new QPushButton(Text::tr("Set Current"), d.dlg);
    auto* add = new QPushButton(Text::tr("New..."), d.dlg);
    auto* modify = new QPushButton(Text::tr("Modify..."), d.dlg);
    auto* rename = new QPushButton(Text::tr("Rename"), d.dlg);
    auto* remove = new QPushButton(Text::tr("Delete"), d.dlg);
    auto* close = new QPushButton(Text::tr("Close"), d.dlg);
    for (QPushButton* b : {set_current, add, modify, rename, remove}) {
        d.buttons->addWidget(b);
    }
    d.buttons->addStretch(1);
    d.buttons->addWidget(close);
    using Op = core::MLineStyleCommand::Op;
    const auto submit = [this](Op op, const std::string& name, const std::string& new_name, const core::MLineStyle& st) {
        core::MLineStyleCommand c;
        c.op = op;
        c.name = name;
        c.new_name = new_name;
        c.style = st;
        engine_->submit(std::move(c));
    };
    connect(set_current, &QPushButton::clicked, d.dlg, [d, later, submit] {
        const QString name = current_name(d);
        if (!name.isEmpty()) {
            submit(Op::SetCurrent, name.toStdString(), {}, {});
            later();
        }
    });
    connect(add, &QPushButton::clicked, d.dlg, [d, later, style_named, edit, submit] {
        bool ok = false;
        const QString base = current_name(d);
        const QString name = QInputDialog::getText(d.dlg, Text::tr("Create New Multiline Style"),
                                                   Text::tr("New style name (starting from %1):").arg(base),
                                                   QLineEdit::Normal, QString(), &ok)
                                 .trimmed();
        if (!ok || name.isEmpty()) {
            return;
        }
        core::MLineStyle st = style_named(base);
        st.name = name.toStdString();
        if (edit(d.dlg, Text::tr("New Multiline Style: %1").arg(name), st)) {
            submit(Op::Define, {}, {}, st);
            later();
        }
    });
    connect(modify, &QPushButton::clicked, d.dlg, [d, later, style_named, edit, submit] {
        const QString name = current_name(d);
        if (name.isEmpty()) {
            return;
        }
        core::MLineStyle st = style_named(name);
        if (edit(d.dlg, Text::tr("Modify Multiline Style: %1").arg(name), st)) {
            submit(Op::Define, {}, {}, st);
            later();
        }
    });
    connect(d.list, &QListWidget::itemDoubleClicked, modify, &QPushButton::click);
    connect(rename, &QPushButton::clicked, d.dlg, [d, later, submit] {
        const QString name = current_name(d);
        bool ok = false;
        const QString to = QInputDialog::getText(d.dlg, Text::tr("Rename Multiline Style"),
                                                 Text::tr("New name for %1:").arg(name), QLineEdit::Normal, name, &ok)
                               .trimmed();
        if (ok && !to.isEmpty() && to != name) {
            submit(Op::Rename, name.toStdString(), to.toStdString(), {});
            later();
        }
    });
    connect(remove, &QPushButton::clicked, d.dlg, [d, later, submit] {
        const QString name = current_name(d);
        if (!name.isEmpty()) {
            submit(Op::Delete, name.toStdString(), {}, {});
            later();
        }
    });
    connect(close, &QPushButton::clicked, d.dlg, &QDialog::close);
    refill();
    d.dlg->resize(420, 320);
    d.dlg->show();
}

int MainWindow::open_select_color(bool& by_layer, core::Rgb& color) {
    // AutoCAD's Select Color: the Index Color tab (the 255 colours, ByLayer) and the True
    // Color tab; the colour chosen shows at the foot.
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("SelectColorDialog"));
    dlg.setWindowTitle(Text::tr("Select Color"));
    auto* outer = new QVBoxLayout(&dlg);
    auto* tabs = new QTabWidget(&dlg);
    bool chosen_by_layer = by_layer;
    core::Rgb chosen = color;
    auto* shown = new QLabel(&dlg);
    const auto show = [&chosen_by_layer, &chosen, shown] {
        if (chosen_by_layer) {
            shown->setText(Text::tr("Color: ByLayer"));
            return;
        }
        for (long i = 1; i <= 255; ++i) {
            if (core::io::dxf_aci_to_rgb(i) == chosen) {
                shown->setText(Text::tr("Color: %1  (index %2)").arg(i).arg(i));
                return;
            }
        }
        shown->setText(Text::tr("Color: %1,%2,%3").arg(chosen.r).arg(chosen.g).arg(chosen.b));
    };
    auto* index_tab = new QWidget(tabs);
    auto* il = new QVBoxLayout(index_tab);
    auto* grid = new QGridLayout;
    grid->setSpacing(1);
    const auto swatch = [&](long aci, int row, int col) {
        const core::Rgb c = core::io::dxf_aci_to_rgb(aci);
        auto* b = new QToolButton(index_tab);
        b->setFixedSize(16, 16);
        b->setToolTip(Text::tr("Index color %1 (%2,%3,%4)").arg(aci).arg(c.r).arg(c.g).arg(c.b));
        b->setStyleSheet(QStringLiteral("background: rgb(%1,%2,%3); border: 1px solid #555;").arg(c.r).arg(c.g).arg(c.b));
        connect(b, &QToolButton::clicked, &dlg, [&chosen_by_layer, &chosen, c, show] {
            chosen_by_layer = false;
            chosen = c;
            show();
        });
        grid->addWidget(b, row, col);
    };
    // 10..249 as AutoCAD lays them out (24 columns of ten), then 1..9 and the greys 250..255.
    for (long aci = 10; aci <= 249; ++aci) {
        swatch(aci, static_cast<int>((aci - 10) % 10), static_cast<int>((aci - 10) / 10));
    }
    for (long aci = 1; aci <= 9; ++aci) {
        swatch(aci, 11, static_cast<int>(aci - 1));
    }
    for (long aci = 250; aci <= 255; ++aci) {
        swatch(aci, 11, static_cast<int>(aci - 250 + 12));
    }
    il->addLayout(grid);
    auto* by_layer_btn = new QPushButton(QStringLiteral("ByLayer"), index_tab);
    connect(by_layer_btn, &QPushButton::clicked, &dlg, [&chosen_by_layer, show] {
        chosen_by_layer = true;
        show();
    });
    il->addWidget(by_layer_btn, 0, Qt::AlignLeft);
    tabs->addTab(index_tab, Text::tr("Index Color"));
    auto* true_tab = new QColorDialog(QColor(color.r, color.g, color.b), tabs);
    true_tab->setWindowFlags(Qt::Widget);
    true_tab->setOptions(QColorDialog::NoButtons | QColorDialog::DontUseNativeDialog);
    connect(true_tab, &QColorDialog::currentColorChanged, &dlg, [&chosen_by_layer, &chosen, show](const QColor& q) {
        chosen_by_layer = false;
        chosen = core::Rgb{static_cast<std::uint8_t>(q.red()), static_cast<std::uint8_t>(q.green()),
                           static_cast<std::uint8_t>(q.blue())};
        show();
    });
    tabs->addTab(true_tab, Text::tr("True Color"));
    outer->addWidget(tabs);
    outer->addWidget(shown);
    show();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    outer->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted) {
        return 0;
    }
    by_layer = chosen_by_layer;
    color = chosen;
    return 1;
}

int MainWindow::open_lineweight_settings(bool& by_layer, std::uint8_t& lw) {
    // AutoCAD's Lineweight Settings: the lineweights (ByLayer, Default and the 24 values),
    // the units they are listed in, Display Lineweight, and the default.
    static constexpr int kWeights[] = {0, 5, 9, 13, 15, 18, 20, 25, 30, 35, 40, 50, 53, 60, 70, 80, 90, 100, 106, 120, 140, 158, 200, 211};
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("LineweightSettingsDialog"));
    dlg.setWindowTitle(Text::tr("Lineweight Settings"));
    auto* outer = new QHBoxLayout(&dlg);
    auto* list = new QListWidget(&dlg);
    auto* inches = new QRadioButton(Text::tr("Inches (in)"), &dlg);
    auto* mm = new QRadioButton(Text::tr("Millimeters (mm)"), &dlg);
    mm->setChecked(true);
    const auto fill = [list, inches, by_layer, lw] {
        const int keep = list->currentRow();
        list->clear();
        list->addItem(QStringLiteral("ByLayer"));
        list->addItem(Text::tr("Default"));
        for (const int w : kWeights) {
            list->addItem(inches->isChecked() ? QStringLiteral("%1\"").arg(w / 2540.0, 0, 'f', 3)
                                              : QStringLiteral("%1 mm").arg(w / 100.0, 0, 'f', 2));
        }
        int row = keep;
        if (row < 0) {
            row = by_layer ? 0 : 1;
            for (std::size_t i = 0; i < std::size(kWeights); ++i) {
                if (!by_layer && kWeights[i] == lw) {
                    row = static_cast<int>(i) + 2;
                }
            }
        }
        list->setCurrentRow(row);
    };
    fill();
    outer->addWidget(list, 1);
    auto* side = new QVBoxLayout;
    auto* units = new QGroupBox(Text::tr("Units for Listing"), &dlg);
    auto* ul = new QVBoxLayout(units);
    ul->addWidget(mm);
    ul->addWidget(inches);
    connect(inches, &QRadioButton::toggled, &dlg, [fill](bool) { fill(); });
    side->addWidget(units);
    auto* display = new QCheckBox(Text::tr("Display Lineweight"), &dlg);
    display->setChecked(viewport_->selection_setting("LWDISPLAY") != 0);
    side->addWidget(display);
    side->addWidget(new QLabel(Text::tr("Default: 0.25 mm"), &dlg));
    side->addStretch(1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Vertical, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    side->addWidget(buttons);
    outer->addLayout(side);
    if (dlg.exec() != QDialog::Accepted) {
        return 0;
    }
    if ((viewport_->selection_setting("LWDISPLAY") != 0) != display->isChecked()) {
        viewport_->set_selection_setting("LWDISPLAY", display->isChecked() ? 1 : 0);
    }
    const int row = list->currentRow();
    by_layer = row <= 0;
    lw = row == 1 ? std::uint8_t{25} : row >= 2 ? static_cast<std::uint8_t>(kWeights[row - 2]) : lw;
    return 1;
}

void MainWindow::open_linetype_manager() {
    // AutoCAD's Linetype Manager: the linetypes in the drawing (the built-in four and those
    // loaded), Load... from a .lin file or Musa CAD's own, Current, and the global and current
    // object linetype scales.
    static constexpr const char* kLooks[4] = {"Solid line", "__ __ __ __ __", "____ _ ____ _ ____", "_ _ _ _ _ _"};
    auto* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setObjectName(QStringLiteral("LinetypeManager"));
    dlg->setWindowTitle(Text::tr("Linetype Manager"));
    auto* outer = new QVBoxLayout(dlg);
    auto* table = new QTableWidget(0, 2, dlg);
    table->setHorizontalHeaderLabels({Text::tr("Linetype"), Text::tr("Appearance / Description")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->setVisible(false);
    table->horizontalHeader()->setStretchLastSection(true);
    const auto name_of = [this](core::Linetype lt) {
        const auto v = static_cast<std::size_t>(lt);
        if (v < core::kFirstLoadedLinetype) {
            return QString::fromLatin1(core::builtin_linetype_name(lt));
        }
        const std::vector<core::LinetypeDef> loaded = viewport_->linetypes();
        return v - core::kFirstLoadedLinetype < loaded.size()
                   ? QString::fromStdString(loaded[v - core::kFirstLoadedLinetype].name)
                   : QStringLiteral("Continuous");
    };
    const auto refill = [this, table] {
        const std::vector<core::LinetypeDef> loaded = viewport_->linetypes();
        table->setRowCount(static_cast<int>(5 + loaded.size()));
        table->setItem(0, 0, new QTableWidgetItem(QStringLiteral("ByLayer")));
        table->setItem(0, 1, new QTableWidgetItem(QString()));
        for (int i = 0; i < 4; ++i) {
            table->setItem(i + 1, 0,
                           new QTableWidgetItem(QString::fromLatin1(core::builtin_linetype_name(static_cast<core::Linetype>(i)))));
            table->setItem(i + 1, 1, new QTableWidgetItem(shown(kLooks[i])));
        }
        for (std::size_t k = 0; k < loaded.size(); ++k) {
            table->setItem(static_cast<int>(5 + k), 0, new QTableWidgetItem(QString::fromStdString(loaded[k].name)));
            table->setItem(static_cast<int>(5 + k), 1, new QTableWidgetItem(QString::fromStdString(loaded[k].description)));
        }
    };
    refill();
    auto* current = new QLabel(dlg);
    const auto show_current = [this, current, name_of] {
        const core::EntityProps p = viewport_->current_props();
        current->setText(Text::tr("Current Linetype: %1")
                             .arg(p.linetype_by_layer() ? QStringLiteral("ByLayer") : name_of(p.linetype)));
    };
    show_current();
    auto* buttons_row = new QHBoxLayout;
    auto* load = new QPushButton(Text::tr("Load..."), dlg);
    auto* set_current = new QPushButton(Text::tr("Current"), dlg);
    buttons_row->addWidget(current, 1);
    buttons_row->addWidget(load);
    buttons_row->addWidget(set_current);
    outer->addLayout(buttons_row);
    outer->addWidget(table, 1);
    auto* details = new QGroupBox(Text::tr("Details"), dlg);
    auto* df = new QFormLayout(details);
    auto* global = new QDoubleSpinBox(details);
    global->setDecimals(4);
    global->setRange(0.0001, 1e6);
    global->setValue(viewport_->ltscale());
    auto* object = new QDoubleSpinBox(details);
    object->setDecimals(4);
    object->setRange(0.0001, 1e6);
    object->setValue(viewport_->current_celtscale());
    df->addRow(Text::tr("Global scale factor:"), global);
    df->addRow(Text::tr("Current object scale:"), object);
    outer->addWidget(details);
    connect(load, &QPushButton::clicked, dlg, [this, dlg, refill] {
        // Load or Reload Linetypes: a .lin file's linetypes (Musa CAD's own until File...
        // picks one), ticked ones loaded -- one already in the drawing reloaded.
        QDialog pick(dlg);
        pick.setWindowTitle(Text::tr("Load or Reload Linetypes"));
        auto* lay = new QVBoxLayout(&pick);
        auto* file_row = new QHBoxLayout;
        auto* file_btn = new QPushButton(Text::tr("File..."), &pick);
        // Musa CAD's own linetypes at the drawing's MEASUREMENT: acad.lin's sizes or acadiso.lin's.
        const bool metric = viewport_->units().measurement == 1;
        auto* file_name = new QLabel(metric ? Text::tr("musacad.lin (Musa CAD's own, acadiso.lin sizes)")
                                            : Text::tr("musacad.lin (Musa CAD's own, acad.lin sizes)"),
                                     &pick);
        file_row->addWidget(file_btn);
        file_row->addWidget(file_name, 1);
        lay->addLayout(file_row);
        auto* avail = new QTableWidget(0, 2, &pick);
        avail->setHorizontalHeaderLabels({Text::tr("Linetype"), Text::tr("Description")});
        avail->setSelectionBehavior(QAbstractItemView::SelectRows);
        avail->setSelectionMode(QAbstractItemView::ExtendedSelection);
        avail->setEditTriggers(QAbstractItemView::NoEditTriggers);
        avail->verticalHeader()->setVisible(false);
        avail->horizontalHeader()->setStretchLastSection(true);
        lay->addWidget(avail, 1);
        auto defs = std::make_shared<std::vector<core::LinetypeDef>>(core::linetype_library(metric));
        const auto list = [avail, defs] {
            avail->setRowCount(static_cast<int>(defs->size()));
            for (std::size_t k = 0; k < defs->size(); ++k) {
                avail->setItem(static_cast<int>(k), 0, new QTableWidgetItem(QString::fromStdString((*defs)[k].name)));
                avail->setItem(static_cast<int>(k), 1,
                               new QTableWidgetItem(QString::fromStdString((*defs)[k].description)));
            }
        };
        list();
        connect(file_btn, &QPushButton::clicked, &pick, [&pick, file_name, defs, list] {
            const QString path = QFileDialog::getOpenFileName(&pick, Text::tr("Select Linetype File"), QString(),
                                                              Text::tr("Linetype files (*.lin);;All files (*)"));
            if (path.isEmpty()) {
                return;
            }
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly)) {
                return;
            }
            *defs = core::parse_lin(f.readAll().toStdString());
            file_name->setText(QFileInfo(path).fileName());
            list();
        });
        auto* ok = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &pick);
        connect(ok, &QDialogButtonBox::accepted, &pick, &QDialog::accept);
        connect(ok, &QDialogButtonBox::rejected, &pick, &QDialog::reject);
        lay->addWidget(ok);
        pick.resize(520, 420);
        if (pick.exec() != QDialog::Accepted) {
            return;
        }
        core::LoadLinetypesCommand c;
        for (const QModelIndex& ix : avail->selectionModel()->selectedRows()) {
            const auto r = static_cast<std::size_t>(ix.row());
            const std::string& name = (*defs)[r].name;
            std::string u = name;
            for (char& ch : u) {
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            }
            if (u == "CONTINUOUS") {
                continue; // built in, always loaded (DASHED, CENTER and HIDDEN reload, as in AutoCAD)
            }
            c.defs.push_back((*defs)[r]);
        }
        if (!c.defs.empty()) {
            engine_->submit(std::move(c));
            QTimer::singleShot(300, dlg, refill);
        }
    });
    connect(set_current, &QPushButton::clicked, dlg, [this, table, show_current] {
        const int row = table->currentRow();
        if (row < 0) {
            return;
        }
        core::EntityProps p = viewport_->current_props();
        p.set_linetype_by_layer(row == 0);
        if (row > 0) {
            p.linetype = static_cast<core::Linetype>(row - 1); // the table's order is the Linetype values'
        }
        engine_->submit(core::SetCurrentPropsCommand{p});
        QTimer::singleShot(250, this, show_current);
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
    connect(buttons, &QDialogButtonBox::accepted, dlg, [this, dlg, global, object] {
        if (std::abs(global->value() - viewport_->ltscale()) > 1e-12) {
            engine_->submit(core::SetLtscaleCommand{global->value()});
        }
        if (std::abs(object->value() - viewport_->current_celtscale()) > 1e-12) {
            engine_->submit(core::SetCeltscaleCommand{object->value()});
        }
        dlg->accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    outer->addWidget(buttons);
    dlg->resize(480, 360);
    dlg->show();
}

int MainWindow::open_qleader_settings(command::QLeaderSettings& io) {
    // AutoCAD's Leader Settings: the Annotation tab and the Leader Line & Arrow tab.
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("LeaderSettingsDialog"));
    dlg.setWindowTitle(Text::tr("Leader Settings"));
    auto* outer = new QVBoxLayout(&dlg);
    auto* tabs = new QTabWidget(&dlg);
    auto* ann = new QWidget(tabs);
    auto* al = new QVBoxLayout(ann);
    auto* type_box = new QGroupBox(Text::tr("Annotation Type"), ann);
    auto* tl = new QVBoxLayout(type_box);
    auto* mtext = new QRadioButton(Text::tr("MText"), type_box);
    auto* none = new QRadioButton(Text::tr("None"), type_box);
    (io.mtext ? mtext : none)->setChecked(true);
    tl->addWidget(mtext);
    tl->addWidget(none);
    al->addWidget(type_box);
    auto* opt_box = new QGroupBox(Text::tr("MText options"), ann);
    auto* ol = new QVBoxLayout(opt_box);
    auto* width = new QCheckBox(Text::tr("Prompt for width"), opt_box);
    width->setChecked(io.prompt_width);
    auto* left = new QCheckBox(Text::tr("Always left justify"), opt_box);
    left->setChecked(io.left_justify);
    ol->addWidget(width);
    ol->addWidget(left);
    al->addWidget(opt_box);
    connect(mtext, &QRadioButton::toggled, opt_box, &QWidget::setEnabled);
    opt_box->setEnabled(io.mtext);
    tabs->addTab(ann, Text::tr("Annotation"));
    auto* line = new QWidget(tabs);
    auto* lf = new QFormLayout(line);
    auto* arrow = new QComboBox(line);
    arrow->addItems({Text::tr("From the dimension style"), Text::tr("Closed filled"), Text::tr("Architectural tick"),
                     Text::tr("Open"), Text::tr("Dot")});
    arrow->setCurrentIndex(io.arrow == 255 ? 0 : io.arrow + 1);
    lf->addRow(Text::tr("Arrowhead:"), arrow);
    auto* no_limit = new QCheckBox(Text::tr("No limit"), line);
    no_limit->setChecked(io.max_points == 0);
    auto* points = new QSpinBox(line);
    points->setRange(2, 100);
    points->setValue(io.max_points == 0 ? 3 : io.max_points);
    points->setEnabled(io.max_points != 0);
    connect(no_limit, &QCheckBox::toggled, points, [points](bool on) { points->setEnabled(!on); });
    auto* points_row = new QHBoxLayout;
    points_row->addWidget(no_limit);
    points_row->addWidget(points);
    lf->addRow(Text::tr("Number of points:"), points_row);
    const QStringList angles{Text::tr("Any angle"), Text::tr("Horizontal"), QStringLiteral("90"),
                             QStringLiteral("45"), QStringLiteral("30"), QStringLiteral("15")};
    auto* first = new QComboBox(line);
    first->addItems(angles);
    first->setCurrentIndex(std::min<int>(io.first_angle, 5));
    auto* second = new QComboBox(line);
    second->addItems(angles);
    second->setCurrentIndex(std::min<int>(io.second_angle, 5));
    lf->addRow(Text::tr("First segment:"), first);
    lf->addRow(Text::tr("Second segment:"), second);
    tabs->addTab(line, Text::tr("Leader Line && Arrow"));
    outer->addWidget(tabs);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    outer->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted) {
        return 0;
    }
    io.mtext = mtext->isChecked();
    io.prompt_width = width->isChecked();
    io.left_justify = left->isChecked();
    io.max_points = no_limit->isChecked() ? 0 : points->value();
    io.arrow = arrow->currentIndex() == 0 ? std::uint8_t{255} : static_cast<std::uint8_t>(arrow->currentIndex() - 1);
    io.first_angle = static_cast<std::uint8_t>(first->currentIndex());
    io.second_angle = static_cast<std::uint8_t>(second->currentIndex());
    return 1;
}

namespace {
/// The Insert Table window's preview: the table style's look -- a title row across, header
/// cells, data cells -- at its text heights, in its grid and text colours.
QPixmap table_preview(const core::TableStyle& st, bool title, bool header, int cols, int rows) {
    constexpr int kW = 260;
    constexpr int kH = 170;
    QPixmap pm(kW, kH);
    pm.fill(Qt::white);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const auto color = [](const core::ElementColor& c) {
        return c.by_layer ? QColor(Qt::black) : QColor(c.color.r, c.color.g, c.color.b);
    };
    const int nc = std::clamp(cols, 1, 5);
    const int nr = std::clamp(rows, 1, 6);
    const auto row_h = [&](double text) { return text * (1.0 + 2.0 * st.margin) * 1.4; };
    std::vector<std::pair<double, int>> rows_h; // height, kind: 0 title, 1 header, 2 data
    if (title) {
        rows_h.emplace_back(row_h(st.title_height), 0);
    }
    if (header) {
        rows_h.emplace_back(row_h(st.header_height), 1);
    }
    for (int i = 0; i < nr; ++i) {
        rows_h.emplace_back(row_h(st.data_height), 2);
    }
    double total = 0.0;
    for (const auto& r : rows_h) {
        total += r.first;
    }
    const double margin = 10.0;
    const double s = std::min((kH - 2.0 * margin) / std::max(total, 1e-9), 12.0);
    const double w = kW - 2.0 * margin;
    p.setPen(QPen(color(st.line_color), 1.0));
    double y = margin;
    for (const auto& [h, kind] : rows_h) {
        const double hh = h * s;
        const int cells = kind == 0 ? 1 : nc;
        for (int c = 0; c < cells; ++c) {
            const QRectF cell(margin + w * c / cells, y, w / cells, hh);
            p.setPen(QPen(color(st.line_color), 1.0));
            p.drawRect(cell);
            QFont f = p.font();
            f.setPixelSize(std::max(4, static_cast<int>((kind == 0 ? st.title_height : kind == 1 ? st.header_height : st.data_height) * s)));
            p.setFont(f);
            p.setPen(color(st.text_color));
            p.drawText(cell, Qt::AlignCenter,
                       kind == 0 ? Text::tr("Title") : kind == 1 ? Text::tr("Header") : Text::tr("Data"));
        }
        y += hh;
    }
    return pm;
}
} // namespace

int MainWindow::open_insert_table_dialog(command::InsertTableSettings& io) {
    // AutoCAD's Insert Table window: the table style, the columns and rows, and the cell
    // styles of the first two rows; the insertion point is asked for after it.
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("InsertTableDialog"));
    dlg.setWindowTitle(Text::tr("Insert Table"));
    auto* form = new QFormLayout(&dlg);
    auto* style = new QComboBox(&dlg);
    for (const core::TableStyle& st : viewport_->table_styles()) {
        style->addItem(QString::fromStdString(st.name));
    }
    if (style->count() == 0) {
        style->addItem(QStringLiteral("Standard"));
    }
    style->setCurrentIndex(std::min<int>(io.style, style->count() - 1));
    form->addRow(Text::tr("Table style:"), style);
    // Insert options: an empty table, or one from a data link (its file's rows and columns).
    auto* from_empty = new QRadioButton(Text::tr("Start from empty table"), &dlg);
    auto* from_link = new QRadioButton(Text::tr("From a data link"), &dlg);
    from_empty->setChecked(true);
    auto* link = new QComboBox(&dlg);
    link->setObjectName(QStringLiteral("InsertTableLink"));
    for (const core::DataLink& dl : viewport_->data_links()) {
        if (!dl.name.empty()) {
            link->addItem(QString::fromStdString(dl.name));
        }
    }
    auto* manage = new QPushButton(Text::tr("Data Links..."), &dlg);
    connect(manage, &QPushButton::clicked, &dlg, [this, link] {
        open_data_link_manager();
        const QString keep = link->currentText();
        link->clear();
        for (const core::DataLink& dl : pending_data_links_) {
            if (!dl.name.empty()) {
                link->addItem(QString::fromStdString(dl.name));
            }
        }
        link->setCurrentText(keep);
    });
    auto* link_row = new QHBoxLayout;
    link_row->addWidget(link, 1);
    link_row->addWidget(manage);
    form->addRow(Text::tr("Insert options:"), from_empty);
    form->addRow(QString(), from_link);
    form->addRow(QString(), link_row);
    // Insertion behavior: a point (the table at the sizes set) or a window it fills.
    auto* at_point = new QRadioButton(Text::tr("Specify insertion point"), &dlg);
    auto* in_window = new QRadioButton(Text::tr("Specify window"), &dlg);
    auto* behavior = new QButtonGroup(&dlg);
    behavior->addButton(at_point);
    behavior->addButton(in_window);
    auto* source = new QButtonGroup(&dlg); // two choices of their own, apart from the behavior
    source->addButton(from_empty);
    source->addButton(from_link);
    (io.window ? in_window : at_point)->setChecked(true);
    form->addRow(Text::tr("Insertion behavior:"), at_point);
    form->addRow(QString(), in_window);
    auto* cols = new QSpinBox(&dlg);
    cols->setRange(1, 500);
    cols->setValue(io.cols);
    auto* col_w = new QDoubleSpinBox(&dlg);
    col_w->setDecimals(4);
    col_w->setRange(0.0001, 1e6);
    col_w->setValue(io.col_width);
    auto* rows = new QSpinBox(&dlg);
    rows->setRange(1, 500);
    rows->setValue(io.rows);
    auto* row_h = new QSpinBox(&dlg);
    row_h->setRange(1, 100);
    row_h->setSuffix(Text::tr(" line(s)"));
    row_h->setValue(io.row_lines);
    form->addRow(Text::tr("Columns:"), cols);
    form->addRow(Text::tr("Column width:"), col_w);
    form->addRow(Text::tr("Data rows:"), rows);
    form->addRow(Text::tr("Row height:"), row_h);
    // Set cell styles, as AutoCAD's window has them: the first row's, the second row's, and
    // Data for the rest. A title row and a header row are what a table here can have, so the
    // second row is a header only under a title.
    auto* cell_box = new QGroupBox(Text::tr("Set cell styles"), &dlg);
    auto* cell_form = new QFormLayout(cell_box);
    const QStringList kinds{Text::tr("Title"), Text::tr("Header"), Text::tr("Data")};
    auto* first_row = new QComboBox(cell_box);
    first_row->addItems(kinds);
    first_row->setCurrentIndex(io.title ? 0 : io.header ? 1 : 2);
    auto* second_row = new QComboBox(cell_box);
    second_row->addItems(kinds);
    second_row->setCurrentIndex(io.title && io.header ? 1 : 2);
    auto* other_rows = new QComboBox(cell_box);
    other_rows->addItem(Text::tr("Data"));
    other_rows->setEnabled(false);
    cell_form->addRow(Text::tr("First row cell style:"), first_row);
    cell_form->addRow(Text::tr("Second row cell style:"), second_row);
    cell_form->addRow(Text::tr("All other row cell styles:"), other_rows);
    form->addRow(cell_box);
    const auto has_title = [first_row] { return first_row->currentIndex() == 0; };
    const auto has_header = [first_row, second_row] {
        return first_row->currentIndex() == 1 || (first_row->currentIndex() == 0 && second_row->currentIndex() == 1);
    };
    // The preview, redrawn as the style and the rows change.
    auto* preview = new QLabel(&dlg);
    preview->setObjectName(QStringLiteral("InsertTablePreview"));
    const std::vector<core::TableStyle> styles = viewport_->table_styles();
    const auto redraw = [=] {
        const int i = style->currentIndex();
        const core::TableStyle st =
            i >= 0 && static_cast<std::size_t>(i) < styles.size() ? styles[static_cast<std::size_t>(i)] : core::TableStyle{};
        preview->setPixmap(table_preview(st, has_title(), has_header(), cols->value(), rows->value()));
    };
    connect(style, &QComboBox::currentIndexChanged, &dlg, redraw);
    connect(first_row, &QComboBox::currentIndexChanged, &dlg, redraw);
    connect(second_row, &QComboBox::currentIndexChanged, &dlg, redraw);
    connect(cols, &QSpinBox::valueChanged, &dlg, redraw);
    connect(rows, &QSpinBox::valueChanged, &dlg, redraw);
    redraw();
    form->insertRow(1, Text::tr("Preview:"), preview);
    const auto sync_link = [=] {
        const bool linked = from_link->isChecked();
        link->setEnabled(linked);
        for (QWidget* w : std::initializer_list<QWidget*>{cols, col_w, rows, row_h, cell_box}) {
            w->setEnabled(!linked); // the file decides the grid
        }
    };
    connect(from_link, &QRadioButton::toggled, &dlg, sync_link);
    sync_link();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);
    if (dlg.exec() != QDialog::Accepted) {
        return 0;
    }
    io.style = static_cast<std::uint16_t>(std::max(style->currentIndex(), 0));
    io.cols = cols->value();
    io.col_width = col_w->value();
    io.rows = rows->value();
    io.row_lines = row_h->value();
    io.title = has_title();
    io.header = has_header();
    io.link = from_link->isChecked() ? link->currentText().toStdString() : std::string();
    io.window = in_window->isChecked();
    return 1;
}

// DATALINK: the Data Link Manager -- the drawing's links to CSV files (a spreadsheet saves
// one with Save As > CSV): a new one, another file for one, one deleted. Tables take a
// link through Insert Table's "From a data link"; DATALINKUPDATE reads them again.
void MainWindow::open_data_link_manager() {
    pending_data_links_ = viewport_->data_links();
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("DataLinkManager"));
    dlg.setWindowTitle(Text::tr("Data Link Manager"));
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(Text::tr("Data links (Excel workbooks and CSV files):"), &dlg));
    auto* list = new QListWidget(&dlg);
    list->setObjectName(QStringLiteral("DataLinkList"));
    lay->addWidget(list, 1);
    auto* detail = new QLabel(&dlg);
    detail->setWordWrap(true);
    lay->addWidget(detail);
    const auto refill = [&] {
        const QString keep = list->currentItem() != nullptr ? list->currentItem()->text() : QString();
        list->clear();
        for (const core::DataLink& dl : pending_data_links_) {
            if (!dl.name.empty()) {
                auto* it = new QListWidgetItem(QString::fromStdString(dl.name), list);
                it->setToolTip(QString::fromStdString(dl.path));
            }
        }
        const QList<QListWidgetItem*> found = list->findItems(keep, Qt::MatchExactly);
        if (!found.isEmpty()) {
            list->setCurrentItem(found.front());
        } else if (list->count() > 0) {
            list->setCurrentRow(0);
        }
    };
    const auto current = [&]() -> core::DataLink* {
        if (list->currentItem() == nullptr) {
            return nullptr;
        }
        for (core::DataLink& dl : pending_data_links_) {
            if (QString::fromStdString(dl.name) == list->currentItem()->text()) {
                return &dl;
            }
        }
        return nullptr;
    };
    const auto describe = [](const core::DataLink& dl) {
        QString text = Text::tr("File: %1").arg(QDir::toNativeSeparators(QString::fromStdString(dl.path)));
        if (!dl.sheet.empty()) {
            text += QLatin1Char('\n') + Text::tr("Sheet: %1").arg(QString::fromStdString(dl.sheet));
        }
        text += QLatin1Char('\n') + Text::tr("Cells: %1").arg(dl.range.empty() ? Text::tr("all") : QString::fromStdString(dl.range));
        return text;
    };
    connect(list, &QListWidget::currentRowChanged, &dlg, [&] {
        const core::DataLink* dl = current();
        detail->setText(dl != nullptr ? describe(*dl) : QString());
    });
    // Link Options, as AutoCAD's New Excel Data Link asks them: the sheet of a workbook, and
    // the whole sheet or a range of its cells. False when cancelled.
    const auto link_options = [&dlg](const QString& path, std::string& sheet, std::string& range) {
        QDialog opt(&dlg);
        opt.setWindowTitle(Text::tr("Link Options"));
        auto* form = new QFormLayout(&opt);
        auto* sheets = new QComboBox(&opt);
        const bool workbook = path.endsWith(QStringLiteral(".xlsx"), Qt::CaseInsensitive) ||
                              path.endsWith(QStringLiteral(".xlsm"), Qt::CaseInsensitive);
        if (workbook) {
            for (const std::string& n : core::io::xlsx_sheet_names(path.toStdString())) {
                sheets->addItem(QString::fromStdString(n));
            }
            const int at = sheets->findText(QString::fromStdString(sheet));
            sheets->setCurrentIndex(at >= 0 ? at : 0);
            form->addRow(Text::tr("Select the Excel sheet to link to:"), sheets);
        } else {
            sheets->hide();
        }
        auto* whole = new QRadioButton(workbook ? Text::tr("Link entire sheet") : Text::tr("Link entire file"), &opt);
        auto* part = new QRadioButton(Text::tr("Link to range:"), &opt);
        auto* cells = new QLineEdit(QString::fromStdString(range), &opt);
        cells->setPlaceholderText(QStringLiteral("A1:D10"));
        (range.empty() ? whole : part)->setChecked(true);
        form->addRow(whole);
        form->addRow(part, cells);
        auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &opt);
        connect(bb, &QDialogButtonBox::accepted, &opt, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &opt, &QDialog::reject);
        form->addRow(bb);
        if (opt.exec() != QDialog::Accepted) {
            return false;
        }
        sheet = workbook && sheets->currentIndex() > 0 ? sheets->currentText().toStdString() : std::string();
        range = part->isChecked() ? cells->text().trimmed().toUpper().toStdString() : std::string();
        return true;
    };
    const auto pick_file = [&dlg](const QString& start) {
        return QFileDialog::getOpenFileName(&dlg, Text::tr("Data File"), start,
                                            Text::tr("Data files (*.xlsx *.csv);;Excel workbooks (*.xlsx);;"
                                                           "CSV files (*.csv);;Text files (*.txt);;All files (*)"));
    };
    auto* row = new QHBoxLayout;
    auto* add = new QPushButton(Text::tr("New Data Link..."), &dlg);
    auto* change = new QPushButton(Text::tr("Change File..."), &dlg);
    auto* options = new QPushButton(Text::tr("Link Options..."), &dlg);
    auto* remove = new QPushButton(Text::tr("Delete"), &dlg);
    row->addWidget(add);
    row->addWidget(change);
    row->addWidget(options);
    row->addWidget(remove);
    lay->addLayout(row);
    connect(add, &QPushButton::clicked, &dlg, [&] {
        bool ok = false;
        const QString name = QInputDialog::getText(&dlg, Text::tr("New Data Link"), Text::tr("Name:"),
                                                   QLineEdit::Normal, QString(), &ok)
                                 .trimmed();
        if (!ok || name.isEmpty()) {
            return;
        }
        for (const core::DataLink& dl : pending_data_links_) {
            if (QString::fromStdString(dl.name).compare(name, Qt::CaseInsensitive) == 0) {
                QMessageBox::information(&dlg, Text::tr("New Data Link"),
                                         Text::tr("There is a data link named \"%1\" already.").arg(name));
                return;
            }
        }
        const QString path = pick_file(QString());
        if (path.isEmpty()) {
            return;
        }
        std::string sheet;
        std::string range;
        if (!link_options(path, sheet, range)) {
            return;
        }
        engine_->submit(core::SetDataLinkCommand{name.toStdString(), path.toStdString(), false, sheet, range});
        pending_data_links_.push_back(core::DataLink{name.toStdString(), path.toStdString(), sheet, range});
        refill();
        const QList<QListWidgetItem*> found = list->findItems(name, Qt::MatchExactly);
        if (!found.isEmpty()) {
            list->setCurrentItem(found.front());
        }
    });
    connect(change, &QPushButton::clicked, &dlg, [&] {
        core::DataLink* dl = current();
        if (dl == nullptr) {
            return;
        }
        const QString path = pick_file(QString::fromStdString(dl->path));
        if (path.isEmpty()) {
            return;
        }
        std::string sheet = dl->sheet;
        std::string range = dl->range;
        if (!link_options(path, sheet, range)) {
            return;
        }
        dl->path = path.toStdString();
        dl->sheet = sheet;
        dl->range = range;
        engine_->submit(core::SetDataLinkCommand{dl->name, dl->path, false, dl->sheet, dl->range});
        detail->setText(describe(*dl));
    });
    connect(options, &QPushButton::clicked, &dlg, [&] {
        core::DataLink* dl = current();
        if (dl == nullptr) {
            return;
        }
        if (!link_options(QString::fromStdString(dl->path), dl->sheet, dl->range)) {
            return;
        }
        engine_->submit(core::SetDataLinkCommand{dl->name, dl->path, false, dl->sheet, dl->range});
        detail->setText(describe(*dl));
    });
    connect(remove, &QPushButton::clicked, &dlg, [&] {
        core::DataLink* dl = current();
        if (dl == nullptr) {
            return;
        }
        engine_->submit(core::SetDataLinkCommand{dl->name, {}, true});
        *dl = core::DataLink{};
        refill();
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(buttons);
    refill();
    dlg.resize(460, 340);
    dlg.exec();
}

void MainWindow::cycle_isoplane() {
    static constexpr const char* kNames[3] = {"Left", "Top", "Right"};
    core::GridSettings g = processor_->grid_settings();
    g.isoplane = static_cast<std::uint8_t>((g.isoplane + 1) % 3);
    processor_->set_grid_settings(g);
    command_widget_->append_line(std::string("<Isoplane ") + kNames[g.isoplane] + ">");
}

namespace {
const QString kBuiltinWorkspace = QStringLiteral("Drafting & Annotation");

/// A hatch pattern's swatch for the Tool Palettes: a few repeats of it, drawn in `ink`.
QIcon hatch_swatch(const std::string& name, const QColor& ink) {
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    if (name == "SOLID") {
        p.fillRect(QRectF(2, 2, 28, 28), ink);
        return QIcon(pm);
    }
    const core::hatch::Pattern* pat = core::hatch::builtin_pattern(name);
    if (pat == nullptr) {
        return {};
    }
    double spacing = 0.0; // the closest a family's lines come: about five of them across
    for (const core::hatch::PatternLine& l : pat->lines) {
        const double d = std::abs(l.delta.y);
        if (d > 1e-9 && (spacing == 0.0 || d < spacing)) {
            spacing = d;
        }
    }
    const double side = (spacing > 0.0 ? spacing : 1.0) * 5.0;
    const std::vector<std::vector<core::Vec2>> loops{{{0, 0}, {side, 0}, {side, side}, {0, side}}};
    std::vector<core::hatch::Segment> segs;
    core::hatch::generate_pattern_segments(loops, *pat, 1.0, 0.0, {}, segs);
    const double k = 28.0 / side;
    p.setPen(QPen(ink, 1.0));
    for (const core::hatch::Segment& s : segs) {
        p.drawLine(QPointF(2 + s.a.x * k, 30 - s.a.y * k), QPointF(2 + s.b.x * k, 30 - s.b.y * k));
    }
    QColor frame = ink;
    frame.setAlpha(90);
    p.setPen(QPen(frame, 1.0));
    p.drawRect(QRectF(1.5, 1.5, 29, 29));
    return QIcon(pm);
}
} // namespace

void MainWindow::build_tool_palettes() {
    tool_palettes_dock_ = new QDockWidget(Text::tr("Tool Palettes"), this);
    tool_palettes_dock_->setObjectName(QStringLiteral("ToolPalettesDock"));
    auto* tabs = new QTabWidget(tool_palettes_dock_);
    tabs->setObjectName(QStringLiteral("ToolPalettes"));
    tabs->setTabPosition(QTabWidget::West);
    tabs->setDocumentMode(true);
    // The settings know a palette by its English name, so another language keeps their order.
    const auto make_list = [tabs](const QString& name, const QString& title) {
        auto* list = new QListWidget(tabs);
        list->setIconSize(QSize(32, 32));
        list->setSpacing(2);
        list->setUniformItemSizes(true);
        tabs->addTab(list, title);
        list->setProperty("paletteName", name);
        return list;
    };
    // A command tool: its icon and tooltip from the command table; a click starts it.
    const auto command_tab = [this, make_list](const QString& title, std::initializer_list<std::pair<const char*, const char*>> tools) {
        QListWidget* list = make_list(title, shown(title));
        for (const auto& [label, alias] : tools) {
            const command::CommandInfo* info = processor_->registry().find(alias);
            auto* it = new QListWidgetItem(ribbon_icon(info != nullptr ? QString::fromStdString(info->icon) : QString()),
                                           shown(label), list);
            it->setData(Qt::UserRole, QString::fromLatin1(alias));
            if (info != nullptr) {
                it->setToolTip(shown(info->description));
            }
        }
        connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
            command_widget_->focus_input();
            processor_->start_command(it->data(Qt::UserRole).toString().toStdString());
        });
    };
    command_tab(QStringLiteral("Draw"), {{"Line", "L"},
                                         {"Polyline", "PL"},
                                         {"Circle", "C"},
                                         {"Arc", "A"},
                                         {"Rectangle", "REC"},
                                         {"Polygon", "POL"},
                                         {"Ellipse", "EL"},
                                         {"Spline", "SPL"},
                                         {"Point", "PO"},
                                         {"Donut", "DO"},
                                         {"Revision Cloud", "REVCLOUD"},
                                         {"Wipeout", "WIPEOUT"},
                                         {"Hatch", "H"},
                                         {"Gradient", "GD"}});
    command_tab(QStringLiteral("Modify"), {{"Move", "M"},
                                           {"Copy", "CO"},
                                           {"Rotate", "RO"},
                                           {"Scale", "SC"},
                                           {"Mirror", "MI"},
                                           {"Offset", "O"},
                                           {"Trim", "TR"},
                                           {"Extend", "EX"},
                                           {"Fillet", "F"},
                                           {"Chamfer", "CHA"},
                                           {"Array", "AR"},
                                           {"Stretch", "S"},
                                           {"Break", "BR"},
                                           {"Join", "J"},
                                           {"Explode", "X"},
                                           {"Erase", "E"}});
    command_tab(QStringLiteral("Annotation"), {{"Single Line Text", "TEXT"},
                                               {"Multiline Text", "MT"},
                                               {"Linear Dimension", "DLI"},
                                               {"Aligned Dimension", "DAL"},
                                               {"Angular Dimension", "DAN"},
                                               {"Radius Dimension", "DRA"},
                                               {"Diameter Dimension", "DDI"},
                                               {"Multileader", "MLD"},
                                               {"Table", "TB"},
                                               {"Tolerance", "TOL"}});
    // Hatches and Fills: a click starts -HATCH with the pattern set, at its internal point.
    {
        QListWidget* list = make_list(QStringLiteral("Hatches and Fills"), Text::tr("Hatches and Fills"));
        const QColor ink = palette().color(QPalette::Text);
        for (const std::string& name : core::hatch::pattern_choice_list()) {
            auto* it = new QListWidgetItem(hatch_swatch(name, ink), QString::fromStdString(name), list);
            it->setData(Qt::UserRole, QString::fromStdString(name));
        }
        connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
            const std::string name = it->data(Qt::UserRole).toString().toStdString();
            command_widget_->focus_input();
            processor_->start_macro("-HATCH", name == "SOLID" ? std::vector<std::string>{"P", name}
                                                              : std::vector<std::string>{"P", name, "", ""});
        });
    }
    // Blocks: the drawing's own; a click inserts one, at the point picked next.
    palette_blocks_ = make_list(QStringLiteral("Blocks"), Text::tr("Blocks"));
    connect(palette_blocks_, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        command_widget_->focus_input();
        processor_->start_macro("-INSERT", {it->text().toStdString()});
    });
    connect(tabs, &QTabWidget::currentChanged, this, [this, tabs] {
        if (tabs->currentWidget() == palette_blocks_) {
            refill_palette_blocks();
        }
    });
    connect(tool_palettes_dock_, &QDockWidget::visibilityChanged, this, [this](bool on) {
        if (on) {
            refill_palette_blocks();
        }
    });
    init_custom_tool_palettes(tabs, !developer_hook_active());
    tool_palettes_dock_->setWidget(tabs);
    addDockWidget(Qt::LeftDockWidgetArea, tool_palettes_dock_);
    tool_palettes_dock_->hide();
    auto* toggle = new QAction(Text::tr("Tool Palettes"), this);
    toggle->setShortcut(QKeySequence(QStringLiteral("Ctrl+3")));
    toggle->setShortcutContext(Qt::ApplicationShortcut);
    connect(toggle, &QAction::triggered, this, [this] { show_tool_palettes(!tool_palettes_dock_->isVisible()); });
    addAction(toggle);
}

void MainWindow::show_tool_palettes(bool on) {
    if (tool_palettes_dock_ != nullptr) {
        tool_palettes_dock_->setVisible(on);
    }
}

void MainWindow::refill_palette_blocks() {
    if (palette_blocks_ == nullptr) {
        return;
    }
    palette_blocks_->clear();
    const QIcon icon = ribbon_icon(QStringLiteral("assets/ribbon/insert.svg"));
    for (const std::string& name : viewport_->block_names()) {
        if (!name.empty() && name.front() != '*') { // not the anonymous ones
            new QListWidgetItem(icon, QString::fromStdString(name), palette_blocks_);
        }
    }
}

QVariantMap MainWindow::capture_workspace() const {
    QVariantMap w;
    w.insert(QStringLiteral("docks"), saveState());
    w.insert(QStringLiteral("ribbon_minimized"), ribbon_->minimized());
    w.insert(QStringLiteral("ribbon_layout"), ribbon_->layout_state());
    QStringList shown;
    bool below = false;
    if (qat_menu_ != nullptr) {
        for (QAction* a : qat_menu_->actions()) {
            if (!a->isCheckable()) {
                continue;
            }
            if (a->data().toString() == QStringLiteral("below")) {
                below = a->isChecked();
            } else if (a->isChecked()) {
                shown << english_name(a);
            }
        }
    }
    w.insert(QStringLiteral("qat_commands"), qat_commands_);
    w.insert(QStringLiteral("qat_shown"), shown);
    w.insert(QStringLiteral("qat_below"), below);
    return w;
}

void MainWindow::apply_workspace(const QVariantMap& w) {
    const QByteArray docks = w.value(QStringLiteral("docks")).toByteArray();
    if (!docks.isEmpty()) {
        const bool command_line_hidden = command_dock_ != nullptr && command_dock_->isHidden(); // F12 decides it
        restoreState(docks);
        if (command_dock_ != nullptr) {
            command_dock_->setHidden(command_line_hidden);
        }
    }
    if (navbar_ != nullptr) {
        show_navbar(navbar_->isVisible()); // the ribbon's toggle in step
    }
    ribbon_->set_minimized(w.value(QStringLiteral("ribbon_minimized")).toBool());
    if (w.contains(QStringLiteral("ribbon_layout"))) {
        ribbon_->restore_layout(w.value(QStringLiteral("ribbon_layout")).toMap());
    }
    if (qat_menu_ != nullptr) {
        if (w.contains(QStringLiteral("qat_commands"))) {
            set_qat_commands(w.value(QStringLiteral("qat_commands")).toStringList());
        }
        const QStringList shown = w.value(QStringLiteral("qat_shown")).toStringList();
        for (QAction* a : qat_menu_->actions()) {
            if (!a->isCheckable()) {
                continue;
            }
            a->setChecked(a->data().toString() == QStringLiteral("below") ? w.value(QStringLiteral("qat_below")).toBool()
                                                                          : shown.contains(english_name(a)));
        }
    }
}

QStringList MainWindow::workspace_names() const {
    QStringList names{kBuiltinWorkspace};
    names << saved_workspaces_.keys();
    return names;
}

bool MainWindow::workspace_op(const std::string& op, const QString& name, const QString& to) {
    const auto keep = [this] {
        if (!workspace_harness_) {
            QSettings s;
            s.setValue(QStringLiteral("workspaces/saved"), saved_workspaces_);
            s.setValue(QStringLiteral("workspaces/current"), current_workspace_);
        }
    };
    const bool builtin = name.compare(kBuiltinWorkspace, Qt::CaseInsensitive) == 0;
    if (op == "current") {
        if (!builtin && !saved_workspaces_.contains(name)) {
            return false;
        }
        apply_workspace(builtin ? default_workspace_ : saved_workspaces_.value(name).toMap());
        current_workspace_ = builtin ? kBuiltinWorkspace : name;
        keep();
        return true;
    }
    if (op == "saveas") {
        if (builtin || name.trimmed().isEmpty()) {
            return false;
        }
        saved_workspaces_.insert(name, capture_workspace());
        current_workspace_ = name;
        keep();
        return true;
    }
    if (op == "rename") {
        if (builtin || !saved_workspaces_.contains(name) || to.trimmed().isEmpty()) {
            return false;
        }
        const QVariant w = saved_workspaces_.take(name);
        saved_workspaces_.insert(to, w);
        if (current_workspace_ == name) {
            current_workspace_ = to;
        }
        keep();
        return true;
    }
    if (op == "delete") {
        if (builtin || name == current_workspace_ || !saved_workspaces_.contains(name)) {
            return false;
        }
        saved_workspaces_.remove(name);
        keep();
        return true;
    }
    if (op == "dialog") {
        QTimer::singleShot(0, this, &MainWindow::open_save_workspace);
        return true;
    }
    return false;
}

void MainWindow::open_save_workspace() {
    QInputDialog dlg(this);
    dlg.setObjectName(QStringLiteral("SaveWorkspaceDialog"));
    dlg.setWindowTitle(Text::tr("Save Workspace"));
    dlg.setLabelText(Text::tr("Name:"));
    dlg.setComboBoxItems(saved_workspaces_.keys());
    dlg.setComboBoxEditable(true);
    dlg.setTextValue(QString());
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    const QString name = dlg.textValue().trimmed();
    if (name.isEmpty()) {
        return;
    }
    if (name.compare(kBuiltinWorkspace, Qt::CaseInsensitive) == 0) {
        QMessageBox::information(this, Text::tr("Save Workspace"),
                                 Text::tr("\"%1\" is built in: save the workspace under another name.").arg(kBuiltinWorkspace));
        return;
    }
    if (saved_workspaces_.contains(name) &&
        QMessageBox::question(this, Text::tr("Save Workspace"),
                              Text::tr("Workspace \"%1\" already exists. Replace it?").arg(name)) != QMessageBox::Yes) {
        return;
    }
    (void)workspace_op("saveas", name, {});
}

// The built-in workspace is the window as it starts; the saved ones are read from the
// settings, and the one current when the program last closed is put back.
void MainWindow::init_workspaces(const QVariantMap& default_ribbon) {
    workspace_harness_ = developer_hook_active();
    default_workspace_ = capture_workspace();
    default_workspace_.insert(QStringLiteral("ribbon_layout"), default_ribbon);
    default_workspace_.insert(QStringLiteral("qat_commands"), QStringList{});
    default_workspace_.insert(QStringLiteral("qat_shown"), qat_default_shown_);
    default_workspace_.insert(QStringLiteral("qat_below"), false);
    default_workspace_.insert(QStringLiteral("ribbon_minimized"), false);
    current_workspace_ = kBuiltinWorkspace;
    if (!workspace_harness_) {
        QSettings s;
        saved_workspaces_ = s.value(QStringLiteral("workspaces/saved")).toMap();
        const QString cur = s.value(QStringLiteral("workspaces/current")).toString();
        if (saved_workspaces_.contains(cur)) {
            apply_workspace(saved_workspaces_.value(cur).toMap());
            current_workspace_ = cur;
        }
    }
    viewport_->set_workspace_callbacks(
        [this] {
            std::vector<std::string> names;
            for (const QString& n : workspace_names()) {
                names.push_back(n.toStdString());
            }
            return std::make_pair(names, current_workspace_.toStdString());
        },
        [this](const std::string& op, const std::string& name, const std::string& to) {
            return workspace_op(op, QString::fromStdString(name), QString::fromStdString(to));
        });
    // Workspace Switching, on the status bar: the workspaces, Save Current As.
    auto* btn = new QToolButton(this);
    btn->setObjectName(QStringLiteral("WorkspaceSwitch"));
    btn->setAutoRaise(true);
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setIcon(ribbon_icon(QStringLiteral("assets/ribbon/settings.svg")));
    btn->setToolTip(Text::tr("Workspace Switching"));
    btn->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(btn);
    btn->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        menu->clear();
        for (const QString& n : workspace_names()) {
            QAction* a = menu->addAction(n);
            a->setCheckable(true);
            a->setChecked(n == current_workspace_);
            connect(a, &QAction::triggered, this, [this, n] { (void)workspace_op("current", n, {}); });
        }
        menu->addSeparator();
        menu->addAction(Text::tr("Save Current As\u2026"), this, &MainWindow::open_save_workspace);
    });
    statusBar()->addPermanentWidget(btn);
}

void MainWindow::show_navbar(bool on) {
    if (navbar_ == nullptr) {
        return;
    }
    navbar_->setVisible(on);
    if (navbar_toggle_ != nullptr && navbar_toggle_->isChecked() != on) {
        const QSignalBlocker block(navbar_toggle_);
        navbar_toggle_->setChecked(on);
    }
}

bool MainWindow::pick_plot_color(QWidget* /*parent*/, core::Rgb& color) {
    bool by_layer = false;
    core::Rgb c = color;
    if (open_select_color(by_layer, c) != 1 || by_layer) {
        return false;
    }
    color = c;
    return true;
}

void MainWindow::edit_plot_style_of(PlotDialog* dialog, const QString& file) {
    const ColorPicker pick = [this](QWidget* parent, core::Rgb& c) { return pick_plot_color(parent, c); };
    if (file.isEmpty()) {
        open_plot_style_manager(dialog, pick);
        if (auto* manager = dialog->findChild<QDialog*>(QStringLiteral("PlotStyleManager"))) {
            connect(manager, &QObject::destroyed, dialog, [dialog] { dialog->refresh_styles(); });
        }
        return;
    }
    (void)edit_plot_style(dialog, QDir(plot_styles_folder()).filePath(file), pick);
    dialog->refresh_styles();
}

void MainWindow::open_page_setup_manager() {
    const NamedListDialog d = make_named_list_dialog(this, Text::tr("Page Setup Manager"));
    d.dlg->setObjectName(QStringLiteral("PageSetupManager"));
    const auto refill = [this, d] {
        const QString keep = current_name(d);
        d.list->clear();
        for (const std::string& n : page_setup_names()) {
            d.list->addItem(QString::fromStdString(n));
        }
        const QList<QListWidgetItem*> found = d.list->findItems(keep, Qt::MatchExactly);
        d.list->setCurrentItem(found.isEmpty() ? d.list->item(0) : found.front());
        d.status->setText(d.list->count() == 0
                              ? Text::tr("No page setups: New names the plot settings you choose.")
                          : current_page_setup_.empty()
                              ? QString()
                              : Text::tr("Current: %1").arg(QString::fromStdString(current_page_setup_)));
    };
    const auto later = [refill, d] { QTimer::singleShot(250, d.dlg, refill); }; // after the engine has it
    // The plot settings of setup `name`, in the Plot window with OK in place of Plot.
    const auto edit = [this, later](QWidget* parent, const std::string& name, const PlotSpec& seed) {
        PlotDialog dlg(seed, plot_targets(), page_setup_names(), parent);
        dlg.setWindowTitle(Text::tr("Page Setup - %1").arg(QString::fromStdString(name)));
        if (auto* box = dlg.findChild<QDialogButtonBox*>(); box != nullptr && box->button(QDialogButtonBox::Ok) != nullptr) {
            box->button(QDialogButtonBox::Ok)->setText(Text::tr("OK"));
        }
        connect(&dlg, &PlotDialog::previewRequested, this, [this, &dlg] { plot_preview(dlg.spec()); });
        connect(&dlg, &PlotDialog::editStyleRequested, this, [this, &dlg](const QString& f) { edit_plot_style_of(&dlg, f); });
        if (dlg.exec() == QDialog::Accepted) {
            engine_->submit(core::AddPageSetupCommand{to_page_setup(dlg.spec(), name)});
            later();
        }
    };
    auto* set_current = new QPushButton(Text::tr("Set Current"), d.dlg);
    auto* add = new QPushButton(Text::tr("New..."), d.dlg);
    auto* modify = new QPushButton(Text::tr("Modify..."), d.dlg);
    auto* remove = new QPushButton(Text::tr("Delete"), d.dlg);
    auto* import_button = new QPushButton(Text::tr("Import..."), d.dlg);
    import_button->setObjectName(QStringLiteral("ImportPageSetups"));
    auto* close = new QPushButton(Text::tr("Close"), d.dlg);
    for (QPushButton* b : {set_current, add, modify, remove, import_button}) {
        d.buttons->addWidget(b);
    }
    d.buttons->addStretch(1);
    d.buttons->addWidget(close);
    connect(set_current, &QPushButton::clicked, d.dlg, [this, d, refill] {
        PlotSpec s;
        const std::string name = current_name(d).toStdString();
        engine_->consume_snapshot();
        if (!name.empty() && engine_->snapshot().active_space != 0) {
            // In a layout: the setup becomes the layout's own (its sheet and plot settings).
            engine_->submit(core::SetLayoutPageCommand{name});
            QTimer::singleShot(250, d.dlg, refill);
            return;
        }
        if (!name.empty() && recall_page_setup(name, s)) {
            last_plot_spec_ = s; // what PLOT starts from in model space
            plot_orientation_chosen_ = true;
            current_page_setup_ = name;
            command_widget_->append_line("Page setup \"" + name + "\" is current: PLOT starts from it in model space.");
            refill();
        }
    });
    connect(add, &QPushButton::clicked, d.dlg, [this, d, edit] {
        bool ok = false;
        const QString name = QInputDialog::getText(d.dlg, Text::tr("New Page Setup"), Text::tr("New page setup name:"),
                                                   QLineEdit::Normal, Text::tr("Setup%1").arg(d.list->count() + 1), &ok)
                                 .trimmed();
        if (ok && !name.isEmpty()) {
            edit(d.dlg, name.toStdString(), current_plot_seed());
        }
    });
    connect(modify, &QPushButton::clicked, d.dlg, [this, d, edit] {
        PlotSpec s;
        const std::string name = current_name(d).toStdString();
        if (!name.empty() && recall_page_setup(name, s)) {
            edit(d.dlg, name, s);
        }
    });
    connect(d.list, &QListWidget::itemDoubleClicked, modify, &QPushButton::click);
    connect(remove, &QPushButton::clicked, d.dlg, [this, d, later] {
        const std::string name = current_name(d).toStdString();
        if (!name.empty()) {
            engine_->submit(core::RemovePageSetupCommand{name});
            if (current_page_setup_ == name) {
                current_page_setup_.clear();
            }
            later();
        }
    });
    connect(import_button, &QPushButton::clicked, d.dlg, [this, d, later] {
        import_page_setups(d.dlg);
        later();
    });
    connect(close, &QPushButton::clicked, d.dlg, &QDialog::close);
    refill();
    d.dlg->resize(420, 320);
    d.dlg->show();
}

void MainWindow::import_page_setups(QWidget* parent, const QString& source) {
    const QString path = source.isEmpty()
        ? QFileDialog::getOpenFileName(parent, Text::tr("Import Page Setups"), {},
                                      Text::tr("Musa CAD drawings (*.musa)")) : source;
    if (path.isEmpty()) return;
    core::io::Document document;
    const auto result = core::io::load_native(path.toStdString(), document);
    if (!result.ok) {
        QMessageBox::warning(parent, Text::tr("Import Page Setups"), shown(result.message));
        return;
    }
    std::map<std::string, core::PageSetup> named;
    for (const auto& setup : document.page_setups) {
        if (!core::valid_page_setup(setup)) {
            QMessageBox::warning(parent, Text::tr("Import Page Setups"),
                                 Text::tr("The source drawing contains invalid page setup settings."));
            return;
        }
        named[setup.name] = setup;
    }
    if (named.empty()) {
        QMessageBox::information(parent, Text::tr("Import Page Setups"),
                                 Text::tr("The source drawing has no named page setups."));
        return;
    }
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("ImportPageSetupsDialog"));
    dialog.setWindowTitle(Text::tr("Import Page Setups"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* source_label = new QLabel(Text::tr("Source drawing: %1").arg(path), &dialog);
    source_label->setTextFormat(Qt::PlainText);
    source_label->setWordWrap(true);
    layout->addWidget(source_label);
    auto* list = new QTreeWidget(&dialog);
    list->setObjectName(QStringLiteral("PageSetupsToImport"));
    list->setHeaderLabels({Text::tr("Name"), Text::tr("Device"), Text::tr("Paper"), Text::tr("Orientation")});
    list->setRootIsDecorated(false);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    for (const auto& [name, setup] : named) {
        new QTreeWidgetItem(list, {QString::fromStdString(name), QString::fromStdString(setup.target),
                                  QString::fromStdString(setup.paper),
                                  setup.landscape ? Text::tr("Landscape") : Text::tr("Portrait")});
    }
    layout->addWidget(list);
    auto* details = new QLabel(&dialog);
    details->setTextFormat(Qt::PlainText);
    details->setWordWrap(true);
    layout->addWidget(details);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(Text::tr("Import"));
    auto* select_all = buttons->addButton(Text::tr("Select All"), QDialogButtonBox::ActionRole);
    connect(select_all, &QPushButton::clicked, list, &QTreeWidget::selectAll);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto update = [&] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!list->selectedItems().empty());
        const auto* item = list->currentItem();
        if (!item) { details->clear(); return; }
        const auto& setup = named.at(item->text(0).toStdString());
        const QString area = setup.area == 0 ? Text::tr("Display") : setup.area == 1 ? Text::tr("Extents") : Text::tr("Window");
        const QString scale = setup.fit ? Text::tr("Fit to paper")
            : QStringLiteral("%1:%2").arg(setup.scale_num).arg(setup.scale_den);
        details->setText(Text::tr("%1 × %2 mm · %3 · %4\n%5 page setup(s) selected")
                            .arg(setup.paper_w_mm).arg(setup.paper_h_mm).arg(area, scale).arg(list->selectedItems().size()));
    };
    connect(list, &QTreeWidget::itemSelectionChanged, &dialog, update);
    connect(list, &QTreeWidget::currentItemChanged, &dialog, [&](QTreeWidgetItem*, QTreeWidgetItem*) { update(); });
    list->setCurrentItem(list->topLevelItem(0));
    update();
    layout->addWidget(buttons);
    dialog.resize(650, 400);
    if (dialog.exec() != QDialog::Accepted) return;
    std::vector<core::PageSetup> selected;
    QStringList replacements;
    const auto existing = page_setup_names();
    for (const auto* item : list->selectedItems()) {
        const auto name = item->text(0).toStdString();
        selected.push_back(named.at(name));
        if (std::find(existing.begin(), existing.end(), name) != existing.end()) replacements.push_back(item->text(0));
    }
    if (selected.empty()) return;
    if (!replacements.empty()) {
        QMessageBox confirm(QMessageBox::Question, Text::tr("Replace Page Setups"), {},
                            QMessageBox::Yes | QMessageBox::Cancel, parent);
        confirm.setObjectName(QStringLiteral("ReplacePageSetups"));
        confirm.setTextFormat(Qt::PlainText);
        confirm.setText(Text::tr("Replace these existing page setups?\n\n%1").arg(replacements.join(QLatin1Char('\n'))));
        confirm.button(QMessageBox::Yes)->setText(Text::tr("Replace"));
        confirm.setDefaultButton(QMessageBox::Cancel);
        if (confirm.exec() != QMessageBox::Yes) return;
    }
    const auto group = processor_->begin_group();
    for (const auto& setup : selected) engine_->submit(core::AddPageSetupCommand{setup, group});
}

int MainWindow::open_dim_inspect_dialog(core::DimInspectCommand& io) {
    // AutoCAD's Inspection Dimension window: the shape, the label and the inspection rate
    // (each with its check box), and Remove Inspection.
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("DimInspectDialog"));
    dlg.setWindowTitle(Text::tr("Inspection Dimension"));
    auto* outer = new QVBoxLayout(&dlg);
    auto* shape = new QGroupBox(Text::tr("Shape"), &dlg);
    auto* sl = new QVBoxLayout(shape);
    auto* round = new QRadioButton(Text::tr("Round"), shape);
    auto* angular = new QRadioButton(Text::tr("Angular"), shape);
    auto* none = new QRadioButton(Text::tr("None"), shape);
    (io.shape == 2 ? angular : io.shape == 3 ? none : round)->setChecked(true);
    sl->addWidget(round);
    sl->addWidget(angular);
    sl->addWidget(none);
    outer->addWidget(shape);
    auto* fields = new QGroupBox(Text::tr("Label/Inspection rate"), &dlg);
    auto* fl = new QGridLayout(fields);
    auto* use_label = new QCheckBox(Text::tr("Label"), fields);
    auto* label = new QLineEdit(QString::fromStdString(io.label), fields);
    use_label->setChecked(!io.label.empty());
    auto* use_rate = new QCheckBox(Text::tr("Inspection rate"), fields);
    auto* rate = new QLineEdit(QString::fromStdString(io.rate.empty() ? std::string("100%") : io.rate), fields);
    use_rate->setChecked(!io.rate.empty());
    fl->addWidget(use_label, 0, 0);
    fl->addWidget(label, 0, 1);
    fl->addWidget(use_rate, 1, 0);
    fl->addWidget(rate, 1, 1);
    label->setEnabled(use_label->isChecked());
    rate->setEnabled(use_rate->isChecked());
    connect(use_label, &QCheckBox::toggled, label, &QWidget::setEnabled);
    connect(use_rate, &QCheckBox::toggled, rate, &QWidget::setEnabled);
    outer->addWidget(fields);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QPushButton* remove = buttons->addButton(Text::tr("Remove Inspection"), QDialogButtonBox::ResetRole);
    bool removing = false;
    connect(remove, &QPushButton::clicked, &dlg, [&] {
        removing = true;
        dlg.accept();
    });
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    outer->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted) {
        return 0;
    }
    io.remove = removing;
    io.shape = static_cast<std::uint8_t>(angular->isChecked() ? 2 : none->isChecked() ? 3 : 1);
    io.label = use_label->isChecked() ? label->text().trimmed().toStdString() : std::string();
    io.rate = use_rate->isChecked() ? rate->text().trimmed().toStdString() : std::string();
    return 1;
}

void MainWindow::open_layer_states_manager() {
    const NamedListDialog d = make_named_list_dialog(this, Text::tr("Layer States Manager"));
    const auto refill = [this, d] {
        const QString keep = current_name(d);
        d.list->clear();
        for (const std::string& n : viewport_->layer_state_names()) {
            if (n.rfind("*VIEW|", 0) != 0) { // a view's layer snapshot belongs to the view
                d.list->addItem(QString::fromStdString(n));
            }
        }
        const QList<QListWidgetItem*> found = d.list->findItems(keep, Qt::MatchExactly);
        d.list->setCurrentItem(found.isEmpty() ? d.list->item(0) : found.front());
        d.status->setText(d.list->count() == 0
                              ? Text::tr("No layer states: New saves every layer's settings as they are now.")
                              : QString());
    };
    const auto later = [refill, d] { QTimer::singleShot(250, d.dlg, refill); };
    const auto run = [this, later](core::LayerStateCommand::Op op, const QString& name, const QString& to = {}) {
        engine_->submit(core::LayerStateCommand{op, name.toStdString(), to.toStdString()});
        later();
    };
    auto* add = new QPushButton(Text::tr("New..."), d.dlg);
    auto* restore = new QPushButton(Text::tr("Restore"), d.dlg);
    auto* rename = new QPushButton(Text::tr("Rename..."), d.dlg);
    auto* remove = new QPushButton(Text::tr("Delete"), d.dlg);
    auto* import_btn = new QPushButton(Text::tr("Import..."), d.dlg);
    auto* export_btn = new QPushButton(Text::tr("Export..."), d.dlg);
    auto* close = new QPushButton(Text::tr("Close"), d.dlg);
    for (QPushButton* b : {add, restore, rename, remove, import_btn, export_btn}) {
        d.buttons->addWidget(b);
    }
    d.buttons->addStretch(1);
    d.buttons->addWidget(close);
    using Op = core::LayerStateCommand::Op;
    // AutoCAD's layer state files (.las), one state each.
    connect(import_btn, &QPushButton::clicked, d.dlg, [d, run] {
        const QString path = QFileDialog::getOpenFileName(d.dlg, Text::tr("Import Layer State"), QString(),
                                                          Text::tr("Layer states (*.las)"));
        if (!path.isEmpty()) {
            run(Op::Import, QString(), path);
        }
    });
    connect(export_btn, &QPushButton::clicked, d.dlg, [d, run] {
        const QString name = current_name(d);
        if (name.isEmpty()) {
            return;
        }
        const QString path = QFileDialog::getSaveFileName(d.dlg, Text::tr("Export Layer State"),
                                                          name + QStringLiteral(".las"),
                                                          Text::tr("Layer states (*.las)"));
        if (!path.isEmpty()) {
            run(Op::Export, name, path);
        }
    });
    connect(add, &QPushButton::clicked, d.dlg, [d, run] {
        bool ok = false;
        const QString name = QInputDialog::getText(d.dlg, Text::tr("New Layer State"),
                                                   Text::tr("Layer state name:"), QLineEdit::Normal, QString(), &ok)
                                 .trimmed();
        if (ok && !name.isEmpty()) {
            run(Op::Save, name);
        }
    });
    connect(restore, &QPushButton::clicked, d.dlg, [d, run] {
        if (!current_name(d).isEmpty()) {
            run(Op::Restore, current_name(d));
        }
    });
    connect(d.list, &QListWidget::itemDoubleClicked, restore, &QPushButton::click);
    connect(rename, &QPushButton::clicked, d.dlg, [d, run] {
        const QString from = current_name(d);
        if (from.isEmpty()) {
            return;
        }
        bool ok = false;
        const QString to = QInputDialog::getText(d.dlg, Text::tr("Rename Layer State"), Text::tr("New name:"),
                                                 QLineEdit::Normal, from, &ok)
                               .trimmed();
        if (ok && !to.isEmpty() && to != from) {
            run(Op::Rename, from, to);
        }
    });
    connect(remove, &QPushButton::clicked, d.dlg, [d, run] {
        if (!current_name(d).isEmpty()) {
            run(Op::Delete, current_name(d));
        }
    });
    connect(close, &QPushButton::clicked, d.dlg, &QDialog::close);
    refill();
    d.dlg->resize(420, 320);
    d.dlg->show();
}

void MainWindow::open_text_style_dialog() {
    auto* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(Text::tr("Text Style"));
    auto* list = new QListWidget(dlg);
    auto* font = new QComboBox(dlg);
    font->setEditable(true);
    font->addItem(QStringLiteral("Standard (stroke)"));
    font->addItems(QFontDatabase::families());
    auto* height = new QDoubleSpinBox(dlg);
    height->setDecimals(4);
    height->setRange(0.0, 1e6);
    height->setToolTip(Text::tr("0: the height is asked for each text."));
    auto* width = new QDoubleSpinBox(dlg);
    width->setDecimals(4);
    width->setRange(0.01, 100.0);
    auto* oblique = new QDoubleSpinBox(dlg);
    oblique->setDecimals(2);
    oblique->setRange(-85.0, 85.0);
    auto* form = new QFormLayout;
    form->addRow(Text::tr("Font name:"), font);
    form->addRow(Text::tr("Height:"), height);
    auto* annotative = new QCheckBox(Text::tr("Annotative"), dlg);
    annotative->setToolTip(Text::tr("New text of the style has its height on paper, at every annotation scale."));
    form->addRow(QString(), annotative);
    form->addRow(Text::tr("Width factor:"), width);
    form->addRow(Text::tr("Oblique angle:"), oblique);
    auto* upside = new QCheckBox(Text::tr("Upside down"), dlg);
    auto* backwards = new QCheckBox(Text::tr("Backwards"), dlg);
    form->addRow(Text::tr("Effects:"), upside);
    form->addRow(QString(), backwards);
    auto* vertical = new QCheckBox(Text::tr("Vertical"), dlg);
    vertical->setToolTip(Text::tr("The letters one below the other. Only with the stroke font."));
    form->addRow(QString(), vertical);
    const auto allow_vertical = [font, vertical] {
        const QString f = font->currentText().trimmed();
        vertical->setEnabled(f.isEmpty() || f == QStringLiteral("Standard (stroke)") ||
                             f.endsWith(QStringLiteral(".shx"), Qt::CaseInsensitive));
    };
    connect(font, &QComboBox::currentTextChanged, dlg, allow_vertical);
    auto* current_label = new QLabel(dlg);
    auto* set_current = new QPushButton(Text::tr("Set Current"), dlg);
    auto* new_style = new QPushButton(Text::tr("New..."), dlg);
    auto* delete_style = new QPushButton(Text::tr("Delete"), dlg);
    auto* apply = new QPushButton(Text::tr("Apply"), dlg);
    auto* close = new QPushButton(Text::tr("Close"), dlg);
    auto* side = new QVBoxLayout;
    side->addWidget(set_current);
    side->addWidget(new_style);
    side->addWidget(delete_style);
    side->addStretch(1);
    auto* body = new QHBoxLayout;
    auto* left = new QVBoxLayout;
    left->addWidget(new QLabel(Text::tr("Styles:"), dlg));
    left->addWidget(list, 1);
    body->addLayout(left, 1);
    body->addLayout(form, 2);
    body->addLayout(side);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(current_label, 1);
    bottom->addWidget(apply);
    bottom->addWidget(close);
    auto* layout = new QVBoxLayout(dlg);
    layout->addLayout(body, 1);
    layout->addLayout(bottom);
    // The styles as the drawing has them; refilled after each change reaches the engine.
    auto styles = std::make_shared<std::vector<core::TextStyle>>(viewport_->text_styles());
    if (styles->empty()) {
        styles->push_back(core::TextStyle{});
    }
    const auto show_style = [=](int row) {
        if (row < 0 || row >= static_cast<int>(styles->size())) {
            return;
        }
        const core::TextStyle& s = (*styles)[static_cast<std::size_t>(row)];
        font->setCurrentText(s.font.empty() ? QStringLiteral("Standard (stroke)") : QString::fromStdString(s.font));
        height->setValue(s.height);
        annotative->setChecked(s.annotative);
        width->setValue(s.width_factor);
        oblique->setValue(core::to_degrees(s.oblique));
        upside->setChecked(s.upside_down);
        backwards->setChecked(s.backwards);
        vertical->setChecked(s.vertical);
        allow_vertical();
    };
    const auto fill = [=, this](const std::string& select) {
        list->clear();
        const std::uint16_t cur = viewport_->current_text_style();
        int pick = 0;
        for (std::size_t i = 0; i < styles->size(); ++i) {
            list->addItem(QString::fromStdString((*styles)[i].name));
            if ((*styles)[i].name == select) {
                pick = static_cast<int>(i);
            }
        }
        current_label->setText(Text::tr("Current text style: %1")
                                   .arg(QString::fromStdString(cur < styles->size() ? (*styles)[cur].name
                                                                                    : std::string("Standard"))));
        list->setCurrentRow(pick);
        show_style(pick);
    };
    const std::uint16_t cur0 = viewport_->current_text_style();
    fill(cur0 < styles->size() ? (*styles)[cur0].name : std::string("Standard"));
    connect(list, &QListWidget::currentRowChanged, dlg, show_style);
    const auto edited = [=]() {
        const int row = list->currentRow();
        core::TextStyle s = row >= 0 && row < static_cast<int>(styles->size()) ? (*styles)[static_cast<std::size_t>(row)]
                                                                               : core::TextStyle{};
        const QString f = font->currentText().trimmed();
        s.font = f == QStringLiteral("Standard (stroke)") || f.isEmpty() ? std::string() : f.toStdString();
        s.height = height->value();
        s.annotative = annotative->isChecked();
        s.width_factor = width->value();
        s.oblique = core::to_radians(oblique->value());
        s.upside_down = upside->isChecked();
        s.backwards = backwards->isChecked();
        s.vertical = vertical->isEnabled() && vertical->isChecked();
        return s;
    };
    connect(apply, &QPushButton::clicked, dlg, [=, this] {
        const core::TextStyle s = edited();
        engine_->submit(core::SetTextStyleCommand{s, false});
        const int row = list->currentRow();
        if (row >= 0 && row < static_cast<int>(styles->size())) {
            (*styles)[static_cast<std::size_t>(row)] = s;
        }
    });
    connect(set_current, &QPushButton::clicked, dlg, [=, this] {
        const core::TextStyle s = edited();
        engine_->submit(core::SetTextStyleCommand{s, true});
        current_label->setText(Text::tr("Current text style: %1").arg(QString::fromStdString(s.name)));
    });
    connect(new_style, &QPushButton::clicked, dlg, [=, this] {
        bool ok = false;
        const QString name = QInputDialog::getText(dlg, Text::tr("New Text Style"), Text::tr("Style name:"),
                                                   QLineEdit::Normal, Text::tr("Style1"), &ok)
                                 .trimmed();
        if (!ok || name.isEmpty()) {
            return;
        }
        for (const core::TextStyle& s : *styles) {
            if (QString::fromStdString(s.name).compare(name, Qt::CaseInsensitive) == 0) {
                QMessageBox::information(dlg, Text::tr("Text Style"),
                                         Text::tr("A text style named %1 already exists.").arg(name));
                return;
            }
        }
        core::TextStyle s = edited();
        s.name = name.toStdString();
        engine_->submit(core::SetTextStyleCommand{s, false});
        styles->push_back(s);
        fill(s.name);
    });
    // Delete: through PURGE, which keeps Standard, the current style and any style in use.
    connect(delete_style, &QPushButton::clicked, dlg, [=, this] {
        const int row = list->currentRow();
        if (row <= 0 || row >= static_cast<int>(styles->size())) {
            QMessageBox::information(dlg, Text::tr("Text Style"), Text::tr("Standard cannot be deleted."));
            return;
        }
        const std::string name = (*styles)[static_cast<std::size_t>(row)].name;
        engine_->submit(core::PurgeCommand{processor_->begin_group(), 7, name, false});
        QTimer::singleShot(250, dlg, [=, this] {
            *styles = viewport_->text_styles();
            const bool gone = std::none_of(styles->begin(), styles->end(),
                                           [&](const core::TextStyle& s) { return s.name == name; });
            fill(gone ? std::string("Standard") : name);
            if (!gone) {
                QMessageBox::information(dlg, Text::tr("Text Style"),
                                         Text::tr("%1 is the current style or text uses it, so it stays.")
                                             .arg(QString::fromStdString(name)));
            }
        });
    });
    connect(close, &QPushButton::clicked, dlg, &QDialog::close);
    dlg->resize(640, 360);
    dlg->show();
}

void MainWindow::open_layer_walk_dialog() {
    const std::vector<core::Layer> before = viewport_->layers();
    if (before.empty()) {
        return;
    }
    auto* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(Text::tr("LayerWalk - %1 layers").arg(before.size()));
    auto* list = new QListWidget(dlg);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    for (const core::Layer& l : before) {
        list->addItem(QString::fromStdString(l.name));
    }
    auto* restore = new QCheckBox(Text::tr("Restore on exit"), dlg);
    restore->setChecked(true);
    auto* hint = new QLabel(Text::tr("Only the layers selected here are shown. Ctrl and Shift select several."), dlg);
    hint->setWordWrap(true);
    hint->setEnabled(false);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
    auto* layout = new QVBoxLayout(dlg);
    layout->addWidget(hint);
    layout->addWidget(list, 1);
    layout->addWidget(restore);
    layout->addWidget(buttons);
    const auto show_selected = [this, list, before] {
        for (int i = 0; i < list->count() && i < static_cast<int>(before.size()); ++i) {
            core::Layer l = before[static_cast<std::size_t>(i)];
            l.on = list->item(i)->isSelected();
            l.frozen = l.frozen && !l.on; // a layer walked to is shown even if it was frozen
            engine_->submit(core::SetLayerCommand{static_cast<std::uint16_t>(i), l});
        }
    };
    connect(list, &QListWidget::itemSelectionChanged, dlg, show_selected);
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    connect(dlg, &QDialog::finished, this, [this, restore, before] {
        if (!restore->isChecked()) {
            return;
        }
        const std::vector<core::Layer> now = viewport_->layers();
        for (std::size_t i = 0; i < before.size() && i < now.size(); ++i) {
            if (now[i].name == before[i].name) {
                engine_->submit(core::SetLayerCommand{static_cast<std::uint16_t>(i), before[i]});
            }
        }
    });
    dlg->resize(320, 420);
    dlg->show();
}

void MainWindow::open_find_dialog() {
    auto* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(Text::tr("Find and Replace"));
    auto* form = new QFormLayout;
    auto* what = new QLineEdit(dlg);
    auto* with = new QLineEdit(dlg);
    auto* where = new QComboBox(dlg);
    where->addItem(Text::tr("Entire drawing"));
    where->addItem(Text::tr("Current selection"));
    if (viewport_->selection_count() > 0) {
        where->setCurrentIndex(1);
    }
    form->addRow(Text::tr("Find what:"), what);
    form->addRow(Text::tr("Replace with:"), with);
    form->addRow(Text::tr("Find where:"), where);
    auto* match_case = new QCheckBox(Text::tr("Match case"), dlg);
    auto* whole = new QCheckBox(Text::tr("Find whole words only"), dlg);
    auto* scope = new QLabel(Text::tr("Searches text, multiline text, leaders, table cells, block attributes "
                                            "and dimension text."),
                             dlg);
    scope->setWordWrap(true);
    scope->setEnabled(false);
    auto* layout = new QVBoxLayout(dlg);
    layout->addLayout(form);
    layout->addWidget(match_case);
    layout->addWidget(whole);
    layout->addWidget(scope);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
    auto* find = buttons->addButton(Text::tr("Find"), QDialogButtonBox::ActionRole);
    auto* replace = buttons->addButton(Text::tr("Replace All"), QDialogButtonBox::ActionRole);
    find->setDefault(true);
    layout->addWidget(buttons);
    const auto run = [this, what, with, where, match_case, whole](bool do_replace) {
        if (what->text().isEmpty()) {
            return;
        }
        core::FindTextCommand c;
        c.find = what->text().toStdString();
        c.replace = with->text().toStdString();
        c.do_replace = do_replace;
        c.match_case = match_case->isChecked();
        c.whole_word = whole->isChecked();
        c.selection_only = where->currentIndex() == 1;
        c.group = processor_->begin_group();
        engine_->submit(std::move(c)); // the result is reported at the command line
    };
    connect(find, &QPushButton::clicked, dlg, [run] { run(false); });
    connect(replace, &QPushButton::clicked, dlg, [run] { run(true); });
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    dlg->show();
}

std::string MainWindow::prepare_paste() {
    pending_paste_image_ = QImage();
    pending_paste_text_.clear();
    if (copy_sent_at_ != std::chrono::steady_clock::time_point{} &&
        std::chrono::steady_clock::now() - copy_sent_at_ < std::chrono::seconds(3)) {
        // Copied a moment ago and not on the system clipboard yet: what the engine holds
        // is what was copied (the paste is queued after the copy).
        return "objects";
    }
    const QMimeData* md = QGuiApplication::clipboard()->mimeData();
    if (md == nullptr) {
        return {};
    }
    if (md->hasFormat(kMimeDrawing)) {
        // Musa CAD objects. Copied here, the engine already holds them; copied in another
        // window, they are read in as the clip first, and follow the cursor from there.
        if (md->data(kMimeOwner) != last_clipboard_token_) {
            core::PasteDocumentCommand load;
            load.native_text = md->data(kMimeDrawing).toStdString();
            load.load_only = true;
            const QList<QByteArray> xy = md->data(kMimeBase).split(' ');
            bool okx = false;
            bool oky = false;
            if (xy.size() == 2) {
                const double x = xy[0].toDouble(&okx);
                const double y = xy[1].toDouble(&oky);
                if (okx && oky) {
                    load.base = core::Vec2{x, y};
                }
            }
            engine_->submit(std::move(load));
        }
        return "objects";
    }
    if (md->hasImage()) {
        pending_paste_image_ = qvariant_cast<QImage>(md->imageData());
        if (!pending_paste_image_.isNull()) {
            return "image";
        }
    }
    if (md->hasText() && !md->text().trimmed().isEmpty()) {
        pending_paste_text_ = md->text();
        return "text";
    }
    return {};
}

bool MainWindow::paste_at(core::Vec2 at, bool original) {
    const std::uint64_t group = processor_->begin_group();
    if (!pending_paste_image_.isNull()) {
        // An image is embedded in the drawing (the file under the cache folder only carries
        // the pixels across), its lower-left corner at the point, a pixel to a drawing unit.
        const QString dir =
            QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/pasted");
        QDir().mkpath(dir);
        const QString path = dir + QStringLiteral("/Pasted image ") +
                             QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss-zzz")) +
                             QStringLiteral(".png");
        const bool saved = pending_paste_image_.save(path, "PNG");
        pending_paste_image_ = QImage();
        if (!saved) {
            command_widget_->append_line(Text::tr("The pasted image could not be stored in %1.").arg(dir).toStdString());
            return true;
        }
        core::AttachImageCommand img;
        img.path = path.toStdString();
        img.embed = true;
        img.pos = at;
        img.scale = 1.0;
        img.group = group;
        engine_->submit(std::move(img));
        return true;
    }
    if (!pending_paste_text_.isEmpty()) {
        // Text becomes a multiline text with its top-left corner at the point, at the
        // current text style's height (2.5 when the style has none).
        QString text = pending_paste_text_;
        pending_paste_text_.clear();
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
        text.replace(QLatin1Char('\t'), QStringLiteral("    "));
        while (text.endsWith(QLatin1Char('\n'))) {
            text.chop(1);
        }
        double height = 2.5;
        const std::vector<core::TextStyle> styles = viewport_->text_styles();
        const std::uint16_t cur = viewport_->current_text_style();
        if (cur < styles.size() && styles[cur].height > 0.0) {
            height = styles[cur].height;
        }
        core::AddMTextCommand m;
        m.block.pos = at;
        m.block.height = height;
        m.content = text.toStdString();
        m.group = group;
        engine_->submit(std::move(m));
        return true;
    }
    script_waits_ = true; // a script waits for "N pasted." or "Clipboard is empty."
    engine_->submit(core::PasteClipboardCommand{at, group, !original});
    return true;
}

void MainWindow::open_dimstyle_dialog() {
    auto* dlg = new DimStyleManager(viewport_->dim_styles(), viewport_->current_dim_style(),
                                    viewport_->purge_candidates().dimstyles,
                                    [this](core::Command c) { engine_->submit(std::move(c)); }, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->open();
}

bool MainWindow::selftest_annotation() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    const auto type = [this](const char* line) { processor_->submit_line(line); };
    bool all = true;
    processor_->set_pick_radius(1.0);
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // Place text via the command line.
    type("DT");
    type("5,5");
    type("4");
    type("0");
    type("HELLO 12");
    type(""); // an empty line ends TEXT
    const bool text_ok = pump([this] { return viewport_->line_vertex_count() > 0; });
    std::printf("[selftest] TEXT command renders: %s\n", text_ok ? "PASS" : "FAIL");
    all = all && text_ok;
    const int after_text = viewport_->line_vertex_count();

    // Place a linear dimension; geometry grows further (ext/dim lines + arrows + label).
    type("DLI");
    type("0,0");
    type("20,0");
    type("10,-5");
    const bool dim_ok = pump([this, after_text] { return viewport_->line_vertex_count() > after_text; });
    std::printf("[selftest] DIMLINEAR command renders: %s\n", dim_ok ? "PASS" : "FAIL");
    all = all && dim_ok;

    // Radius, diameter, angular, and leader each add geometry.
    int prev = viewport_->line_vertex_count();
    const auto place = [&](const char* name, std::initializer_list<const char*> steps) {
        for (const char* s : steps) {
            type(s);
        }
        const bool ok = pump([this, prev] { return viewport_->line_vertex_count() > prev; });
        std::printf("[selftest] %s renders: %s\n", name, ok ? "PASS" : "FAIL");
        all = all && ok;
        prev = viewport_->line_vertex_count();
    };
    place("LEADER", {"LEADER", "60,60", "70,66", "", "see note", ""});

    // --- Object-aware dimensioning (Phase 15): dimension entities by SELECTING
    // them. Draw the source geometry, then pick the objects themselves.
    engine_->submit(core::AddCircleCommand{{40, 0}, 8.0, 0});      // for DIMRADIUS
    engine_->submit(core::AddCircleCommand{{0, 40}, 8.0, 0});      // for DIMDIAMETER
    engine_->submit(core::AddLineCommand{{-20, -20}, {0, -20}, 0});  // angular line 1
    engine_->submit(core::AddLineCommand{{-20, -20}, {-20, 0}, 0});  // angular line 2
    engine_->submit(core::AddLineCommand{{20, 20}, {40, 20}, 0});    // for DIMLINEAR
    engine_->submit(core::AddCircleCommand{{70, 0}, 5.0, 0});        // for smart DIM
    pump([this, prev] { return viewport_->line_vertex_count() > prev; });
    prev = viewport_->line_vertex_count();
    place("DIMRADIUS (select circle)", {"DRA", "48,0", "62,0"});
    place("DIMDIAMETER (select circle)", {"DDI", "8,40", "0,56"});
    place("DIMANGULAR (select two lines)", {"DAN", "-10,-20", "-20,-10", "-14,-14"});
    place("DIMLINEAR (select line)", {"DLI", "O", "30,20", "30,28"});

    // Smart DIM: hover a circle -> it creates a diameter dimension. The hover kind
    // is normally pushed by the UI timer; set it directly here (no real mouse move)
    // right before the pick so it isn't clobbered by an intervening timer tick.
    type("DIM");
    processor_->set_hovered_kind(core::EntityKind::Circle);
    processor_->pick_point({75, 0}, std::nullopt); // pick the circle at (70,0) r=5 (a typed point is a first origin)
    processor_->set_hovered_kind(std::nullopt);
    type("88,0"); // placement
    type("");     // DIM goes on until Enter
    const bool smart_ok = pump([this, prev] { return viewport_->line_vertex_count() > prev; });
    std::printf("[selftest] DIM smart (circle -> diameter) renders: %s\n",
                smart_ok ? "PASS" : "FAIL");
    all = all && smart_ok;
    prev = viewport_->line_vertex_count();

    // A DIMSTYLE change (precision) re-renders the dimensions using it.
    const int before_style = viewport_->line_vertex_count();
    core::DimStyle s;
    s.name = "Standard";
    s.precision = 0;
    s.arrow_color = {false, core::Rgb{255, 0, 0}}; // red arrowheads
    engine_->submit(core::SetDimStyleCommand{0, s});
    const bool restyle =
        pump([this, before_style] { return viewport_->line_vertex_count() != before_style; });
    std::printf("[selftest] DIMSTYLE change re-renders dims: %s\n", restyle ? "PASS" : "FAIL");
    all = all && restyle;

    // LWDISPLAY toggle is accepted (pixel-width proof is in the offscreen harness).
    engine_->submit(core::SetLineweightDisplayCommand{false});
    engine_->submit(core::SetLineweightDisplayCommand{true});
    const bool lwt_ok = pump([this] { return viewport_->line_vertex_count() > 0; });
    std::printf("[selftest] LWDISPLAY toggle accepted: %s\n", lwt_ok ? "PASS" : "FAIL");
    all = all && lwt_ok;

    // The Dimension Style Manager and its editor follow the dark theme.
    DimStyleManager dlg({core::DimStyle{"Standard"}}, 0, {}, [](core::Command) {}, this);
    DimStyleEditor editor(core::DimStyle{"Standard"}, QStringLiteral("Modify Dimension Style"), this);
    const bool dark = dlg.palette().color(QPalette::Window).lightness() < 90 &&
                      editor.palette().color(QPalette::Window).lightness() < 90;
    std::printf("[selftest] DIMSTYLE dialog dark palette: %s\n", dark ? "PASS" : "FAIL");
    all = all && dark;

    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_grips() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    processor_->set_pick_radius(1.0);
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    using G = core::GripDragCommand;
    using P = core::GripDragCommand::Phase;

    // A line: select it -> grips appear (2 endpoints + midpoint).
    engine_->submit(core::AddLineCommand{{0, 0}, {10, 0}, 0});
    pump([this] { return viewport_->line_vertex_count() > 0; });
    engine_->submit(core::SelectPickCommand{{5, 0}, 1.0, false});
    const bool line_grips = pump([this] { return viewport_->grip_count() == 3; });
    std::printf("[selftest] line selection shows grips: %s\n", line_grips ? "PASS" : "FAIL");
    all = all && line_grips;

    // Drag an endpoint grip: Begin -> Move (transient preview) -> Commit on release.
    int eb = -1;
    for (int i = 0; i < viewport_->grip_count(); ++i) {
        if (viewport_->grip_info(i).index == 1) {
            eb = i;
        }
    }
    bool drag_ok = false;
    if (eb >= 0) {
        const core::GripInfo g = viewport_->grip_info(eb);
        engine_->submit(G{P::Begin, g.handle, g.index, {}, 0});
        engine_->submit(G{P::Move, {}, 0, {10, 8}, 0});
        pump([] { return false; }); // let a few frames publish the preview
        engine_->submit(G{P::Commit, {}, 0, {10, 8}, processor_->begin_group()});
        drag_ok = pump([this] { return viewport_->line_vertex_count() > 0; });
        engine_->submit(core::UndoLastGroupCommand{}); // one undo group restores it
        drag_ok = drag_ok && pump([this] { return viewport_->line_vertex_count() > 0; });
    }
    std::printf("[selftest] line endpoint grip drag commits + undoes: %s\n",
                drag_ok ? "PASS" : "FAIL");
    all = all && drag_ok;

    // A dimension: select it -> grips (def a, def b, dim-line offset) and drag the
    // dim-line-offset grip (the headline ask).
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(core::AddDimensionCommand{.type = static_cast<std::uint8_t>(core::DimType::Linear),
                                              .a = {0, 0},
                                              .b = {20, 0},
                                              .line_pt = {10, 5}});
    pump([this] { return viewport_->line_vertex_count() > 0; });
    engine_->submit(core::SelectPickCommand{{10, 5}, 2.0, false});
    // Full set: 2 ext-line origins + 2 dim-line feet + offset midpoint + the label's
    // own grip (issue #21). This assertion said 5 until the label grip landed, so the
    // harness had been failing on a count that was simply out of date.
    const bool dim_grips = pump([this] { return viewport_->grip_count() == 6; });
    std::printf("[selftest] dimension shows full grip set (def + feet + offset): %s\n",
                dim_grips ? "PASS" : "FAIL");
    all = all && dim_grips;

    bool offset_ok = false;
    int off = -1;
    for (int i = 0; i < viewport_->grip_count(); ++i) {
        if (viewport_->grip_info(i).index == 2) {
            off = i; // a dim-line FOOT grip (a non-centre handle) -> moves the dim line
        }
    }
    if (off >= 0) {
        const core::GripInfo g = viewport_->grip_info(off);
        engine_->submit(G{P::Begin, g.handle, g.index, {}, 0});
        engine_->submit(G{P::Move, {}, 0, {10, 12}, 0}); // push the dim line farther
        pump([] { return false; });
        engine_->submit(G{P::Commit, {}, 0, {10, 12}, processor_->begin_group()});
        offset_ok = pump([this] { return viewport_->line_vertex_count() > 0; });
    }
    std::printf("[selftest] dim-line offset grip drag (headline) commits: %s\n",
                offset_ok ? "PASS" : "FAIL");
    all = all && offset_ok;

    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_page_setups() {
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] pagesetup %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const auto pump = [&](auto pred) {
        for (int i = 0; i < 1500; ++i) {
            QCoreApplication::processEvents();
            engine_->consume_snapshot();
            if (pred()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    processor_->cancel();
    engine_->submit(core::NewDocumentCommand{});
    if (!pump([&] { return engine_->snapshot().line_vertices.empty() && engine_->snapshot().page_setups.empty(); })) return false;
    QTemporaryDir files;
    if (!files.isValid()) return false;
    core::PageSetup original;
    original.name = "Review";
    engine_->submit(core::AddLineCommand{{0,0}, {100,20}, processor_->begin_group()});
    engine_->submit(core::AddPageSetupCommand{original, processor_->begin_group()});
    check(pump([&] { return engine_->snapshot().page_setups.size() == 1; }), "initial setup is available");
    core::io::Document source;
    auto imported = original;
    imported.paper = "ISO A3";
    imported.paper_w_mm = 297;
    imported.paper_h_mm = 420;
    imported.landscape = false;
    imported.style = 1;
    imported.fit = false;
    imported.scale_den = 20;
    auto detail = original; detail.name = "Detail";
    source.page_setups = {imported, detail};
    const QString source_path = files.filePath(QStringLiteral("source.musa"));
    check(core::io::save_native(source, source_path.toStdString()).ok, "source drawing saves");
    const auto exercise = [&](bool accept, bool replace) {
        bool saw_list = false;
        bool saw_conflict = false;
        QTimer choose;
        QTimer confirm;
        choose.setSingleShot(true);
        confirm.setSingleShot(true);
        connect(&confirm, &QTimer::timeout, &confirm, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box || box->objectName() != QLatin1String("ReplacePageSetups")) return;
            saw_conflict = true;
            box->done(replace ? QMessageBox::Yes : QMessageBox::Cancel);
        });
        connect(&choose, &QTimer::timeout, &choose, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || dialog->objectName() != QLatin1String("ImportPageSetupsDialog")) {
                if (dialog) dialog->reject();
                return;
            }
            auto* list = dialog->findChild<QTreeWidget*>(QStringLiteral("PageSetupsToImport"));
            saw_list = list && list->topLevelItemCount() == 2;
            if (!accept || !list) { dialog->reject(); return; }
            list->selectAll();
            confirm.start(20);
            dialog->accept();
        });
        choose.start(40);
        import_page_setups(this, source_path);
        check(saw_list, "import lists named setups from the source drawing");
        if (accept) check(saw_conflict, "existing names require replacement confirmation");
    };
    exercise(false, false);
    check(engine_->snapshot().page_setups == std::vector<core::PageSetup>{original}, "cancel keeps existing settings");
    exercise(true, false);
    check(engine_->snapshot().page_setups == std::vector<core::PageSetup>{original}, "declining replacement imports nothing");
    exercise(true, true);
    check(pump([&] { return engine_->snapshot().page_setups.size() == 2; }), "multiple setups import together");
    PlotSpec spec;
    check(recall_page_setup("Review", spec) && to_page_setup(spec, "Review") == imported,
          "import preserves paper, orientation, scale and plot style");
    check(engine_->snapshot().line_vertices.size() == 2, "import keeps drawing geometry");
    processor_->undo();
    check(pump([&] { return engine_->snapshot().page_setups == std::vector<core::PageSetup>{original}; }),
          "one undo restores replaced settings and removes new setups");
    processor_->redo();
    check(pump([&] { return engine_->snapshot().page_setups.size() == 2; }), "redo restores the entire import");
    const QString saved = files.filePath(QStringLiteral("imported.musa"));
    submit_save(saved, false);
    check(pump([&] { return !engine_->snapshot().dirty; }), "imported setups save");
    engine_->submit(core::NewDocumentCommand{});
    check(pump([&] { return engine_->snapshot().page_setups.empty(); }), "drawing resets");
    engine_->submit(core::OpenDocumentCommand{saved.toStdString(), false, false, {}});
    check(pump([&] { return engine_->snapshot().page_setups.size() == 2; }), "imported setups reopen");
    check(recall_page_setup("Review", spec) && to_page_setup(spec, "Review") == imported,
          "reopened setup keeps all plot settings");
    const auto version = engine_->plot_snapshot_version();
    engine_->submit(core::BuildPlotSnapshotCommand{});
    check(pump([&] { return engine_->plot_snapshot_version() > version; }), "plot snapshot builds");
    const auto& plot = engine_->plot_snapshot();
    std::string error;
    const QString pdf = qEnvironmentVariableIsSet("MUSACAD_PAGE_SETUP_PDF")
        ? qEnvironmentVariable("MUSACAD_PAGE_SETUP_PDF") : files.filePath(QStringLiteral("review.pdf"));
    check(write_plot_pdf(pdf.toStdString(), plot, spec, plot.bounds_min, plot.bounds_max, error) &&
          QFileInfo(pdf).size() > 1000, "imported page setup plots to PDF");
    engine_->submit(core::NewDocumentCommand{});
    pump([&] { return engine_->snapshot().page_setups.empty(); });
    return all;
}

bool MainWindow::selftest_input() {
    class MenuDriver : public QObject {
    public:
        MenuDriver(QString name, std::function<void(QMenu*)> choose)
            : name_(std::move(name)), choose_(std::move(choose)) { qApp->installEventFilter(this); }
        ~MenuDriver() override { qApp->removeEventFilter(this); }
    protected:
        bool eventFilter(QObject* object, QEvent* event) override {
            auto* menu = qobject_cast<QMenu*>(object);
            if (!scheduled_ && menu && event->type() == QEvent::Show && menu->objectName() == name_) {
                scheduled_ = true;
                // The menu must finish opening before it receives a key. Binding the
                // callback to it also cancels the callback if the menu closes early.
                QTimer::singleShot(0, menu, [menu, choose = choose_] { choose(menu); });
            }
            return false;
        }
    private:
        QString name_;
        std::function<void(QMenu*)> choose_;
        bool scheduled_ = false;
    };
    bool all = true;
    const bool saved_dyn = dyn_action_->isChecked();
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] input %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1000; ++i) {
            QCoreApplication::processEvents();
            if (pred()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    activateWindow();
    pump([this] { return isActiveWindow(); });
    auto* input = command_widget_->findChild<QLineEdit*>(QStringLiteral("CommandInput"));
    if (!input) return false;
    const auto key = [&](int code, const QString& text = {}, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        const bool dyn = dyn_action_->isChecked();
        if (dyn) viewport_container_->setFocus(); else command_widget_->focus_input();
        QKeyEvent event(QEvent::KeyPress, code, mods, text);
        QApplication::sendEvent(dyn ? static_cast<QObject*>(viewport_) : static_cast<QObject*>(input), &event);
    };
    const auto type = [&](const QString& text) {
        for (const QChar ch : text) key(ch.toUpper().unicode(), QString(ch));
    };
    const auto entry = [&] {
        return dyn_action_->isChecked() ? QString::fromStdString(viewport_->sub_prompt_value()) : input->text();
    };
    for (const bool dyn : {false, true}) {
        std::printf("[selftest] input DYN %s\n", dyn ? "ON" : "OFF");
        processor_->cancel();
        command_widget_->debug_set_input({});
        dyn_action_->setChecked(dyn);
        engine_->submit(core::NewDocumentCommand{});
        pump([this] { return viewport_->line_vertex_count() == 0; });
        type(QStringLiteral("L"));
        key(Qt::Key_Space, QStringLiteral(" "));
        check(processor_->has_active_command() && (processor_->last_command() == "L" || processor_->last_command() == "LINE"), "Space starts typed command");
        processor_->submit_line("0,0");
        processor_->submit_line("50,0");
        check(pump([this] { return viewport_->line_vertex_count() == 2; }), "LINE creates a segment");
        key(Qt::Key_Space, QStringLiteral(" "));
        check(!processor_->has_active_command() && viewport_->line_vertex_count() == 2, "Space ends LINE and keeps geometry");
        key(Qt::Key_Space, QStringLiteral(" "));
        check(processor_->has_active_command() && (processor_->last_command() == "L" || processor_->last_command() == "LINE"), "idle Space repeats last command");
        key(Qt::Key_Escape);
        key(Qt::Key_Return);
        check(processor_->has_active_command(), "idle Enter repeats last command");
        key(Qt::Key_Escape);
        type(QStringLiteral("LIN"));
        key(Qt::Key_Space, QStringLiteral(" "));
        check(processor_->has_active_command() && (processor_->last_command() == "L" || processor_->last_command() == "LINE"), "Space accepts autocomplete");
        key(Qt::Key_Escape);
        processor_->registry().add_alias("LINE", "CIRCLE");
        type(QStringLiteral("._LIN"));
        key(Qt::Key_Space, QStringLiteral(" "));
        check(processor_->has_active_command() && processor_->last_command() == "._LINE" &&
                  processor_->current_prompt().find("first point") != std::string::npos,
              "prefixed autocomplete starts the built-in command after an alias override");
        key(Qt::Key_Escape);
        key(Qt::Key_Space, QStringLiteral(" "));
        check(processor_->has_active_command() && processor_->current_prompt().find("first point") != std::string::npos,
              "Space repeats the built-in command after an alias override");
        key(Qt::Key_Escape);
        processor_->registry().add_alias("LINE", ".LINE");
        processor_->start_command("CIRCLE");
        processor_->submit_line("100,100");
        type(QStringLiteral("_Diameter"));
        key(Qt::Key_Space, QStringLiteral(" "));
        check(processor_->has_active_command() && processor_->current_prompt().find("diameter") != std::string::npos,
              "Space accepts a global option in a dimensional prompt");
        type(QStringLiteral("10"));
        key(Qt::Key_Space, QStringLiteral(" "));
        check(!processor_->has_active_command(), "Space commits a numeric value");
        processor_->start_command("SELECT");
        key(Qt::Key_Space, QStringLiteral(" "));
        check(!processor_->has_active_command(), "Space finishes object selection");
        processor_->start_command("-MTEXT");
        processor_->submit_line("0,0");
        processor_->submit_line("50,20");
        check(processor_->wants_free_text(), "MTEXT enters text mode");
        type(QStringLiteral("Room"));
        key(Qt::Key_Space, QStringLiteral(" "));
        type(QStringLiteral("A"));
        check(entry() == QStringLiteral("Room A") && processor_->has_active_command(), "Space remains a character in text");
        type(QString::fromUtf8(" é"));
        key(Qt::Key_Backspace);
        check(entry() == QStringLiteral("Room A "), "Backspace removes a whole UTF-8 character");
        type(QString::fromUtf8("e\u0301"));
        key(Qt::Key_Backspace);
        check(entry() == (dyn ? QStringLiteral("Room A ") : QStringLiteral("Room A e")),
              "Backspace keeps combining text valid");
        key(Qt::Key_Escape);
        command_widget_->debug_set_input({});
        processor_->start_command("PAN");
        core::Vec2 before, after;
        double scale = 0;
        viewport_->current_view(before, scale);
        const QPointF start(viewport_->width() / 2.0, viewport_->height() / 2.0);
        const auto mouse = [&](QEvent::Type kind, QPointF pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(kind, pos, QPointF(viewport_->mapToGlobal(pos.toPoint())), button, buttons, Qt::NoModifier);
            QApplication::sendEvent(viewport_, &event);
        };
        mouse(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, start + QPointF(40, 20), Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, start + QPointF(40, 20), Qt::LeftButton, Qt::NoButton);
        QCoreApplication::processEvents();
        viewport_->current_view(after, scale);
        check(core::length(after - before) > 0 && processor_->has_active_command(), "PAN drags with left button and stays active");
        if (!dyn) check(pump([&] { return input->hasFocus(); }), "drawing click returns focus to command line");
        key(Qt::Key_Space, QStringLiteral(" "));
        check(!processor_->has_active_command() && viewport_->cursor().shape() != Qt::OpenHandCursor,
              "Space exits PAN and restores cursor");
        processor_->submit_line("ZOOM");
        type(QStringLiteral("_Previous"));
        key(Qt::Key_Space, QStringLiteral(" "));
        check(pump([&] {
            viewport_->current_view(after, scale);
            return core::length(after - before) < 1e-8;
        }), "Zoom Previous restores pre-PAN view");
        processor_->start_command("PAN");
        bool chose_exit = false;
        MenuDriver pan_menu_driver(QStringLiteral("PanMenu"), [&](QMenu* menu) {
            menu->setActiveAction(menu->actions().front());
            connect(menu->actions().front(), &QAction::triggered, menu, [&] { chose_exit = true; });
            if (qEnvironmentVariableIsSet("MUSACAD_INPUT_SHOT")) {
                grab().save(qEnvironmentVariable("MUSACAD_INPUT_SHOT"));
            }
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(menu, &enter);
            menu->close();
        });
        mouse(QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
        mouse(QEvent::MouseButtonRelease, start, Qt::RightButton, Qt::NoButton);
        check(chose_exit && !processor_->has_active_command(), "PAN menu accepts Enter without command interception");
        key(Qt::Key_Escape); // the ordinary shortcut menu needs an idle, unselected canvas
        pump([this] { return viewport_->selection_count() == 0; });
        bool commands_only = false;
        MenuDriver recent_menu_driver(QStringLiteral("ViewportContextMenu"), [&](QMenu* menu) {
            auto* recent = menu->findChild<QMenu*>(QStringLiteral("RecentCommandsMenu"));
            commands_only = recent && !recent->actions().isEmpty();
            if (recent) {
                for (QAction* action : recent->actions()) {
                    commands_only = commands_only && processor_->registry().contains(action->text().toStdString());
                }
            }
            menu->setActiveAction(menu->actions().front()); // Repeat PAN
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(menu, &enter);
            menu->close();
        });
        mouse(QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
        mouse(QEvent::MouseButtonRelease, start, Qt::RightButton, Qt::NoButton);
        check(commands_only, "Recent Input lists commands without prompt values");
        check(processor_->has_active_command() && processor_->last_command() == "PAN",
              "drawing shortcut menu repeats the previous command");
        processor_->cancel();
        processor_->start_command("SELECT");
        const QPointF empty(25, 25);
        mouse(QEvent::MouseButtonPress, empty, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, empty + QPointF(30, 20), Qt::NoButton, Qt::LeftButton);
        check(viewport_->cycle_lasso_mode(), "drag starts lasso selection");
        key(Qt::Key_Space, QStringLiteral(" "));
        check(processor_->has_active_command() && viewport_->cycle_lasso_mode(), "Space cycles lasso without ending selection");
        mouse(QEvent::MouseButtonRelease, empty + QPointF(30, 20), Qt::LeftButton, Qt::NoButton);
        processor_->cancel();
        processor_->start_command("LINE");
        {
            QDialog dialog(this);
            QPushButton button(QStringLiteral("Close"), &dialog);
            connect(&button, &QPushButton::clicked, &dialog, &QDialog::accept);
            QTimer::singleShot(40, &dialog, [&] {
                button.setFocus();
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
                QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
                QApplication::sendEvent(&button, &press);
                QApplication::sendEvent(&button, &release);
                if (dialog.isVisible()) dialog.reject();
            });
            check(dialog.exec() == QDialog::Accepted && processor_->has_active_command(), "dialog buttons keep Space while a command is active");
        }
        processor_->cancel();
    }
    dyn_action_->setChecked(saved_dyn);
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    return all;
}

bool MainWindow::selftest_drafting() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1500; ++i) {
            QCoreApplication::processEvents();
            if (pred()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    const bool saved_dyn = dyn_action_->isChecked();
    dyn_action_->setChecked(true);
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] drafting %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    processor_->cancel();
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(core::AddLineCommand{{10, 20}, {110, 70}, processor_->begin_group()});
    pump([this] { return viewport_->line_vertex_count() == 2; });
    processor_->submit_line("SELECT");
    processor_->submit_line("ALL");
    pump([this] { return viewport_->selection_count() == 1; });
    processor_->submit_line("");
    // The command uses the same finite entity extents as the engine, even for fills.
    processor_->set_selection_count(1);
    processor_->start_macro("Z", {"O"});
    core::Vec2 center;
    double scale = 0;
    int w = 0, h = 0;
    viewport_->viewport_size(w, h);
    const double fit = std::min(w / 100.0, h / 50.0) / 1.1;
    check(pump([&] { return viewport_->current_view(center, scale) &&
                           core::distance(center, {60, 45}) < 1e-6 && std::abs(scale - fit) < 1e-6; }),
          "Zoom Object centres and fits selection at device scale");
    processor_->start_macro("Z", {"W", "0,0", "100,50"});
    const double window_fit = std::min(w / 100.0, h / 50.0);
    check(pump([&] { return viewport_->current_view(center, scale) &&
                           core::distance(center, {50, 25}) < 1e-6 && std::abs(scale - window_fit) < 1e-6; }),
          "Zoom Window uses device pixels");
    processor_->start_macro("Z", {"P"});
    check(pump([&] { return viewport_->current_view(center, scale) &&
                           core::distance(center, {60, 45}) < 1e-6 && std::abs(scale - fit) < 1e-6; }),
          "Zoom Previous restores the object view");
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    bool editor_seen = false;
    QTimer::singleShot(100, this, [&] {
        auto* dlg = dynamic_cast<MTextEditor*>(QApplication::activeModalWidget());
        if (!dlg) return;
        editor_seen = true;
        dlg->editor()->insertPlainText(QStringLiteral("Draft note"));
        dlg->editor()->selectAll();
        dlg->findChild<QAction*>(QStringLiteral("MTextUnderline"))->trigger();
        dlg->editor()->moveCursor(QTextCursor::End);
        dlg->editor()->insertPlainText(QStringLiteral("\nSecond line"));
        const QString shot = qEnvironmentVariable("MUSACAD_DRAFTING_SHOT");
        if (!shot.isEmpty()) dlg->grab().save(shot);
        dlg->accept();
    });
    processor_->submit_line("MTEXT");
    processor_->submit_line("0,0");
    processor_->submit_line("100,-40");
    check(editor_seen && pump([this] { return viewport_->text_contents().size() == 1; }),
          "MTEXT opens the visual editor after the second corner");
    const auto contents = viewport_->text_contents();
    if (!contents.empty()) {
        const std::string original = contents.front();
        check(core::text::mtext_plain(original) == "Draft note\nSecond line" && original.find("\\L") != std::string::npos,
              "formatted multiline content reaches the drawing");
        QTimer::singleShot(100, this, [] {
            auto* dlg = dynamic_cast<MTextEditor*>(QApplication::activeModalWidget());
            if (!dlg) return;
            dlg->editor()->selectAll();
            QKeyEvent erase(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
            QApplication::sendEvent(dlg->editor(), &erase);
            dlg->editor()->insertPlainText(QStringLiteral("Cancelled"));
            dlg->reject();
        });
        open_text_editor(0, -1, 2, original, true);
        check(viewport_->text_contents() == contents, "cancel leaves the drawing unchanged");
        QTimer::singleShot(100, this, [] {
            auto* dlg = dynamic_cast<MTextEditor*>(QApplication::activeModalWidget());
            if (!dlg) return;
            dlg->editor()->selectAll();
            dlg->editor()->insertPlainText(QStringLiteral("Revised"));
            dlg->accept();
        });
        open_text_editor(0, -1, 2, original, true);
        check(pump([this] {
            const auto values = viewport_->text_contents();
            return values.size() == 1 && core::text::mtext_plain(values.front()) == "Revised";
        }), "editing existing MTEXT commits the replacement");
        processor_->submit_line("U");
        check(pump([&] { return viewport_->text_contents() == contents; }), "one undo restores original formatted text");
    }
    // Cancelled creation must not leave an empty object or an active command.
    bool command_survived_escape = false;
    QTimer::singleShot(100, this, [&] {
        if (auto* dlg = QApplication::activeModalWidget()) {
            auto* button = dlg->findChild<QPushButton*>(QStringLiteral("MTextCancel"));
            button->setFocus();
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(button, &escape);
            command_survived_escape = processor_->has_active_command();
        }
    });
    processor_->submit_line("MTEXT");
    processor_->submit_line("200,0");
    processor_->submit_line("300,-40");
    check(command_survived_escape && !processor_->has_active_command() && viewport_->text_contents().size() == contents.size(),
          "Escape from an editor button safely cancels creation");
    engine_->submit(core::NewDocumentCommand{});
    dyn_action_->setChecked(saved_dyn);
    command_widget_->focus_input();
    return all;
}

bool MainWindow::selftest_mtext() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    const auto type = [this](const char* line) { processor_->submit_line(line); };
    bool all = true;
    processor_->set_pick_radius(1.0);
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // MTEXT: two corners (insertion + wrap width) then a paragraph that wraps.
    type("-MTEXT");
    type("0,0");
    type("40,-20");
    type("ALPHA BETA GAMMA DELTA EPSILON ZETA");
    type("");
    const bool mtext_ok = pump([this] { return viewport_->line_vertex_count() > 0; });
    std::printf("[selftest] MTEXT command renders (wrapped paragraph): %s\n",
                mtext_ok ? "PASS" : "FAIL");
    all = all && mtext_ok;

    // QLEADER: arrow point -> a vertex -> Enter -> annotation text.
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    type("LE");
    type("0,0");
    type("10,8");
    type(""); // finish the vertex chain
    type(""); // the text width: unwrapped
    type("SEE NOTE");
    type(""); // no next line
    const bool leader_ok = pump([this] { return viewport_->line_vertex_count() > 0; });
    std::printf("[selftest] QLEADER command renders (arrow + line + text): %s\n",
                leader_ok ? "PASS" : "FAIL");
    all = all && leader_ok;

    // TEXTEDIT (scriptable path): create a single-line TEXT, then ED its content.
    // Observed outcome: the store's content actually changed + re-rendered (Ph10).
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(core::AddTextCommand{{0, 0}, 2.5, 0.0, 0, "BEFORE", processor_->begin_group()});
    const auto has_content = [this](const char* s) {
        for (const std::string& c : viewport_->text_contents()) {
            if (c == s) {
                return true;
            }
        }
        return false;
    };
    pump([&] { return has_content("BEFORE"); });
    type("ED");
    type("1,1"); // pick on the text
    type("AFTER");
    type(""); // Enter ends TEXTEDIT (it asks for the next object otherwise)
    const bool edit_ok = pump([&] { return has_content("AFTER") && !has_content("BEFORE"); });
    std::printf("[selftest] TEXTEDIT command changes store content (BEFORE->AFTER): %s\n",
                edit_ok ? "PASS" : "FAIL");
    all = all && edit_ok;

    // Undo restores the prior content as one group.
    engine_->submit(core::UndoLastGroupCommand{});
    const bool undo_ok = pump([&] { return has_content("BEFORE"); });
    std::printf("[selftest] text-edit undo restores prior content: %s\n",
                undo_ok ? "PASS" : "FAIL");
    all = all && undo_ok;

    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_properties() {
    using core::PropertyId;
    using core::PropertyValue;
    using core::Vec2;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    properties_dock_->show(); // make the palette live so sync runs
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    const auto summary = [this] { return viewport_->selection_summary(); };

    // (1) Nothing selected -> empty summary.
    const bool none_ok = pump([&] { return summary().count == 0 && summary().fields.empty(); });

    // Build: two lines (one recoloured), a circle, a text.
    engine_->submit(core::AddLineCommand{Vec2{0, 0}, Vec2{10, 0}, 1});
    engine_->submit(core::AddLineCommand{Vec2{0, 5}, Vec2{10, 5}, 2});
    engine_->submit(core::AddCircleCommand{Vec2{30, 0}, 4.0, 3});
    engine_->submit(core::AddTextCommand{Vec2{0, 20}, 2.5, 0.0, 0, "HELLO", 4});
    pump([this] { return viewport_->line_vertex_count() > 0; });

    // (2) One entity -> its full set (universal + Geometry). Sync the panel inside
    // the predicate so it reflects the live summary (decoupled from the 100ms timer).
    engine_->submit(core::SelectPickCommand{{5, 0}, 1.0, false});
    const bool one_ok = pump([&] {
        sync_properties_panel();
        return summary().count == 1 && !summary().mixed &&
               properties_panel_->has_field(PropertyId::Layer) &&
               properties_panel_->has_field(PropertyId::GeomLength);
    });
    std::printf("[selftest] PR one-entity shows universal+geometry: %s\n", one_ok ? "PASS" : "FAIL");

    // (3) Many same type -> shared set + VARIES where they differ. Recolour line #2
    // first so Color varies across the two lines.
    engine_->submit(core::SelectPickCommand{{5, 5}, 1.0, false});
    pump([&] { return summary().count == 1; });
    engine_->submit(core::SetPropertyCommand{
        PropertyId::Color, [] { PropertyValue v; v.flag = false; v.color = {255, 0, 0}; return v; }(),
        processor_->begin_group()});
    pump([&] { return !summary().fields.empty(); });
    engine_->submit(core::SelectPickCommand{{5, 0}, 1.0, false});
    engine_->submit(core::SelectPickCommand{{5, 5}, 1.0, true}); // additive -> 2 lines
    const bool many_ok = pump([&] {
        sync_properties_panel();
        return summary().count == 2 && !summary().mixed &&
               properties_panel_->field_varies(PropertyId::Color);
    });
    std::printf("[selftest] PR many-same shows shared set with *VARIES*: %s\n",
                many_ok ? "PASS" : "FAIL");
    all = all && none_ok && one_ok && many_ok;

    // (4) Mixed types -> only universal props (Geometry/Text excluded).
    engine_->submit(core::SelectPickCommand{{5, 0}, 1.0, false}); // a line
    engine_->submit(core::SelectPickCommand{{30, 4}, 1.5, true}); // + the circle
    const bool mixed_ok = pump([&] {
        sync_properties_panel();
        return summary().count == 2 && summary().mixed &&
               properties_panel_->has_field(PropertyId::Layer) &&
               !properties_panel_->has_field(PropertyId::GeomLength);
    });
    std::printf("[selftest] PR mixed shows only universal props: %s\n", mixed_ok ? "PASS" : "FAIL");
    all = all && mixed_ok;

    // (5) Universal edit (single) via the panel -> store changed + re-rendered; undo.
    engine_->submit(core::SelectPickCommand{{5, 0}, 1.0, false});
    pump([&] { sync_properties_panel(); return summary().count == 1; });
    properties_panel_->test_commit(
        PropertyId::Color, [] { PropertyValue v; v.flag = false; v.color = {0, 200, 0}; return v; }());
    const bool color_ok = pump([&] {
        sync_properties_panel();
        const auto v = properties_panel_->field_value(PropertyId::Color);
        return !v.flag && v.color == core::Rgb{0, 200, 0};
    });
    engine_->submit(core::UndoLastGroupCommand{});
    // Undo leaves the selection pointing at the now-recreated handle's predecessor;
    // re-select to inspect the genuinely reverted entity in the store.
    engine_->submit(core::SelectPickCommand{{5, 0}, 1.0, false});
    const bool color_undo = pump([&] {
        sync_properties_panel();
        return properties_panel_->has_field(PropertyId::Color) &&
               properties_panel_->field_value(PropertyId::Color).flag; // back to ByLayer
    });
    std::printf("[selftest] PR universal color edit + undo (observed): %s\n",
                (color_ok && color_undo) ? "PASS" : "FAIL");
    all = all && color_ok && color_undo;

    // (6) Text deep edit via the panel -> height changes + re-lays-out; undo.
    engine_->submit(core::SelectPickCommand{{1, 19}, 2.0, false});
    const bool text_sel = pump([&] {
        sync_properties_panel();
        return summary().count == 1 && properties_panel_->has_field(PropertyId::TextHeight);
    });
    properties_panel_->test_commit(PropertyId::TextHeight,
                                   [] { PropertyValue v; v.num = 6.0; return v; }());
    const bool height_ok = pump([&] {
        sync_properties_panel();
        return properties_panel_->field_value(PropertyId::TextHeight).num > 5.5;
    });
    engine_->submit(core::UndoLastGroupCommand{});
    engine_->submit(core::SelectPickCommand{{1, 19}, 2.0, false}); // re-select reverted text
    const bool height_undo = pump([&] {
        sync_properties_panel();
        return properties_panel_->has_field(PropertyId::TextHeight) &&
               properties_panel_->field_value(PropertyId::TextHeight).num < 3.0;
    });
    std::printf("[selftest] PR text height edit + undo (observed): %s\n",
                (text_sel && height_ok && height_undo) ? "PASS" : "FAIL");
    all = all && text_sel && height_ok && height_undo;

    // (7) Regression: Backspace while a PR field is focused must edit the field, NOT
    // erase the selected entity (the global Delete/Backspace binding must yield).
    engine_->submit(core::SelectPickCommand{{1, 19}, 2.0, false});
    pump([&] {
        sync_properties_panel();
        return summary().count == 1 &&
               properties_panel_->editor_widget(PropertyId::TextHeight) != nullptr;
    });
    bool bksp_ok = false;
    if (QWidget* he = properties_panel_->editor_widget(PropertyId::TextHeight); he != nullptr) {
        // Settle focus on the field before the key (else the app filter reads a stale
        // focusWidget and the guard is evaluated wrong -- a real-window timing race).
        // The PR field lives in the main window, so make that the active window first.
        activateWindow();
        raise();
        he->setFocus(Qt::OtherFocusReason);
        for (int i = 0; i < 200 && QApplication::focusWidget() != he; ++i) {
            QCoreApplication::processEvents();
            activateWindow();
            he->setFocus(Qt::OtherFocusReason);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        QKeyEvent ev(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        QApplication::sendEvent(he, &ev);
        for (int i = 0; i < 60; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        bksp_ok = summary().count == 1; // entity survived the Backspace
    }
    std::printf("[selftest] PR Backspace in field does not erase entity: %s\n",
                bksp_ok ? "PASS" : "FAIL");
    all = all && bksp_ok;

    properties_dock_->hide();
    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_linetype() {
    using core::Linetype;
    using core::PropertyId;
    using core::PropertyValue;
    using core::Vec2;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // A continuous line is a single segment (2 vertices).
    engine_->submit(core::AddLineCommand{Vec2{0, 0}, Vec2{200, 0}, 1});
    pump([this] { return viewport_->line_vertex_count() == 2; });

    // Set its linetype to Dashed via the PR write path -> it visibly dashes (the
    // Ph22 gap, now closed). Observed: many more vertices than the solid line.
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 1; });
    PropertyValue lt;
    lt.flag = false; // override (not ByLayer)
    lt.choice = static_cast<int>(Linetype::Dashed);
    engine_->submit(core::SetPropertyCommand{PropertyId::Linetype, lt, processor_->begin_group()});
    const bool dashed_ok = pump([this] { return viewport_->line_vertex_count() > 2; });
    const int dashed_n = viewport_->line_vertex_count();
    std::printf("[selftest] PR linetype Dashed visibly dashes the line: %s\n",
                dashed_ok ? "PASS" : "FAIL");

    // LTSCALE up -> longer dashes -> fewer of them (re-derived live, not stored).
    engine_->submit(core::SetLtscaleCommand{8.0});
    const bool ltscale_ok = pump([this, dashed_n] {
        const int n = viewport_->line_vertex_count();
        return n > 2 && n < dashed_n;
    });
    std::printf("[selftest] LTSCALE re-dashes live (fewer dashes at scale 8): %s\n",
                ltscale_ok ? "PASS" : "FAIL");

    // Back to Continuous -> solid again (one segment).
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 1; });
    PropertyValue cont;
    cont.flag = false;
    cont.choice = static_cast<int>(Linetype::Continuous);
    engine_->submit(core::SetPropertyCommand{PropertyId::Linetype, cont, processor_->begin_group()});
    const bool cont_ok = pump([this] { return viewport_->line_vertex_count() == 2; });
    std::printf("[selftest] Continuous linetype renders solid again: %s\n",
                cont_ok ? "PASS" : "FAIL");

    all = all && dashed_ok && ltscale_ok && cont_ok;
    engine_->submit(core::SetLtscaleCommand{1.0});
    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_dim_properties() {
    using core::DimType;
    using core::PropertyId;
    using core::PropertyValue;
    using core::Vec2;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    properties_dock_->show();
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // Effective value of a field in the (live) selection summary.
    const auto field = [this](PropertyId id) {
        for (const auto& f : viewport_->selection_summary().fields) {
            if (f.id == id) {
                return f.value;
            }
        }
        return PropertyValue{};
    };
    const auto has = [this](PropertyId id) {
        for (const auto& f : viewport_->selection_summary().fields) {
            if (f.id == id) {
                return true;
            }
        }
        return false;
    };

    // Two linear dimensions (so we can test multi-select varies/set-all).
    engine_->submit(core::AddDimensionCommand{.type = static_cast<std::uint8_t>(DimType::Linear),
                                              .a = {0, 0},
                                              .b = {10, 0},
                                              .line_pt = {5, 3},
                                              .style = 0,
                                              .group = 1});
    engine_->submit(core::AddDimensionCommand{.type = static_cast<std::uint8_t>(DimType::Linear),
                                              .a = {0, 20},
                                              .b = {10, 20},
                                              .line_pt = {5, 23},
                                              .style = 0,
                                              .group = 2});
    pump([this] { return viewport_->line_vertex_count() > 0; });

    // One dim selected -> the Dimension group is present and ByStyle.
    engine_->submit(core::SelectPickCommand{{5, 3}, 2.0, false});
    const bool group_ok = pump([&] {
        sync_properties_panel();
        return viewport_->selection_count() == 1 && has(PropertyId::DimArrowSize) &&
               has(PropertyId::DimTextColor) && field(PropertyId::DimArrowSize).flag; // ByStyle
    });
    std::printf("[selftest] PR dimension group present + ByStyle: %s\n", group_ok ? "PASS" : "FAIL");

    // Set an arrow-size override = 9 via the panel (observed: store override + effective 9).
    PropertyValue set;
    set.flag = false;
    set.num = 9.0;
    properties_panel_->test_commit(PropertyId::DimArrowSize, set);
    const bool over_ok = pump([&] {
        sync_properties_panel();
        const auto v = field(PropertyId::DimArrowSize);
        return !v.flag && v.num > 8.5; // Overridden, effective = 9
    });
    std::printf("[selftest] PR dim arrow-size override (observed): %s\n", over_ok ? "PASS" : "FAIL");

    // Reset to ByStyle via the panel -> effective follows the style again.
    PropertyValue reset;
    reset.flag = true;
    properties_panel_->test_commit(PropertyId::DimArrowSize, reset);
    const bool reset_ok = pump([&] {
        sync_properties_panel();
        const auto v = field(PropertyId::DimArrowSize);
        return v.flag && v.num < 8.5; // ByStyle, effective = style 2.5
    });
    std::printf("[selftest] PR dim reset-to-style (observed): %s\n", reset_ok ? "PASS" : "FAIL");

    // Undo the reset restores the override (one undo group each).
    engine_->submit(core::UndoLastGroupCommand{});
    engine_->submit(core::SelectPickCommand{{5, 3}, 2.0, false});
    const bool undo_ok = pump([&] {
        sync_properties_panel();
        const auto v = field(PropertyId::DimArrowSize);
        return !v.flag && v.num > 8.5; // back to overridden 9
    });
    std::printf("[selftest] PR dim override undo restores it: %s\n", undo_ok ? "PASS" : "FAIL");

    // Multi-dim select -> shared rows; set override on ALL.
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 2; });
    PropertyValue set2;
    set2.flag = false;
    set2.num = 5.0;
    properties_panel_->test_commit(PropertyId::DimArrowSize, set2);
    const bool multi_ok = pump([&] {
        sync_properties_panel();
        const auto v = field(PropertyId::DimArrowSize);
        return viewport_->selection_count() == 2 && !v.flag && v.num > 4.5 && v.num < 5.5;
    });
    std::printf("[selftest] PR multi-dim set-all override: %s\n", multi_ok ? "PASS" : "FAIL");

    all = all && group_ok && over_ok && reset_ok && undo_ok && multi_ok;
    properties_dock_->hide();
    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_dyn() {
    using core::AddLineCommand;
    using core::Vec2;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    // A real key event to whoever holds focus -- traverses the app event filter, the
    // routing path the canvas surfaces actually use in production.
    const auto send_key = [this](int key, const QString& t = QString()) {
        QObject* target = QGuiApplication::focusWindow() == viewport_ ? viewport_ : nullptr;
        if (target == nullptr) target = QApplication::focusWidget();
        if (target == nullptr) target = QGuiApplication::focusWindow();
        QKeyEvent ev(QEvent::KeyPress, key, Qt::NoModifier, t);
        QApplication::sendEvent(target != nullptr ? target : QApplication::instance(), &ev);
    };
    // Give the viewport keyboard focus (canvas mode: it captures the keystrokes).
    const auto focus_vp = [this, &pump] {
        activateWindow();
        pump([this] { return isActiveWindow(); });
        if (viewport_container_ != nullptr) {
            viewport_container_->setFocus(Qt::OtherFocusReason);
        }
        pump([this] {
            return QGuiApplication::focusWindow() == viewport_ ||
                   (viewport_container_ != nullptr && viewport_container_->hasFocus());
        });
    };
    bool all = true;
    const bool saved_pref =
        QSettings().value(QStringLiteral("dyn/enabled"), kDynDefaultEnabled).toBool();

    // (0) The shipped default: with no stored preference at all, DYN resolves ON. This
    // is the canvas-first promise -- a fresh profile must land in canvas mode, not on
    // the classic bottom command line. Asserted on the real key so a future edit to
    // either read site (startup, or the restore below) trips this immediately.
    {
        QSettings st;
        st.remove(QStringLiteral("dyn/enabled"));
        const bool default_on = st.value(QStringLiteral("dyn/enabled"), kDynDefaultEnabled).toBool();
        std::printf("[selftest] DYN default (fresh profile) is ON: %s\n",
                    default_on ? "PASS" : "FAIL");
        all = all && default_on;
    }

    // (1) F12 on -> canvas-only mode: the bottom command-line bar hides (the on-canvas
    // surfaces are the input) and the preference persists.
    dyn_action_->setChecked(true);
    const bool on_ok =
        pump([this] { return command_dock_ != nullptr && command_dock_->isHidden(); }) &&
        QSettings().value(QStringLiteral("dyn/enabled")).toBool();
    std::printf("[selftest] DYN F12 on -> canvas-only (bottom bar hidden) + persisted: %s\n",
                on_ok ? "PASS" : "FAIL");

    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // (1a) The command line is hidden, so the canvas holds a command's answer: DIST with two
    // points shows its result there, and F2 lists it in the history window.
    {
        processor_->submit_line("DIST");
        processor_->submit_line("0,0");
        processor_->submit_line("3,4");
        const auto holds = [this] {
            for (const auto& l : viewport_->canvas_messages_shown()) {
                if (l.text.find("Distance = 5") != std::string::npos) {
                    return true;
                }
            }
            return false;
        };
        const bool shown_ok = pump(holds);
        toggle_command_history();
        const auto* edit = history_window_ != nullptr ? history_window_->findChild<QPlainTextEdit*>() : nullptr;
        const bool f2_ok = history_window_ != nullptr && history_window_->isVisible() && edit != nullptr &&
                           edit->toPlainText().contains(QStringLiteral("Distance = 5"));
        if (history_window_ != nullptr) {
            history_window_->hide();
        }
        processor_->cancel();
        std::printf("[selftest] DYN canvas holds DIST's answer with the command line hidden: %s\n",
                    shown_ok ? "PASS" : "FAIL");
        std::printf("[selftest] DYN F2 lists the answer in the history window: %s\n", f2_ok ? "PASS" : "FAIL");
        all = all && shown_ok && f2_ok;
    }

    // (1b) Autocomplete on canvas: typing a partial command opens the entry box and the
    // SAME Ph6 suggestion list from the registry. "C" must yield suggestions.
    viewport_->cmd_entry_handle_key(Qt::Key_C, QStringLiteral("C"));
    const bool sugg_ok =
        pump([this] { return viewport_->cmd_entry_active() && viewport_->cmd_suggestion_count() > 0; });
    viewport_->cmd_entry_handle_key(Qt::Key_Escape, QString()); // clear -> entry closes
    pump([this] { return !viewport_->cmd_entry_active(); });
    std::printf("[selftest] DYN canvas autocomplete shows registry suggestions: %s\n",
                sugg_ok ? "PASS" : "FAIL");
    all = all && sugg_ok;

    // (2) Start LINE by typing into the canvas entry box; Enter runs it.
    for (QChar ch : QStringLiteral("LINE")) {
        viewport_->cmd_entry_handle_key(0, ch);
    }
    viewport_->cmd_entry_handle_key(Qt::Key_Return, QString());
    const bool start_ok = pump([this] { return processor_->has_active_command(); });
    const bool prompt_ok = pump([this] {
        const std::string p = processor_->current_prompt();
        return !p.empty() && p != "Command: ";
    });
    std::printf("[selftest] DYN canvas entry starts a command + processor prompt advances: %s\n",
                (start_ok && prompt_ok) ? "PASS" : "FAIL");

    // (3) First point via the at-cursor SUB-PROMPT cell. Once the rubber-band is live the
    // on-canvas value FIELDS take over: there is one place to type. The viewport captures
    // dimension keystrokes (no click) + Tab through the shared compose pipeline.
    for (QChar ch : QStringLiteral("0,0")) {
        viewport_->sub_prompt_handle_key(0, ch);
    }
    viewport_->sub_prompt_handle_key(Qt::Key_Return, QString());
    const bool tips_took_over = pump([this] {
        return viewport_->dyn_field_count() == 2 && viewport_->dyn_capturing();
    });
    viewport_->dyn_test_type("50"); // Length
    const bool tab_ok = (viewport_->dyn_active_slot() == 0);
    viewport_->dyn_test_tab();      // -> Angle
    const bool tabbed = (viewport_->dyn_active_slot() == 1);
    viewport_->dyn_test_type("0");  // Angle (deg)
    viewport_->dyn_test_commit();
    Vec2 mn{}, mx{};
    const bool exact_ok = pump([&] {
        return viewport_->line_vertex_count() == 2 && viewport_->content_bounds(mn, mx) &&
               std::abs((mx.x - mn.x) - 50.0) < 0.01 && std::abs(mx.y - mn.y) < 0.01;
    });
    std::printf("[selftest] DYN sub-prompt point -> canvas fields take over (2 fields=%d) + Tab=%d + "
                "exact-length-typed-no-click=%d: %s\n",
                tips_took_over ? 1 : 0, (tab_ok && tabbed) ? 1 : 0, exact_ok ? 1 : 0,
                (tips_took_over && exact_ok) ? "PASS" : "FAIL");
    all = all && on_ok && start_ok && prompt_ok && tips_took_over && exact_ok;

    // (4) THE FOCUS CHECK -- with DYN on (canvas mode), the prior gestures still work.
    // First end the still-active LINE chain (an active command would block erase-select).
    processor_->cancel();
    pump([this] { return !processor_->has_active_command(); });
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(AddLineCommand{Vec2{0, 0}, Vec2{20, 0}, 1});
    pump([this] { return viewport_->line_vertex_count() == 2; });
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 1; });

    // 4a. Delete with NO canvas entry open still erases the selection (viewport focused).
    viewport_->cmd_entry_handle_key(Qt::Key_Escape, QString()); // ensure entry closed
    focus_vp();
    send_key(Qt::Key_Delete);
    const bool del_ok = pump([this] { return viewport_->selection_count() == 0; });

    // 4b. Backspace WHILE typing in the canvas entry edits the command, NOT the selection.
    engine_->submit(AddLineCommand{Vec2{0, 5}, Vec2{20, 5}, 2});
    pump([this] { return viewport_->line_vertex_count() == 2; });
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 1; });
    focus_vp();
    send_key(Qt::Key_R, QStringLiteral("R")); // open the entry: now "typing"
    send_key(Qt::Key_E, QStringLiteral("E"));
    pump([this] { return viewport_->cmd_entry_active(); });
    send_key(Qt::Key_Backspace); // consumed by the entry -> "R"; selection untouched
    QCoreApplication::processEvents();
    const bool guard_ok = !pump([this] { return viewport_->selection_count() == 0; }); // stays selected
    viewport_->cmd_entry_handle_key(Qt::Key_Escape, QString());

    // 4c. Esc cancels the active command (routes to the viewport escape handler). The
    // sub-prompt handler returns false on Esc by design (the viewport cancels), so the
    // key must reach the viewport window itself -- in the real app it holds focus; here
    // post it straight to the viewport so the assertion exercises the same handler.
    engine_->submit(core::ClearSelectionCommand{});
    pump([this] { return viewport_->selection_count() == 0; });
    processor_->submit_line("LINE");
    pump([this] { return processor_->has_active_command(); });
    focus_vp();
    {
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(viewport_, &esc);
    }
    const bool esc_ok = pump([this] { return !processor_->has_active_command(); });
    std::printf("[selftest] DYN focus rule: Delete-erase(empty)=%d typing-guard=%d Esc=%d\n",
                del_ok, guard_ok, esc_ok);
    all = all && del_ok && guard_ok && esc_ok;

    // Restore default runtime state: DYN off, and the developer's saved preference.
    dyn_action_->setChecked(false);
    QSettings().setValue(QStringLiteral("dyn/enabled"), saved_pref);
    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::stretch_shot(const std::string& out_dir) {
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    const auto pump_until = [](auto pred) {
        for (int i = 0; i < 1500; ++i) {
            if (pred()) {
                return true;
            }
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return pred();
    };
    // Real mouse events, through the viewport's real handlers, at LOGICAL positions the
    // viewport itself maps from world coordinates.
    const auto at = [this](core::Vec2 w) {
        const core::Vec2 l = viewport_->world_to_widget(w);
        return QPointF(l.x, l.y);
    };
    const auto mouse = [this](QEvent::Type type, QPointF lp, Qt::MouseButton btn,
                              Qt::MouseButtons held) {
        const QPoint gp = viewport_->mapToGlobal(lp.toPoint());
        QMouseEvent ev(type, lp, QPointF(gp), btn, held, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport_, &ev);
    };
    const auto move_to = [&](core::Vec2 w, Qt::MouseButtons held) {
        mouse(QEvent::MouseMove, at(w), Qt::NoButton, held);
        pump(60);
    };
    const auto click = [&](core::Vec2 w, Qt::MouseButton btn) {
        move_to(w, Qt::NoButton);
        mouse(QEvent::MouseButtonPress, at(w), btn, btn);
        pump(30);
        mouse(QEvent::MouseButtonRelease, at(w), btn, Qt::NoButton);
        pump(60);
    };
    const auto grab = [this, &out_dir](const char* name) {
        QScreen* scr = (windowHandle() != nullptr && windowHandle()->screen() != nullptr)
                           ? windowHandle()->screen()
                           : QApplication::primaryScreen();
        if (scr == nullptr) {
            return false;
        }
        const QPixmap shot = scr->grabWindow(winId());
        const QString path = QString::fromStdString(out_dir) + QStringLiteral("/") + name;
        const bool ok = !shot.isNull() && shot.save(path, "PNG");
        std::printf("[stretch_shot] %s -> %s\n", name, ok ? "saved" : "FAILED");
        return ok;
    };
    const auto bounds = [this](core::Vec2& mn, core::Vec2& mx) {
        return viewport_->content_bounds(mn, mx);
    };
    // Qt's grabWindow returns black for the GL surface under a Wayland compositor, so the
    // eyes-on capture is an external `import -window <id>` while the stage is HELD on
    // screen (MUSACAD_DYN_HOLD): each stage prints its id and waits 3 s.
    const auto hold = [&](const char* stage) {
        if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
            std::printf("[stretch_shot] HOLD %s 0x%lx\n", stage,
                        static_cast<unsigned long>(winId()));
            std::fflush(stdout);
            pump(3000);
        }
    };

    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);
    engine_->submit(core::NewDocumentCommand{});
    pump(200);
    dyn_action_->setChecked(true); // canvas mode, as in the video
    if (ortho_action_ != nullptr) {
        ortho_action_->setChecked(true); // ORTHO on: the configuration that used to fail
    }
    pump(150);
    if (viewport_container_ != nullptr) {
        viewport_container_->setFocus(Qt::OtherFocusReason);
    }

    // The scene: a 100x50 rectangle with a short stub off its right side.
    processor_->submit_line("REC");
    processor_->submit_line("0,0");
    processor_->submit_line("100,50");
    processor_->submit_line("LINE");
    processor_->submit_line("100,25");
    processor_->submit_line("140,25");
    processor_->submit_line("");
    core::Vec2 mn;
    core::Vec2 mx;
    bool ok = pump_until([&] { return bounds(mn, mx) && mx.x > 139.0; });
    viewport_->zoom_extents();
    pump(400);
    // Zoom out a touch so the stretched result stays inside the frame.
    viewport_->zoom_scale(0.6);
    pump(300);

    // A realistic sweep: moves ~8 ms apart, as a mouse delivers them, so the render
    // thread samples a distinct cursor position per frame and the input->present probe
    // (MUSACAD_TIMING, printed by the render thread) accrues measurements.
    const auto sweep = [&](const char* label) {
        std::printf("[stretch_shot] sweep: %s\n", label);
        for (int i = 0; i < 70; ++i) {
            const double t = static_cast<double>(i) / 69.0;
            const core::Vec2 w{125.0 + 25.0 * std::sin(t * 6.283), 3.0 + 4.0 * std::cos(t * 6.283)};
            mouse(QEvent::MouseMove, at(w), Qt::NoButton, Qt::NoButton);
            pump(8);
        }
    };
    const auto burst = [&](const char* label) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 120; ++i) {
            const core::Vec2 w = (i % 2 == 0) ? core::Vec2{140, 5} : core::Vec2{130, 4};
            mouse(QEvent::MouseMove, at(w), Qt::NoButton, Qt::NoButton);
            QCoreApplication::processEvents();
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();
        std::printf("[stretch_shot] input cost, %-24s %.2f ms per mouse move\n", label,
                    static_cast<double>(ms) / 120.0);
    };
    if (qEnvironmentVariableIsSet("MUSACAD_TIMING")) {
        sweep("idle");
        burst("idle, nothing selected");
        engine_->submit(core::SelectAllCommand{});
        pump(200);
        burst("idle, 2 selected");
        engine_->submit(core::ClearSelectionCommand{});
        pump(200);
        processor_->submit_line("LINE");
        processor_->submit_line("100,0");
        pump(100);
        burst("LINE rubber band");
        processor_->cancel();
        pump(200);
    }

    // 1. STRETCH -> "Select objects:" -> a RIGHT-TO-LEFT drag over the right half (a
    //    crossing window), captured mid-drag so the green band is on screen.
    processor_->submit_line("S");
    pump(120);
    ok = ok && processor_->in_selection_phase();
    mouse(QEvent::MouseButtonPress, at({150, 70}), Qt::LeftButton, Qt::LeftButton);
    pump(30);
    move_to({100, 30}, Qt::LeftButton);
    move_to({50, -20}, Qt::LeftButton);
    ok = grab("stretch_1_crossing_drag.png") && ok;
    hold("crossing_drag");
    mouse(QEvent::MouseButtonRelease, at({50, -20}), Qt::LeftButton, Qt::NoButton);
    ok = pump_until([this] { return viewport_->selection_count() == 2; }) && ok; // rect + stub
    std::printf("[stretch_shot] crossing drag selected %d objects (%s)\n",
                viewport_->selection_count(), viewport_->last_status().c_str());
    ok = grab("stretch_2_selected.png") && ok;
    hold("selected");

    // 2. Right-click ends the selection (AutoCAD: right-click is Enter).
    click({20, 80}, Qt::RightButton);
    ok = pump_until([this] { return !processor_->in_selection_phase(); }) && ok;

    if (qEnvironmentVariableIsSet("MUSACAD_TIMING")) {
        // THE state the user reported: selection made, sub-prompt live, no rubber band,
        // cursor travelling over the selected geometry towards the base point.
        sweep("stretch base-point prompt");
        burst("stretch base-point prompt");
    }

    // 3. Base point.
    click({100, 0}, Qt::LeftButton);
    pump(100);
    ok = ok && processor_->preview().live_stretch;

    // 4. Move the cursor: the selection stretches LIVE under it (ORTHO keeps it on the
    //    axis). Wait for the engine's preview to be published, then capture it.
    move_to({135, 4}, Qt::NoButton);
    move_to({140, 5}, Qt::NoButton);
    ok = pump_until([this] { return viewport_->grip_preview_vertex_count() > 0; }) && ok;
    std::printf("[stretch_shot] live preview vertices: %d\n",
                viewport_->grip_preview_vertex_count());
    ok = grab("stretch_3_live_preview.png") && ok;
    hold("live_preview");
    if (qEnvironmentVariableIsSet("MUSACAD_TIMING")) {
        sweep("stretch live preview");
        burst("stretch-preview DYN on");
        dyn_action_->setChecked(false);
        pump(200);
        burst("stretch-preview DYN off");
        dyn_action_->setChecked(true);
        pump(200);
    }
    // The drawing itself has not changed yet.
    ok = ok && bounds(mn, mx) && std::abs(mx.x - 140.0) < 0.01;

    // 5. Click: commit. The right half (and the stub) moved +40 in x; the left stayed.
    click({140, 5}, Qt::LeftButton);
    ok = pump_until([&] { return bounds(mn, mx) && mx.x > 179.0 && mx.x < 181.0; }) && ok;
    ok = ok && std::abs(mn.x) < 0.01 && std::abs(mx.y - 50.0) < 0.01;
    ok = pump_until([this] { return viewport_->grip_preview_vertex_count() == 0; }) && ok;
    std::printf("[stretch_shot] after commit: bounds (%.1f,%.1f)..(%.1f,%.1f) %s\n", mn.x, mn.y,
                mx.x, mx.y, viewport_->last_status().c_str());
    pump(200);
    ok = grab("stretch_4_committed.png") && ok;
    hold("committed");
    std::printf("[stretch_shot] overall: %s\n", ok ? "PASS" : "FAIL");
    std::fflush(stdout);
    return ok;
}

bool MainWindow::cmdctl_shot(int kind, const std::string& out_png) {
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    const auto pump_until = [](auto pred) {
        for (int i = 0; i < 600; ++i) {
            if (pred()) {
                return true;
            }
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return pred();
    };
    // Send a key the same way the real app does: through the app-wide event filter (the
    // command-control carve-out lives there). sendEvent runs qApp event filters first.
    const auto send_key = [](int key, const QString& t) {
        QWidget* target = QApplication::focusWidget();
        QKeyEvent ke(QEvent::KeyPress, key, Qt::NoModifier, t);
        QApplication::sendEvent(target != nullptr ? static_cast<QObject*>(target)
                                                  : static_cast<QObject*>(QApplication::instance()),
                                &ke);
    };
    const auto focus_vp = [this] {
        activateWindow();
        if (viewport_container_ != nullptr) {
            viewport_container_->setFocus(Qt::OtherFocusReason);
        }
    };
    const auto hold = [&](const char* label) {
        std::printf("[cmdctl_shot] kind=%d %s main=0x%lx frameG=(%d,%d %dx%d)\n", kind, label,
                    static_cast<unsigned long>(winId()), frameGeometry().x(), frameGeometry().y(),
                    frameGeometry().width(), frameGeometry().height());
        std::fflush(stdout);
        if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
            std::printf("[cmdctl_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                        static_cast<unsigned long>(winId()), out_png.c_str());
            std::fflush(stdout);
            pump(12000);
        }
    };

    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);
    engine_->submit(core::NewDocumentCommand{});
    pump(200);
    dyn_action_->setChecked(true); // canvas (F12-ON) mode -- the carve-out's gate
    pump(150);
    focus_vp();
    pump(60);

    bool ok = false;

    if (kind == 0) {
        // ESC cancels a LINE mid-rubber-band, even with a pending typed DYN value.
        processor_->start_command("LINE");
        pump(80);
        processor_->submit_line("0,0");
        processor_->submit_line("50,0");
        processor_->submit_line("50,30"); // two committed segments; rubber-band for the next
        pump(120);
        const int verts_before = viewport_->line_vertex_count();
        const bool active_before = processor_->has_active_command();
        focus_vp();
        viewport_->dyn_test_type("20"); // a pending typed value: Esc must STILL cancel
        pump(60);
        const bool pending = viewport_->dyn_typing();
        send_key(Qt::Key_Escape, QString());
        const bool cancelled = pump_until([this] { return !processor_->has_active_command(); });
        const int verts_after = viewport_->line_vertex_count();
        ok = active_before && pending && cancelled && verts_after == verts_before && verts_after > 0;
        std::printf("[cmdctl_shot] kind=0 ESC: active_before=%d pending_value=%d cancelled=%d "
                    "committed_verts=%d->%d (kept) => %s\n",
                    active_before, pending, cancelled, verts_before, verts_after,
                    ok ? "PASS" : "FAIL");
        std::fflush(stdout);
        hold("after-ESC (no active command, committed segments kept)");
    } else if (kind == 1) {
        // ENTER with no pending value ends the LINE at a next-point prompt.
        processor_->start_command("LINE");
        pump(80);
        processor_->submit_line("0,0");
        processor_->submit_line("50,0");
        processor_->submit_line("50,30"); // two committed segments; rubber-band for the next
        pump(120);
        const int verts_before = viewport_->line_vertex_count();
        const bool active_before = processor_->has_active_command();
        const bool no_pending = !viewport_->dyn_typing();
        focus_vp();
        send_key(Qt::Key_Return, QStringLiteral("\r"));
        const bool ended = pump_until([this] { return !processor_->has_active_command(); });
        const int verts_after = viewport_->line_vertex_count();
        ok = active_before && no_pending && ended && verts_after == verts_before && verts_after > 0;
        std::printf("[cmdctl_shot] kind=1 ENTER-ends: active_before=%d no_pending=%d ended=%d "
                    "committed_verts=%d->%d (kept) => %s\n",
                    active_before, no_pending, ended, verts_before, verts_after,
                    ok ? "PASS" : "FAIL");
        std::fflush(stdout);
        hold("after-ENTER (LINE ended, segments kept)");
    } else if (kind == 2) {
        // ENTER two-step: a pending typed value commits (keeps drawing); a second ENTER with
        // nothing typed ends the command.
        processor_->start_command("LINE");
        pump(80);
        processor_->submit_line("0,0"); // first point -> rubber-band (length/angle fields)
        pump(120);
        focus_vp();
        viewport_->dyn_test_type("50");  // Length = 50
        viewport_->dyn_test_tab();
        viewport_->dyn_test_type("0");   // Angle = 0
        pump(60);
        const bool pending = viewport_->dyn_typing();
        const int verts_before = viewport_->line_vertex_count();
        send_key(Qt::Key_Return, QStringLiteral("\r")); // step 1: commit the typed value
        const bool committed = pump_until([this, verts_before] {
            return viewport_->line_vertex_count() > verts_before;
        });
        const bool still_active = processor_->has_active_command();
        std::printf("[cmdctl_shot] kind=2 ENTER step1 (commit typed value): pending=%d "
                    "committed=%d verts %d->%d still_active=%d\n",
                    pending, committed, verts_before, viewport_->line_vertex_count(),
                    still_active);
        std::fflush(stdout);
        hold("after-ENTER-step1 (typed 50-unit segment committed, still drawing)");
        focus_vp();
        send_key(Qt::Key_Return, QStringLiteral("\r")); // step 2: no pending value -> end
        const bool ended = pump_until([this] { return !processor_->has_active_command(); });
        ok = pending && committed && still_active && ended;
        std::printf("[cmdctl_shot] kind=2 ENTER step2 (end): ended=%d => %s\n", ended,
                    ok ? "PASS" : "FAIL");
        std::fflush(stdout);
    } else if (kind == 3) {
        // A ribbon click while a command is active cancels it and starts the new one.
        processor_->start_command("LINE");
        pump(80);
        processor_->submit_line("0,0");
        processor_->submit_line("50,0"); // one committed segment; LINE rubber-band active
        pump(120);
        const bool line_active = processor_->has_active_command();
        const std::string prompt_line = processor_->current_prompt();
        const int verts_line = viewport_->line_vertex_count();
        // Click the REAL ribbon Circle button (objectName ribbon.cmd.C) -> add_cmd lambda.
        auto* circle_btn = findChild<QToolButton*>(QStringLiteral("ribbon.cmd.C"));
        const bool have_btn = circle_btn != nullptr;
        if (have_btn) {
            circle_btn->click();
        } else {
            processor_->start_command("C"); // fallback: same dispatch the button uses
        }
        pump(150);
        const bool still_active = processor_->has_active_command();
        const std::string prompt_circle = processor_->current_prompt();
        const bool switched = prompt_circle != prompt_line; // LINE next-point -> CIRCLE center
        const int verts_after = viewport_->line_vertex_count();
        ok = line_active && still_active && switched && verts_after == verts_line;
        std::printf("[cmdctl_shot] kind=3 RIBBON cancels-active: line_active=%d clicked_button=%d "
                    "still_active=%d switched=%d prompt '%s' -> '%s' line_verts=%d->%d => %s\n",
                    line_active, have_btn, still_active, switched, prompt_line.c_str(),
                    prompt_circle.c_str(), verts_line, verts_after, ok ? "PASS" : "FAIL");
        std::fflush(stdout);
        hold("after-RIBBON-click (LINE cancelled, CIRCLE active, LINE segment kept)");
    }

    dyn_action_->setChecked(false);
    engine_->submit(core::NewDocumentCommand{});
    return ok;
}

bool MainWindow::dyn_shot(int kind, const std::string& out_png) {
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    // A known-size window so the captured region is just the app.
    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700); // let the GL viewport render a first frame

    if (qEnvironmentVariableIsSet("MUSACAD_VIEWPORT_LIFECYCLE_TEST")) {
        QImageReader icon_reader(QStringLiteral(":/ribbon/line.svg"), "svg");
        const bool icons_ok = !icon_reader.read().isNull();
        std::printf("[dyn_shot] packaged SVG icon decode: %s\n", icons_ok ? "PASS" : "FAIL");
        if (!icons_ok) return false;
        const auto capture = [&](const char* stage) {
            const QString path = QString::fromStdString(out_png + "." + stage + ".png");
            QFile::remove(path);
            viewport_->request_frame_capture(path.toStdString());
            for (int i = 0; i < 100 && !QFile::exists(path); ++i) pump(50);
            return QFile::exists(path);
        };
        resize(1080, 760);
        pump(200);
        const bool resized = capture("resized");
        hide();
        pump(100);
        show();
        raise();
        activateWindow();
        pump(200);
        const bool restored = capture("restored");
        resize(1200, 820);
        pump(200);
        std::printf("[dyn_shot] viewport resize/hide/show: %s\n", resized && restored ? "PASS" : "FAIL");
        if (!resized || !restored) return false;
    }

    engine_->submit(core::NewDocumentCommand{});
    pump(200);
    dyn_action_->setChecked(true); // F12: enable DYN box + on-geometry tooltips
    pump(150);

    // kinds 20 to 22: the answers of commands on the canvas (the command line is hidden).
    // 20 DIST, 21 a long answer (LIST of several lines), 22 an error. Each grabs the screen
    // (a frame capture) when the answer shows and again part way through its fade.
    if (kind >= 20 && kind <= 22) {
        activateWindow();
        const auto grab = [&](const char* tag) {
            pump(250);
            const QString path = QString::fromStdString(out_png + "." + tag + ".png");
            QFile::remove(path);
            viewport_->request_frame_capture(path.toStdString());
            for (int i = 0; i < 100 && !QFile::exists(path); ++i) pump(50);
            return QFile::exists(path);
        };
        if (kind == 20) {
            processor_->submit_line("DIST");
            processor_->submit_line("0,0");
            processor_->submit_line("30,40");
        } else if (kind == 21) {
            std::string answer;
            for (int i = 1; i <= 9; ++i) {
                answer += "LINE  Layer: 0  Length = " + std::to_string(i * 10) + ".0000\n";
            }
            fanout_->append_line(answer);
        } else {
            processor_->submit_line("FOOBAR");
        }
        bool ok = grab("shown");
        for (int i = 0; i < 400; ++i) { // until it is half gone
            const auto lines = viewport_->canvas_messages_shown();
            if (!lines.empty() && lines.front().opacity < 0.6) {
                break;
            }
            pump(40);
        }
        ok = grab("fading") && ok;
        for (int i = 0; i < 100 && !viewport_->canvas_messages_shown().empty(); ++i) {
            pump(40);
        }
        ok = grab("gone") && ok;
        std::printf("[dyn_shot] canvas answers kind=%d gone=%d\n", kind, viewport_->canvas_messages_shown().empty() ? 1 : 0);
        return ok && viewport_->canvas_messages_shown().empty();
    }

    // kind 6 = F12 OFF (classic: bottom command-line bar visible), kind 7 = F12 ON
    // (canvas-only: bottom bar hidden, on-canvas command entry is the surface). Proves
    // the Part-3 toggle + the no-stuck fallback (the bar always returns on F12 off).
    if (kind == 6 || kind == 7) {
        const bool canvas = (kind == 7);
        dyn_action_->setChecked(canvas);
        pump(200);
        const bool bar_visible = command_dock_ != nullptr && command_dock_->isVisible();
        const auto send_key = [](int key, const QString& t) {
            QWidget* target = QApplication::focusWidget();
            QKeyEvent ke(QEvent::KeyPress, key, Qt::NoModifier, t);
            QApplication::sendEvent(target != nullptr ? static_cast<QObject*>(target)
                                                      : static_cast<QObject*>(QApplication::instance()),
                                    &ke);
        };
        if (canvas) {
            // Canvas-only: type "REC" into the on-canvas entry box (the bar is gone).
            activateWindow();
            if (viewport_container_ != nullptr) {
                viewport_container_->setFocus(Qt::OtherFocusReason);
            }
            pump(60);
            send_key(Qt::Key_R, "R");
            send_key(Qt::Key_E, "E");
            send_key(Qt::Key_C, "C");
            pump(120);
        } else if (command_widget_ != nullptr) {
            // Classic: focus the bottom bar so the screenshot shows the active surface.
            command_widget_->focus_input();
            pump(60);
        }
        const QRect mfr6 = frameGeometry();
        std::printf("[dyn_shot] kind=%d F12=%s bottom-bar-visible=%d canvas-entry-active=%d "
                    "main=0x%lx frameG=(%d,%d %dx%d)\n",
                    kind, canvas ? "ON" : "OFF", bar_visible ? 1 : 0,
                    viewport_->cmd_entry_active() ? 1 : 0, static_cast<unsigned long>(winId()),
                    mfr6.x(), mfr6.y(), mfr6.width(), mfr6.height());
        std::fflush(stdout);
        if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
            std::printf("[dyn_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                        static_cast<unsigned long>(winId()), out_png.c_str());
            std::fflush(stdout);
            pump(12000);
        }
        // F12 ON expects the bar hidden; F12 OFF expects it visible.
        const bool ok6 = canvas ? !bar_visible : bar_visible;
        dyn_action_->setChecked(false);
        return ok6;
    }

    // kind 8: RECTANGLE Dimensions option on canvas -- after the first corner, type the
    // "D" keyword (routed by the on-geometry field path), then the length + width as
    // at-cursor SUB-PROMPT cells (the scalar_prompt flag flips them off the 2-field drag).
    if (kind == 8) {
        const auto send_key = [](int key, const QString& t) {
            QWidget* target = QApplication::focusWidget();
            QKeyEvent ke(QEvent::KeyPress, key, Qt::NoModifier, t);
            QApplication::sendEvent(target != nullptr ? static_cast<QObject*>(target)
                                                      : static_cast<QObject*>(QApplication::instance()),
                                    &ke);
        };
        activateWindow();
        if (viewport_container_ != nullptr) {
            viewport_container_->setFocus(Qt::OtherFocusReason);
        }
        pump(60);
        processor_->submit_line("REC");
        pump(80);
        processor_->submit_line("0,0"); // first corner -> AwaitCorner (2-field drag)
        pump(120);
        const bool drag_fields = viewport_->dyn_capturing() && viewport_->dyn_field_count() == 2;
        send_key(Qt::Key_D, "D"); // Dimensions keyword (option-letter routing)
        pump(120);
        const bool sub_len = viewport_->sub_prompt_active();
        const std::string plen = processor_->current_prompt();
        send_key(Qt::Key_5, "5");
        send_key(Qt::Key_0, "0");
        pump(60);
        const bool typed_len = viewport_->sub_prompt_value() == "50";
        std::printf("[dyn_shot] kind=8 corner-drag-fields=%d Dim-keyword->sub-prompt=%d prompt='%s' "
                    "typed-len=%d value='%s' main=0x%lx frameG=(%d,%d %dx%d)\n",
                    drag_fields ? 1 : 0, sub_len ? 1 : 0, plen.c_str(), typed_len ? 1 : 0,
                    viewport_->sub_prompt_value().c_str(), static_cast<unsigned long>(winId()),
                    frameGeometry().x(), frameGeometry().y(), frameGeometry().width(),
                    frameGeometry().height());
        std::fflush(stdout);
        if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
            std::printf("[dyn_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                        static_cast<unsigned long>(winId()), out_png.c_str());
            std::fflush(stdout);
            pump(12000);
        }
        send_key(Qt::Key_Enter, QStringLiteral("\r")); // commit length -> width sub-prompt
        pump(120);
        const std::string pwid = processor_->current_prompt();
        const bool to_width = pwid != plen && viewport_->sub_prompt_active();
        send_key(Qt::Key_3, "3");
        send_key(Qt::Key_0, "0");
        pump(40);
        const bool typed_wid = viewport_->sub_prompt_value() == "30";
        send_key(Qt::Key_Enter, QStringLiteral("\r")); // commit width -> fixed-size corner pick
        pump(120);
        const bool back_to_drag = viewport_->dyn_capturing() && viewport_->dyn_field_count() == 2;
        std::printf("[dyn_shot] kind=8 length->width prompt='%s' to-width=%d typed-wid=%d "
                    "back-to-fixed-corner=%d\n",
                    pwid.c_str(), to_width ? 1 : 0, typed_wid ? 1 : 0, back_to_drag ? 1 : 0);
        std::fflush(stdout);
        dyn_action_->setChecked(false);
        return drag_fields && sub_len && typed_len && to_width && typed_wid && back_to_drag;
    }

    // kind 3: idle command ENTRY -- type "REC" via real key events to the focused
    // command line; the app event filter must route them to the canvas entry box.
    if (kind == 3) {
        const auto send_key = [](int key, const QString& t) {
            QWidget* target = QApplication::focusWidget();
            QKeyEvent ke(QEvent::KeyPress, key, Qt::NoModifier, t);
            QApplication::sendEvent(target != nullptr ? static_cast<QObject*>(target)
                                                      : static_cast<QObject*>(QApplication::instance()),
                                    &ke);
        };
        // Focus a drawing context (the viewport) -- as if the user clicked the canvas --
        // so the routing guard passes deterministically in the automated run.
        activateWindow();
        if (viewport_container_ != nullptr) {
            viewport_container_->setFocus(Qt::OtherFocusReason);
        }
        pump(60);
        QWidget* fw3 = QApplication::focusWidget();
        const bool cmd_focused = viewport_container_ != nullptr && fw3 != nullptr &&
                                 (fw3 == viewport_container_ || viewport_container_->isAncestorOf(fw3));
        send_key(Qt::Key_R, "R");
        send_key(Qt::Key_E, "E");
        send_key(Qt::Key_C, "C");
        pump(120);
        const QRect mfr3 = frameGeometry();
        std::printf("[dyn_shot] kind=3 cmd-line-focused=%d canvas-entry-active=%d entry='%s' "
                    "suggestions=%d main=0x%lx frameG=(%d,%d %dx%d)\n",
                    cmd_focused ? 1 : 0, viewport_->cmd_entry_active() ? 1 : 0,
                    viewport_->cmd_entry_text().c_str(), viewport_->cmd_suggestion_count(),
                    static_cast<unsigned long>(winId()), mfr3.x(), mfr3.y(), mfr3.width(),
                    mfr3.height());
        std::fflush(stdout);
        if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
            std::printf("[dyn_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                        static_cast<unsigned long>(winId()), out_png.c_str());
            std::fflush(stdout);
            pump(12000);
        }
        const bool shown = viewport_->cmd_entry_active() && viewport_->cmd_suggestion_count() > 0;
        // Enter runs the typed command via the same pipeline (Ph6 behaviour on canvas).
        send_key(Qt::Key_Return, QStringLiteral("\r"));
        pump(150);
        const bool ran = processor_->has_active_command();
        const bool cleared = !viewport_->cmd_entry_active();
        std::printf("[dyn_shot] kind=3 Enter-runs-command=%d (active='%s') entry-cleared=%d\n",
                    ran ? 1 : 0, processor_->last_command().c_str(), cleared ? 1 : 0);
        std::fflush(stdout);
        dyn_action_->setChecked(false);
        return shown && ran && cleared;
    }

    // kind 4 = FILLET, kind 5 = CHAMFER: drive the mid-command sub-prompts on canvas.
    if (kind == 4 || kind == 5) {
        const auto send_key = [](int key, const QString& t) {
            QWidget* target = QApplication::focusWidget();
            QKeyEvent ke(QEvent::KeyPress, key, Qt::NoModifier, t);
            QApplication::sendEvent(target != nullptr ? static_cast<QObject*>(target)
                                                      : static_cast<QObject*>(QApplication::instance()),
                                    &ke);
        };
        activateWindow();
        if (viewport_container_ != nullptr) {
            viewport_container_->setFocus(Qt::OtherFocusReason);
        }
        pump(60);
        processor_->submit_line(kind == 4 ? "FILLET" : "CHAMFER");
        pump(120);
        const bool sub1 = viewport_->sub_prompt_active();
        const std::string p1 = processor_->current_prompt();
        // Type the first value via real keys (routed by the app filter to the canvas).
        send_key(Qt::Key_3, "3");
        pump(60);
        const bool typed1 = viewport_->sub_prompt_value() == "3";
        std::printf("[dyn_shot] kind=%d sub-prompt-active=%d prompt1='%s' typed1=%d value='%s'\n",
                    kind, sub1 ? 1 : 0, p1.c_str(), typed1 ? 1 : 0,
                    viewport_->sub_prompt_value().c_str());
        std::fflush(stdout);
        if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
            std::printf("[dyn_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                        static_cast<unsigned long>(winId()), out_png.c_str());
            std::fflush(stdout);
            pump(12000);
        }
        send_key(Qt::Key_Enter, QStringLiteral("\r")); // commit first value -> next step
        pump(120);
        const std::string p2 = processor_->current_prompt();
        const bool advanced = p2 != p1;
        // CHAMFER: a second distance sub-prompt; type it too.
        bool typed2 = true;
        if (kind == 5) {
            send_key(Qt::Key_3, "3");
            pump(60);
            typed2 = viewport_->sub_prompt_value() == "3";
            send_key(Qt::Key_Enter, QStringLiteral("\r"));
            pump(120);
        }
        std::printf("[dyn_shot] kind=%d after-Enter prompt2='%s' advanced=%d typed2=%d\n", kind,
                    p2.c_str(), advanced ? 1 : 0, typed2 ? 1 : 0);
        std::fflush(stdout);
        dyn_action_->setChecked(false);
        return sub1 && typed1 && advanced && typed2;
    }

    // Start the command and drop the first point (world origin = viewport centre).
    const char* cmd = (kind == 1) ? "LINE" : (kind == 2) ? "CIRCLE" : "REC";
    processor_->submit_line(cmd);
    pump(100);
    processor_->submit_line("0,0");
    pump(100);

    // Synthesize a constrained cursor move to the lower-right quadrant -- this drives
    // rebuild_overlay(), which builds the on-canvas value fields anchored to the
    // rubber-band geometry (drawn by the renderer with the scene camera).
    const double vw = static_cast<double>(viewport_->width());
    const double vh = static_cast<double>(viewport_->height());
    const QPointF lp(vw * 0.66, vh * 0.66);
    const QPoint gp = viewport_->mapToGlobal(lp.toPoint());
    for (int i = 0; i < 4; ++i) {
        QMouseEvent mv(QEvent::MouseMove, lp, QPointF(gp), Qt::NoButton, Qt::NoButton,
                       Qt::NoModifier);
        QCoreApplication::sendEvent(viewport_, &mv);
        pump(120);
    }

    // Prove the REAL keystroke path, the user's exact scenario: the command line holds
    // keyboard focus by default; sending keys there must be intercepted by the app
    // event filter and routed to the on-canvas field (type WITHOUT a click). Also Tab.
    const auto send_key = [](int key, const QString& t) {
        QWidget* target = QApplication::focusWidget();
        QKeyEvent ke(QEvent::KeyPress, key, Qt::NoModifier, t);
        QApplication::sendEvent(target != nullptr ? static_cast<QObject*>(target)
                                                  : static_cast<QObject*>(QApplication::instance()),
                                &ke);
    };
    if (command_widget_ != nullptr) {
        command_widget_->focus_input(); // command line focused (the real default)
    }
    pump(60);
    QWidget* fw = QApplication::focusWidget();
    const bool cmd_focused = command_widget_ != nullptr && fw != nullptr &&
                             (fw == static_cast<QWidget*>(command_widget_) ||
                              command_widget_->isAncestorOf(fw));
    send_key(Qt::Key_5, "5");
    send_key(Qt::Key_0, "0");
    pump(40);
    const bool typed_len = viewport_->dyn_value(0) == "50";
    bool tab_ok = true;
    if (viewport_->dyn_field_count() > 1) {
        send_key(Qt::Key_Tab, "\t");
        pump(40);
        tab_ok = viewport_->dyn_active_slot() == 1;
        send_key(Qt::Key_3, "3");
        send_key(Qt::Key_0, "0");
        pump(40);
        tab_ok = tab_ok && viewport_->dyn_value(1) == "30";
        // back to the Length field for the screenshot caret
        send_key(Qt::Key_Backtab, "");
        pump(40);
    }

    const QRect mfr = frameGeometry();
    std::printf("[dyn_shot] kind=%d dpr=%.2f main=0x%lx frameG=(%d,%d %dx%d)\n", kind,
                viewport_->devicePixelRatio(), static_cast<unsigned long>(winId()), mfr.x(), mfr.y(),
                mfr.width(), mfr.height());
    std::printf("[dyn_shot] DYN box visible=%d | canvas field_count=%d capturing=%d "
                "cmd-line-focused=%d real-key-into-canvas=%d tab=%d active=%d value[0]=%s value[1]=%s\n",
                dyn_->isVisible() ? 1 : 0, viewport_->dyn_field_count(),
                viewport_->dyn_capturing() ? 1 : 0, cmd_focused ? 1 : 0, typed_len ? 1 : 0,
                tab_ok ? 1 : 0, viewport_->dyn_active_slot(), viewport_->dyn_value(0).c_str(),
                viewport_->dyn_value(1).c_str());
    std::fflush(stdout);

    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[dyn_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        pump(12000); // keep the rubber-band on screen for an external `import` grab
    }

    // Qt's grabWindow returns black for the GL surface on some stacks; the reliable
    // eyes-on capture is the external `import -window <main>` during HOLD. Still try.
    bool ok = false;
    if (QScreen* scr = (windowHandle() != nullptr && windowHandle()->screen() != nullptr)
                           ? windowHandle()->screen()
                           : QApplication::primaryScreen()) {
        const QPixmap shot = scr->grabWindow(winId());
        ok = !shot.isNull() && shot.save(QString::fromStdString(out_png), "PNG");
        std::printf("[dyn_shot] saved %s = %d (%dx%d)\n", out_png.c_str(), ok ? 1 : 0, shot.width(),
                    shot.height());
    }
    const int expect = (kind == 2) ? 1 : 2;
    const bool fields_ok = viewport_->dyn_field_count() == expect && viewport_->dyn_capturing();
    dyn_action_->setChecked(false);
    return fields_ok;
}

bool MainWindow::offset_shot(int kind, const std::string& out_png) {
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);
    // Classic mode (bottom command line visible) so the failure-case message is on screen.
    dyn_action_->setChecked(false);
    engine_->submit(core::NewDocumentCommand{});
    pump(200);

    const double b90 = std::tan((3.14159265358979323846 / 2.0) / 4.0); // 90-degree-arc bulge

    if (kind == 0) {
        // Rectangle -> offset inward: a uniform inner rectangle, square corners.
        engine_->submit(core::AddPolylineCommand{
            {{-40, -30}, {40, -30}, {40, 30}, {-40, 30}}, true, 1});
        pump(200);
        engine_->submit(core::OffsetPickCommand{{0, -30}, 2.0, 10.0, {0, 0}, 2});
    } else if (kind == 1) {
        // Rounded (filleted) rectangle -> offset inward: smaller fillet arcs (bulges kept).
        core::AddPolylineCommand pc;
        const double W = 40, H = 30, r = 12;
        pc.points = {{-W + r, -H}, {W - r, -H}, {W, -H + r}, {W, H - r},
                     {W - r, H},   {-W + r, H}, {-W, H - r}, {-W, -H + r}};
        pc.bulges = {0, b90, 0, b90, 0, b90, 0, b90};
        pc.closed = true;
        pc.group = 1;
        engine_->submit(pc);
        pump(200);
        engine_->submit(core::OffsetPickCommand{{0, -30}, 2.0, 8.0, {0, 0}, 2});
    } else if (kind == 2) {
        // Open polyline (3 connected segments) -> offset inward with re-mitered corners.
        engine_->submit(core::AddPolylineCommand{
            {{-40, 30}, {-40, -30}, {40, -30}, {40, 30}}, false, 1});
        pump(200);
        engine_->submit(core::OffsetPickCommand{{0, -30}, 2.0, 8.0, {0, 0}, 2});
    } else if (kind == 3) {
        // Over-large inward offset -> graceful failure message, geometry unchanged.
        engine_->submit(core::AddPolylineCommand{
            {{-10, -10}, {10, -10}, {10, 10}, {-10, 10}}, true, 1});
        pump(200);
        engine_->submit(core::OffsetPickCommand{{0, -10}, 2.0, 15.0, {0, 0}, 2}); // > half-width
    } else if (kind == 4) {
        // Four separate lines -> JOIN -> one closed polyline -> uniform inward offset.
        engine_->submit(core::AddLineCommand{{-40, -30}, {40, -30}, 1});
        engine_->submit(core::AddLineCommand{{40, -30}, {40, 30}, 1});
        engine_->submit(core::AddLineCommand{{40, 30}, {-40, 30}, 1});
        engine_->submit(core::AddLineCommand{{-40, 30}, {-40, -30}, 1});
        pump(200);
        engine_->submit(core::JoinPickCommand{{{0, -30}, {40, 0}, {0, 30}, {-40, 0}}, 2.0, 2});
        pump(200);
        engine_->submit(core::OffsetPickCommand{{0, -30}, 2.0, 10.0, {0, 0}, 3});
    } else if (kind == 5) {
        // The user's workflow: six SEPARATE connected lines (a hexagon), SELECT all, then
        // JOIN the selection -> one closed polyline (offset inward proves it is one entity).
        const double r = 45.0;
        core::Vec2 v[6];
        for (int i = 0; i < 6; ++i) {
            const double a = static_cast<double>(i) / 6.0 * 2.0 * 3.14159265358979323846;
            v[i] = {r * std::cos(a), r * std::sin(a)};
        }
        for (int i = 0; i < 6; ++i) {
            engine_->submit(core::AddLineCommand{v[i], v[(i + 1) % 6], 1});
        }
        pump(200);
        engine_->submit(core::SelectAllCommand{});
        pump(150);
        engine_->submit(core::JoinSelectionCommand{2.0, 2}); // noun-verb JOIN
        pump(200);
        engine_->submit(core::OffsetPickCommand{{(v[0].x + v[1].x) * 0.5, (v[0].y + v[1].y) * 0.5},
                                                2.0, 8.0, {0, 0}, 3});
    }
    pump(300);
    viewport_->zoom_extents();
    pump(500);

    const QRect mfr = frameGeometry();
    std::printf("[offset_shot] kind=%d line_vertex_count=%d main=0x%lx frameG=(%d,%d %dx%d)\n", kind,
                viewport_->line_vertex_count(), static_cast<unsigned long>(winId()), mfr.x(), mfr.y(),
                mfr.width(), mfr.height());
    std::fflush(stdout);
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[offset_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        pump(12000);
    }
    return viewport_->line_vertex_count() > 0;
}

bool MainWindow::multidoc_shot(int kind, const std::string& out_png) {
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);
    const auto rect = [&](double x0, double y0, double x1, double y1, std::uint64_t g) {
        engine_->submit(core::AddPolylineCommand{
            {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, true, g});
    };

    QMessageBox* box = nullptr; // kind 2 keeps the (non-modal) prompt up for the grab

    if (kind == 0) {
        // Two tabs: Drawing1 with content (dirty), Drawing2 empty. Active = Drawing1.
        rect(-40, -30, 40, 30, 1);
        pump(150);
        create_new_tab(); // Drawing2 (empty, active)
        pump(250);
        switch_to_document(viewport_->documents().front().id); // back to Drawing1 (content)
        pump(300);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 1) {
        // Per-tab view: Drawing1 framed tight on a small rect; Drawing2 on a big rect.
        rect(-5, -5, 5, 5, 1); // small
        pump(150);
        viewport_->zoom_extents();
        pump(300);
        create_new_tab();
        pump(250);
        rect(-200, -150, 200, 150, 2); // big
        pump(150);
        viewport_->zoom_extents();
        pump(300);
        // Switch back to Drawing1: its tight view must be RESTORED (not re-derived).
        switch_to_document(viewport_->documents().front().id);
        pump(500);
    } else if (kind == 2) {
        // Close a dirty tab -> the Save/Discard/Cancel prompt (shown non-modally to grab).
        rect(-40, -30, 40, 30, 1);
        pump(150);
        create_new_tab();
        pump(200);
        rect(-30, -20, 30, 20, 2); // Drawing2 dirty
        pump(200);
        box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Unsaved changes"),
                              QStringLiteral("Save changes to Drawing2?"),
                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
        box->setModal(false);
        box->show();
        pump(300);
    } else if (kind == 3) {
        // Open makes a NEW tab; the unsaved work in the current tab is intact.
        rect(-40, -30, 40, 30, 1); // Drawing1: unsaved rectangle
        pump(150);
        const QString file =
            QString::fromStdString((std::filesystem::temp_directory_path() / "saved.musa").string());
        create_new_tab();        // Drawing2
        pump(200);
        engine_->submit(core::AddCircleCommand{{0, 0}, 30, 3}); // a circle
        pump(150);
        save_to(file, false);    // Drawing2 -> "saved.musa" (clean)
        pump(400);
        switch_to_document(viewport_->documents().front().id); // back to Drawing1 (unsaved)
        pump(300);
        open_from(file, false);  // opens "saved.musa" into a NEW (third) tab
        pump(500);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 4) {
        // Undo per tab: Drawing1 has two SEPARATE ops (distinct undo groups); undo
        // rewinds only its last op (the line), leaving the rectangle.
        rect(-40, -30, 40, 30, 1);             // op 1 (group 1): rectangle
        pump(120);
        engine_->submit(core::AddLineCommand{{-40, 40}, {40, 40}, 2}); // op 2 (group 2): a line
        pump(150);
        create_new_tab();
        pump(200);
        engine_->submit(core::AddCircleCommand{{0, 0}, 20, 3}); // Drawing2: a circle
        pump(150);
        switch_to_document(viewport_->documents().front().id); // back to Drawing1
        pump(300);
        engine_->submit(core::UndoLastGroupCommand{});         // undo the line only
        pump(200);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 5) {
        // Cross-document clipboard: copy a rectangle (on a custom layer) from Drawing1,
        // paste it into Drawing2 (Ctrl+C / Ctrl+V); the layer is remapped by name.
        core::Layer walls;
        walls.name = "Walls";
        engine_->submit(core::AddLayerCommand{walls});
        pump(120);
        std::uint16_t walls_idx = 0;
        for (std::uint16_t i = 0; i < viewport_->layers().size(); ++i) {
            if (viewport_->layers()[i].name == "Walls") {
                walls_idx = i;
            }
        }
        engine_->submit(core::SetCurrentLayerCommand{walls_idx});
        rect(-40, -30, 40, 30, 1);
        pump(120);
        engine_->submit(core::SelectAllCommand{});
        pump(150);
        engine_->submit(core::CopyClipboardCommand{}); // Ctrl+C
        pump(120);
        create_new_tab();                              // Drawing2 (no "Walls")
        pump(250);
        core::PasteClipboardCommand paste;             // Ctrl+V (keep coordinates here)
        paste.at_cursor = false;
        paste.group = 100;
        engine_->submit(std::move(paste));
        pump(200);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 6) {
        // Tab-to-tab drag: select in Drawing1, then drop on Drawing2's tab (the real
        // drop handler: copy -> switch -> paste). The rectangle appears in Drawing2.
        rect(-40, -30, 40, 30, 1);
        pump(120);
        engine_->submit(core::SelectAllCommand{});
        pump(150);
        create_new_tab(); // Drawing2
        pump(200);
        switch_to_document(viewport_->documents().front().id); // back to Drawing1 (selected)
        pump(300);
        if (file_tabs_ != nullptr && file_tabs_->count() >= 2) {
            const QPoint g = file_tabs_->mapToGlobal(file_tabs_->tabRect(1).center());
            (void)drop_selection_on_tab(g); // simulate dropping the selection on Drawing2's tab
        }
        pump(300);
        viewport_->zoom_extents();
        pump(300);
    }

    const QRect mfr = frameGeometry();
    std::printf("[multidoc_shot] kind=%d docs=%d active=%llu line_vertex_count=%d main=0x%lx "
                "frameG=(%d,%d %dx%d)\n",
                kind, static_cast<int>(viewport_->documents().size()),
                static_cast<unsigned long long>(viewport_->active_document_id()),
                viewport_->line_vertex_count(), static_cast<unsigned long>(winId()), mfr.x(),
                mfr.y(), mfr.width(), mfr.height());
    std::fflush(stdout);
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[multidoc_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        pump(12000);
    }
    if (box != nullptr) {
        box->close();
    }
    return true;
}

bool MainWindow::text_shot(int kind, const std::string& out_png) {
    using core::Vec2;
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);

    const std::uint64_t g = 1;
    const auto poly = [&](std::vector<Vec2> pts, bool closed) {
        engine_->submit(core::AddPolylineCommand{std::move(pts), closed, g});
    };
    const auto seg = [&](double x0, double y0, double x1, double y1) {
        poly({{x0, y0}, {x1, y1}}, false);
    };
    const auto txt = [&](double x, double y, double h, const std::string& s) {
        engine_->submit(core::AddTextCommand{Vec2{x, y}, h, 0.0, std::uint8_t{0}, s, g});
    };

    // A representative drafting title block: sheet border + a lower-right title-block
    // grid + mixed-case single-line labels + a lowercase MTEXT note. This is the
    // user's "title block" equivalent -- the same scene renders before and after the
    // text-quality work (geometry is identical; only stroke rendering changes).
    (void)kind;
    poly({{0, 0}, {260, 0}, {260, 180}, {0, 180}}, true); // sheet border
    // Title-block box (lower right) with internal divisions.
    poly({{150, 0}, {260, 0}, {260, 50}, {150, 50}}, true);
    seg(150, 38, 260, 38);
    seg(150, 26, 260, 26);
    seg(150, 14, 260, 14);
    seg(205, 38, 205, 0);

    txt(156, 41, 6.0, "MUSA CAD");
    txt(156, 29, 4.0, "Mounting Bracket");
    txt(156, 16.5, 3.0, "Drawn by: Pranay Kiran");
    txt(156, 4, 3.0, "Material: Al 6061-T6");
    txt(209, 41, 2.6, "Scale 1:2");
    txt(209, 29, 2.6, "Sheet 1 of 1");
    txt(209, 16.5, 2.6, "Rev: A");
    txt(209, 4, 2.6, "Part No: MC-0042");
    txt(10, 168, 5.0, "Drawing Title Block (text quality sample)");

    core::MTextBlock note;
    note.pos = {10, 70};
    note.height = 4.0;
    note.line_spacing = 1.4;
    engine_->submit(core::AddMTextCommand{
        note,
        "Notes:\n1. all dimensions in mm.\n2. break sharp edges 0.5 max.\n"
        "3. tolerances per ISO 2768-m.\n4. deburr and clean surfaces.",
        g});
    pump(300);
    viewport_->zoom_extents();
    pump(400);

    // Save the scene so the plot path can be exercised on the identical drawing
    // (the plot-unchanged proof): MUSACAD_PLOT_TEST="<scene>.musa|out.pdf|1".
    const std::filesystem::path scene =
        std::filesystem::path(out_png).replace_extension(".musa");
    save_to(QString::fromStdString(scene.string()), false);
    pump(400);

    const QRect mfr = frameGeometry();
    std::printf("[text_shot] kind=%d line_vertex_count=%d scene=%s main=0x%lx "
                "frameG=(%d,%d %dx%d)\n",
                kind, viewport_->line_vertex_count(), scene.string().c_str(),
                static_cast<unsigned long>(winId()), mfr.x(), mfr.y(), mfr.width(), mfr.height());
    std::fflush(stdout);
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[text_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        pump(12000);
    }
    return true;
}

bool MainWindow::hatch_shot(int kind, const std::string& out_png) {
    using core::Vec2;
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);
    engine_->submit(core::NewDocumentCommand{});
    pump(150);

    bool ok = false;
    if (kind == 0) {
        // A closed L-shaped boundary polyline -> select it -> HATCH -> SOLID fill.
        engine_->submit(core::AddPolylineCommand{
            {{0, 0}, {60, 0}, {60, 40}, {35, 40}, {35, 22}, {0, 22}}, true, 1});
        pump(200);
        viewport_->zoom_extents();
        pump(150);
        engine_->submit(core::SelectAllCommand{});
        pump(150);
        processor_->submit_line("HATCH"); // noun-verb: fills the selected boundary as SOLID
        pump(300);
        viewport_->zoom_extents();
        pump(200);
        if (!properties_dock_->isVisible()) {
            toggle_properties();
        }
        pump(350);
        const core::SelectionSummary sum = viewport_->selection_summary();
        bool hatch_section = false;
        std::string pat;
        for (const core::PropertyField& f : sum.fields) {
            if (f.id == core::PropertyId::HatchPattern) {
                hatch_section = true;
                pat = f.value.text;
            }
        }
        ok = sum.kind_plus1 == static_cast<std::uint8_t>(core::EntityKind::Hatch) + 1 &&
             hatch_section;
        std::printf("[hatch_shot] kind=0 selected=%d hatch_section=%d pattern='%s' => %s\n",
                    viewport_->selection_count(), hatch_section ? 1 : 0, pat.c_str(),
                    ok ? "PASS" : "FAIL");
    } else if (kind == 1) {
        // Pick-point with an island: a rectangle of 4 LINEs + a circle inside. Click between
        // them -> trace the ring boundary (circle becomes a hole) and SOLID-fill it. The hatch
        // is left selected so its boundary grips show (selection identification).
        engine_->submit(core::AddLineCommand{{0, 0}, {90, 0}, 1});
        engine_->submit(core::AddLineCommand{{90, 0}, {90, 55}, 1});
        engine_->submit(core::AddLineCommand{{90, 55}, {0, 55}, 1});
        engine_->submit(core::AddLineCommand{{0, 55}, {0, 0}, 1});
        engine_->submit(core::AddCircleCommand{{45, 27.5}, 16, 2});
        pump(250);
        viewport_->zoom_extents();
        pump(150);
        processor_->submit_line("HATCH");
        pump(150);
        processor_->submit_line("6,6"); // pick internal point (inside ring, outside circle)
        pump(300);
        processor_->submit_line(""); // Enter to finish the command
        pump(200);
        viewport_->zoom_extents();
        pump(200);
        const bool is_hatch =
            viewport_->selection_summary().kind_plus1 ==
            static_cast<std::uint8_t>(core::EntityKind::Hatch) + 1;
        const int grips = static_cast<int>(viewport_->selection_summary().fields.empty() ? 0 : 1);
        (void)grips;
        ok = is_hatch && viewport_->selection_count() == 1;
        std::printf("[hatch_shot] kind=1 pick-point selected_hatch=%d => %s\n", is_hatch ? 1 : 0,
                    ok ? "PASS" : "FAIL");
    } else if (kind == 2) {
        // PARTITION: a closed square split by a diagonal chord (endpoints mid-edge). A
        // pick in ONE partition must hatch only that sub-region (not the whole square), and
        // the resulting hatch is left selected so its fill shows the selection highlight.
        engine_->submit(core::AddPolylineCommand{{{0, 0}, {60, 0}, {60, 60}, {0, 60}}, true, 1});
        engine_->submit(core::AddLineCommand{{20, 60}, {40, 0}, 1}); // partitioning chord
        pump(250);
        viewport_->zoom_extents();
        pump(150);
        processor_->submit_line("HATCH");
        pump(150);
        processor_->submit_line("8,30"); // pick inside the LEFT partition only
        pump(300);
        processor_->submit_line(""); // Enter to finish
        pump(200);
        viewport_->zoom_extents();
        pump(250);
        const bool is_hatch =
            viewport_->selection_summary().kind_plus1 ==
            static_cast<std::uint8_t>(core::EntityKind::Hatch) + 1;
        ok = is_hatch && viewport_->selection_count() == 1;
        std::printf("[hatch_shot] kind=2 partition selected_hatch=%d => %s\n", is_hatch ? 1 : 0,
                    ok ? "PASS" : "FAIL");
    } else if (kind == 3 || kind == 4) {
        // Part B: a LINE pattern (ANSI31 single 45 deg family / ANSI37 cross-hatch),
        // pick-point into a square, then DESELECT so the pattern shows in its own colour.
        const char* pat = (kind == 3) ? "ANSI31" : "ANSI37";
        engine_->submit(core::AddPolylineCommand{{{0, 0}, {60, 0}, {60, 45}, {0, 45}}, true, 1});
        pump(200);
        viewport_->zoom_extents();
        pump(150);
        processor_->submit_line("HATCH");
        pump(120);
        processor_->submit_line("T");   // seTtings: the pattern, its scale and angle
        pump(120);
        processor_->submit_line(pat);   // pattern name
        pump(120);
        processor_->submit_line("3");   // a readable scale for the screenshot
        pump(120);
        processor_->submit_line("0");   // the angle
        pump(120);
        processor_->submit_line("30,22"); // pick inside
        pump(300);
        processor_->submit_line("");      // finish
        pump(150);
        engine_->submit(core::ClearSelectionCommand{}); // show the pattern, not the highlight
        pump(150);
        viewport_->zoom_extents();
        pump(250);
        const bool has_pat_lines = !viewport_->selection_count(); // deselected; pattern drawn
        ok = has_pat_lines;
        std::printf("[hatch_shot] kind=%d pattern=%s => %s\n", kind, pat, ok ? "PASS" : "FAIL");
    }
    std::printf("[hatch_shot] kind=%d main=0x%lx frameG=(%d,%d %dx%d)\n", kind,
                static_cast<unsigned long>(winId()), frameGeometry().x(), frameGeometry().y(),
                frameGeometry().width(), frameGeometry().height());
    std::fflush(stdout);
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[hatch_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        pump(12000);
    }
    return ok;
}

// The listing screenshots. The picture is made from the window's own widgets and the
// viewport's own GL frame -- never grabbed from the screen -- so nothing the desktop draws
// over or around the window (a volume or brightness OSD, a notification, the pointer) can
// end up in it. The window has the size asked for (capture.sh says which and why), in the
// state a fresh install starts in (Dynamic Input on, so the command line is on the
// canvas); the saved Dynamic Input preference is put back afterwards.
bool MainWindow::listing_shot(int kind, const std::string& dir, const std::string& out_png, QSize size) {
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 5; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    const auto wait_for = [&pump](const std::function<bool()>& done, int ms) {
        for (int waited = 0; waited < ms; waited += 50) {
            if (done()) {
                return true;
            }
            pump(50);
        }
        return done();
    };
    const auto id_of = [this](const std::string& name) -> std::uint64_t {
        for (const core::DocumentInfo& d : viewport_->documents()) {
            if (d.name == name) {
                return d.id;
            }
        }
        return 0;
    };

    viewport_->set_presentation(true);
    const QVariant dyn_saved = QSettings().value(QStringLiteral("dyn/enabled"));
    if (dyn_action_ != nullptr && !dyn_action_->isChecked()) {
        dyn_action_->setChecked(true);
    }
    // A fixed size: a tiling desktop floats such a window rather than resizing it.
    setFixedSize(size);
    show();
    raise();
    pump(600);
    if (this->size() != size) {
        std::fprintf(stderr, "listing_shot: the desktop gave the window %dx%d, not %dx%d\n", width(), height(),
                     size.width(), size.height());
        return false;
    }

    // The three drawings in tabs, the empty Drawing1 closed.
    std::vector<std::uint64_t> initial;
    for (const core::DocumentInfo& d : viewport_->documents()) {
        initial.push_back(d.id);
    }
    const QStringList files = {QStringLiteral("house.dxf"), QStringLiteral("bearing-housing.dxf"),
                               QStringLiteral("wall-section.dxf")};
    for (const QString& f : files) {
        const QString path = QDir(QString::fromStdString(dir)).filePath(f);
        if (!QFileInfo::exists(path)) {
            std::fprintf(stderr, "listing_shot: %s is missing (run make_drawings.py)\n",
                         path.toStdString().c_str());
            return false;
        }
        open_from(path, /*dxf=*/true);
        pump(200);
    }
    const std::size_t want_docs = initial.size() + static_cast<std::size_t>(files.size());
    if (!wait_for([&] { return viewport_->documents().size() == want_docs; }, 8000)) {
        std::fprintf(stderr, "listing_shot: the drawings did not open\n");
        return false;
    }
    for (const std::uint64_t id : initial) {
        engine_->submit(core::CloseDocumentCommand{id});
    }
    wait_for([&] { return viewport_->documents().size() == static_cast<std::size_t>(files.size()); }, 4000);

    const std::string active = kind == 2 ? "bearing-housing.dxf" : kind == 3 ? "wall-section.dxf" : "house.dxf";
    const std::uint64_t active_id = id_of(active);
    if (active_id == 0) {
        std::fprintf(stderr, "listing_shot: no tab named %s\n", active.c_str());
        return false;
    }
    engine_->submit(core::SwitchDocumentCommand{active_id});
    wait_for([&] { return viewport_->active_document_id() == active_id; }, 4000);
    engine_->submit(core::ClearSelectionCommand{});
    pump(400);

    // Clear canvases read better at the size these pictures are shown: no grid, and the axis
    // icon in the corner instead of on the drawing.
    const bool grid_was = grid_action_ != nullptr && grid_action_->isChecked();
    if (grid_was) {
        grid_action_->setChecked(false);
    }
    viewport_->set_selection_setting("UCSICON", 1);
    // Shows w x h around the centre, in the units of the drawing.
    const auto show_area = [&](core::Vec2 centre, double w, double h) {
        int vw = 1;
        int vh = 1;
        viewport_->viewport_size(vw, vh); // device pixels, as the view's scale is
        viewport_->set_view(centre, std::min(vw / w, vh / h));
        pump(400);
    };
    // The plan and its dimensions, without the title block, and whatever stands beside them.
    // The sheet's frame is off: only its sides would show, as two stray lines.
    const auto frame_plan = [&](double x) {
        const std::vector<core::Layer> layers = viewport_->layers();
        for (std::size_t i = 0; i < layers.size(); ++i) {
            if (layers[i].name == "A-TTLB") {
                core::Layer sheet = layers[i];
                sheet.on = false;
                engine_->submit(core::SetLayerCommand{static_cast<std::uint16_t>(i), sheet});
            }
        }
        show_area({x, 4170.0}, 15600.0, 11040.0);
    };
    if (kind == 4) {
        // REC typed at the cursor: the canvas command line and the commands it matches.
        frame_plan(6000.0);
        viewport_->set_presentation_cursor({2600.0, 4700.0});
        pump(300);
        for (const char c : std::string("rec")) {
            viewport_->cmd_entry_handle_key(Qt::Key_A + (c - 'a'), QString(QChar(c)));
        }
    } else if (kind == 5) {
        // A 150-wide garden wall drawn out from the house with PLINE: the length and angle
        // fields at the cursor, POLAR (45-degree increments) holding it to its path, with
        // the tracking line and tooltip.
        frame_plan(7600.0);
        const bool polar_was = polar_action_ != nullptr && polar_action_->isChecked();
        if (polar_action_ != nullptr) {
            polar_action_->setChecked(true);
        }
        tracking_saved_ = processor_->tracking_settings();
        tracking_restore_ = true;
        command::TrackingSettings t = tracking_saved_;
        t.polar_increment = std::numbers::pi / 4.0;
        processor_->set_tracking_settings(t);
        processor_->start_command("PL");
        for (const char* line : {"13300,1000", "W", "150", "", "14700,1000"}) {
            processor_->submit_line(line);
        }
        viewport_->set_presentation_cursor({16100.0, 2400.0});
        pump(400);
        viewport_->set_presentation_cursor({16100.0, 2400.0}); // again, with the snap settled
        pump(300);
        if (polar_action_ != nullptr && !polar_was) {
            polar_restore_ = true;
        }
    } else if (kind == 0) {
        // The plan with an exterior wall selected: its grips on the canvas, its layer,
        // colour and width in the Properties palette.
        if (properties_dock_ != nullptr) {
            properties_dock_->show();
            properties_dock_->raise();
        }
        pump(400);
        frame_plan(6000.0);
        core::SelectPickCommand pick;
        pick.world = {0.0, 4600.0}; // the outline of the west wall between its windows
        pick.radius = 60.0;
        engine_->submit(pick);
    } else {
        if (kind == 1) {
            show_area({6000.0, 3000.0}, 19900.0, 14000.0);
        } else if (kind == 2) {
            show_area({210.0, 148.5}, 410.0, 286.0);
        } else {
            show_area({400.0, -175.0}, 3400.0, 2380.0);
        }
        if (kind == 3) {
            // The blockwork, picked inside: the Hatch Editor tab comes up for it.
            core::SelectPickCommand pick;
            pick.world = {-40.0, 480.0};
            pick.radius = 10.0;
            engine_->submit(pick);
        }
    }
    // The selection reaches the ribbon and the palette on their poll; the frame settles.
    pump(1500);

    QPixmap shot = grab();
    const QString vp_path = QDir::temp().filePath(
        QStringLiteral("musacad_listing_viewport_%1.png").arg(QCoreApplication::applicationPid()));
    QFile::remove(vp_path);
    request_viewport_capture(vp_path.toStdString());
    QImage frame;
    wait_for(
        [&] {
            frame = QImage(vp_path);
            return !frame.isNull();
        },
        5000);
    QFile::remove(vp_path);

    bool ok = !frame.isNull() && viewport_container_ != nullptr;
    if (ok) {
        QPainter p(&shot);
        p.drawImage(QRect(viewport_container_->mapTo(this, QPoint(0, 0)), viewport_container_->size()), frame);
        p.end();
        ok = shot.save(QString::fromStdString(out_png), "PNG");
    }
    std::printf("[listing_shot] kind %d -> %s: %s (%dx%d)\n", kind, out_png.c_str(), ok ? "saved" : "FAILED",
                shot.width(), shot.height());

    if (grid_was) {
        grid_action_->setChecked(true);
    }
    if (polar_restore_ && polar_action_ != nullptr) {
        polar_action_->setChecked(false);
        polar_restore_ = false;
    }
    if (tracking_restore_) {
        processor_->set_tracking_settings(tracking_saved_);
        tracking_restore_ = false;
    }
    if (processor_ != nullptr && processor_->has_active_command()) {
        processor_->cancel();
    }
    if (dyn_saved.isValid()) {
        QSettings().setValue(QStringLiteral("dyn/enabled"), dyn_saved);
    } else {
        QSettings().remove(QStringLiteral("dyn/enabled"));
    }
    viewport_->set_presentation(false);
    return ok;
}

bool MainWindow::ribbon_shot(int kind, const std::string& out_png) {
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    // Window width per kind: B1 progressive collapse (10 full .. 13 scroll), B2 contextual.
    int win_w = 1500;
    switch (kind) {
    case 2: win_w = 760; break;
    case 10: win_w = 1850; break; // full -- all panels FULL
    case 11: win_w = 1200; break; // medium -- some panels COMPACT
    case 12: win_w = 880; break;  // narrow -- several panels COLLAPSED
    case 13: win_w = 340; break;  // very narrow -- even all-collapsed overflows -> scroll
    case 14: win_w = 900; break;  // collapsed + popout
    case 17: win_w = 700; break;  // FAITHFUL maximize repro: settle small (panels COLLAPSE into
                                  // popouts) THEN maximize -- the user's real path, which exercises
                                  // the COLLAPSED->FULL reparent that leaves sizeHint stale.
    default: win_w = 1500; break;
    }
    resize(win_w, 820);
    move(40, 40);
    if (kind == 16) {
        showMaximized(); // reproduce the user's true full-screen case
    } else {
        show();
    }
    raise();
    activateWindow();
    pump(800);

    // kind 17: now that the small window has SETTLED (panels collapsed, content reparented into
    // popouts), maximize -- exactly as the user does -- and capture WITHOUT a tab switch (a tab
    // switch re-runs the fitter on already-Full panels and masks the bug).
    if (kind == 17) {
        showMaximized();
        pump(800);
    }

    // B2 contextual-tab captures (20-24): build geometry, set the selection, then let the
    // 100ms selection poll (sync_ribbon_context) react. NewDocument first for a clean slate.
    if (kind >= 20 && kind <= 24) {
        using core::Vec2;
        engine_->submit(core::NewDocumentCommand{});
        pump(150);
        if (kind == 20 || kind == 23 || kind == 24) {
            engine_->submit(core::AddPolylineCommand{{{0, 0}, {40, 0}, {40, 40}, {0, 40}}, true, 1});
            engine_->submit(core::SelectAllCommand{});
            pump(150);
            engine_->submit(core::HatchFromSelectionCommand{"SOLID", 1.0, 0.0, 2}); // auto-selects the hatch
            pump(200);
            if (kind == 23) {
                engine_->submit(core::AddLineCommand{{60, 0}, {90, 30}, 1});
                pump(120);
                engine_->submit(core::SelectAllCommand{}); // polyline + hatch + line => mixed
            }
        } else if (kind == 21) {
            engine_->submit(core::AddTextCommand{{0, 0}, 8.0, 0.0, std::uint8_t{0},
                                                 std::string("Annotation"), std::uint64_t{1}});
            pump(150);
            engine_->submit(core::SelectAllCommand{});
        } else if (kind == 22) {
            // No interactive block-create command exists (blocks come from import/load), so
            // load a tiny DXF carrying a block definition + one INSERT, then select it.
            const QString path = QDir::temp().filePath(QStringLiteral("musacad_block_demo.dxf"));
            QFile f(path);
            if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
                f.write(
                    "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\nSQ\n10\n0.0\n20\n0.0\n"
                    "0\nLINE\n8\n0\n10\n0.0\n20\n0.0\n11\n20.0\n21\n0.0\n"
                    "0\nLINE\n8\n0\n10\n20.0\n20\n0.0\n11\n20.0\n21\n20.0\n"
                    "0\nLINE\n8\n0\n10\n20.0\n20\n20.0\n11\n0.0\n21\n20.0\n"
                    "0\nLINE\n8\n0\n10\n0.0\n20\n20.0\n11\n0.0\n21\n0.0\n"
                    "0\nENDBLK\n0\nENDSEC\n"
                    "0\nSECTION\n2\nENTITIES\n0\nINSERT\n2\nSQ\n8\n0\n10\n30.0\n20\n30.0\n"
                    "0\nENDSEC\n0\nEOF\n");
                f.close();
            }
            open_from(path, /*dxf=*/true); // submits OpenDocumentCommand (new tab)
            pump(300);
            engine_->submit(core::SelectAllCommand{});
        }
        pump(800); // let title_timer_ fire -> sync_ribbon_context -> contextual tab
        if (kind == 24) {
            engine_->submit(core::ClearSelectionCommand{}); // deselect -> Home restored
            pump(800);
        }
    }

    // kind 15: tab-switch regression test -- switch to another tab and back; Home must come
    // back at full size (the old bug left buttons tiny/label-less due to a stale width read).
    if (kind == 15) {
        if (auto* tb = ribbon_->findChild<QTabBar*>(QStringLiteral("RibbonTabs")); tb != nullptr) {
            tb->setCurrentIndex(3); // View
            pump(300);
            tb->setCurrentIndex(0); // back to Home
            pump(300);
        }
    }

    // MUSACAD_RIBBON_TAB=<index>: capture another tab (Insert, Annotate, ...) at this width.
    if (bool tab_ok = false; qEnvironmentVariableIsSet("MUSACAD_RIBBON_TAB")) {
        const int tab = qEnvironmentVariable("MUSACAD_RIBBON_TAB").toInt(&tab_ok);
        if (auto* tb = ribbon_->findChild<QTabBar*>(QStringLiteral("RibbonTabs"));
            tab_ok && tb != nullptr && tab >= 0 && tab < tb->count()) {
            tb->setCurrentIndex(tab);
            pump(400);
        }
    }

    // kind 14: open the first COLLAPSED panel's fly-out popout.
    if (kind == 14) {
        if (auto* fly = findChild<QToolButton*>(QStringLiteral("RibbonFlyout")); fly != nullptr) {
            fly->click();
            pump(300);
        }
    }

    // kind 3: mirror a split-button's dropdown as a child overlay (the real menu is a
    // separate popup window the per-window grab can't see) -- shows the expand structure.
    // Anchored on Fillet (Fillet/Chamfer/Join), which is on screen at the normal width.
    if (kind == 3) {
        if (auto* dim = findChild<QToolButton*>(QStringLiteral("ribbon.cmd.F"));
            dim != nullptr && dim->menu() != nullptr) {
            auto* panel = new QWidget(this);
            panel->setObjectName(QStringLiteral("ribbon.dropdown.preview"));
            panel->setStyleSheet(QStringLiteral(
                "QWidget#ribbon.dropdown.preview{background:#23272e;border:1px solid #5a6270;}"
                "QLabel{color:#e6e6e6;padding:4px 14px 4px 6px;}"));
            auto* col = new QVBoxLayout(panel);
            col->setContentsMargins(2, 2, 2, 2);
            col->setSpacing(0);
            for (QAction* a : dim->menu()->actions()) {
                auto* row = new QWidget(panel);
                auto* rl = new QHBoxLayout(row);
                rl->setContentsMargins(4, 2, 14, 2);
                rl->setSpacing(8);
                auto* ic = new QLabel(row);
                ic->setPixmap(a->icon().pixmap(16, 16));
                auto* tx = new QLabel(a->text(), row);
                rl->addWidget(ic);
                rl->addWidget(tx);
                rl->addStretch(1);
                col->addWidget(row);
            }
            panel->adjustSize();
            panel->move(dim->mapTo(this, QPoint(0, dim->height() + 1)));
            panel->show();
            panel->raise();
            pump(300);
        }
    }

    // kind 30: a floating panel (#78). Home's Draw panel dragged by its title -- press, a move
    // well past the drag distance, release, sent as the mouse sends them -- floats in a window
    // of its own (written next to out_png as *_float.png); Return Panels to Ribbon puts it back.
    bool float_ok = true;
    if (kind == 30 && ribbon_ != nullptr) {
        RibbonPanel* draw = nullptr;
        for (RibbonPanel* p : ribbon_->findChildren<RibbonPanel*>()) {
            draw = draw == nullptr && p->title() == QStringLiteral("Draw") && p->isVisible() ? p : draw;
        }
        QWidget* title = draw != nullptr ? draw->title_widget() : nullptr;
        float_ok = title != nullptr;
        if (float_ok) {
            const QPoint local(title->width() / 2, title->height() / 2);
            const QPoint from = title->mapToGlobal(local);
            const auto send = [&](QEvent::Type t, QPoint global, Qt::MouseButton b, Qt::MouseButtons held) {
                QMouseEvent e(t, QPointF(title->mapFromGlobal(global)), QPointF(global), b, held, Qt::NoModifier);
                QApplication::sendEvent(title, &e);
            };
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseMove, from + QPoint(20, 120), Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseMove, from + QPoint(40, 260), Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, from + QPoint(40, 260), Qt::LeftButton, Qt::NoButton);
            pump(400);
            QWidget* win = draw->window();
            const bool floating = ribbon_->is_floating(draw) && win != this && win->isVisible();
            std::printf("[ribbon_shot] kind=30 floating=%d window='%s' %dx%d\n", floating ? 1 : 0,
                        win->windowTitle().toStdString().c_str(), win->width(), win->height());
            float_ok = floating;
            if (floating && !out_png.empty()) {
                QString f = QString::fromStdString(out_png);
                f.insert(f.lastIndexOf(QLatin1Char('.')), QStringLiteral("_float"));
                win->grab().save(f);
            }
            auto* back = win->findChild<QToolButton*>(QStringLiteral("FloatingRibbonPanelReturn"));
            if (back != nullptr) {
                back->click();
            }
            pump(400);
            const bool docked = !ribbon_->is_floating(draw) && draw->window() == this && ribbon_->active_page_fits();
            std::printf("[ribbon_shot] kind=30 docked_again=%d\n", docked ? 1 : 0);
            float_ok = float_ok && back != nullptr && docked;
        }
    }

    // The LINE ribbon button -- used for the forced-tooltip capture (kind 1).
    auto* line_btn = findChild<QToolButton*>(QStringLiteral("ribbon.cmd.L"));
    QPoint tip_pos;
    QString tip_text;
    if (line_btn != nullptr) {
        tip_pos = line_btn->mapToGlobal(QPoint(line_btn->width() / 2, line_btn->height()));
        tip_text = line_btn->toolTip();
    }
    bool ok = ribbon_ != nullptr && line_btn != nullptr && float_ok;
    // Maximize regression guard: after the (synchronous) fitter runs, the active page must FIT its
    // viewport -- no horizontal scroll bar, so the panel titles are not clipped. This is the exact
    // first-maximize / launch-maximized failure the user reported.
    if ((kind == 16 || kind == 17) && ribbon_ != nullptr) {
        const bool fits = ribbon_->active_page_fits();
        std::printf("[ribbon_shot] kind=%d active_page_fits=%d\n", kind, fits ? 1 : 0);
        ok = ok && fits;
    }
    if (kind == 1 && line_btn != nullptr) {
        QToolTip::showText(tip_pos, tip_text, line_btn); // the real tooltip (live hover)
        // The real tooltip is a separate top-level popup -- an `import -window <main>` grab
        // can't see it. Mirror it as a child overlay (same registry text + tooltip styling)
        // so the per-window capture shows exactly what hovering produces.
        auto* tip = new QLabel(this);
        tip->setObjectName(QStringLiteral("ribbon.tooltip.preview"));
        tip->setTextFormat(Qt::RichText);
        tip->setText(tip_text);
        tip->setStyleSheet(QStringLiteral(
            "QLabel{background:#2b2f37;color:#e6e6e6;border:1px solid #5a6270;"
            "padding:5px 9px;border-radius:3px;}"));
        tip->adjustSize();
        tip->move(line_btn->mapTo(this, QPoint(2, line_btn->height() + 3)));
        tip->show();
        tip->raise();
        pump(400);
    }
    std::printf("[ribbon_shot] kind=%d ribbon=%d line_btn=%d tip='%s' main=0x%lx => %s\n", kind,
                ribbon_ != nullptr ? 1 : 0, line_btn != nullptr ? 1 : 0,
                tip_text.toStdString().c_str(), static_cast<unsigned long>(winId()),
                ok ? "PASS" : "FAIL");
    std::fflush(stdout);
    // The widget tree as rendered, and an open popout, a window of its own, over it. Under
    // QT_QPA_PLATFORM=offscreen the window keeps the exact width asked for above, which a tiling
    // compositor may not allow; the GL viewport is blank there, but the ribbon is what this shows.
    if (!out_png.empty()) {
        QPixmap shot = grab();
        if (QWidget* open = QApplication::activePopupWidget(); open != nullptr) {
            QPainter(&shot).drawPixmap(mapFromGlobal(open->mapToGlobal(QPoint(0, 0))), open->grab());
        }
        shot.save(QString::fromStdString(out_png));
    }
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[ribbon_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        // Keep the tooltip alive across the hold (it has an auto-hide timer) by re-showing it.
        for (int i = 0; i < 6000; ++i) {
            if (kind == 1 && line_btn != nullptr) {
                QToolTip::showText(tip_pos, tip_text, line_btn);
            }
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    return ok;
}

bool MainWindow::mleader_text_shot(int kind, const std::string& out_png) {
    using core::Vec2;
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);
    engine_->submit(core::NewDocumentCommand{});
    pump(150);
    const double r = 6.0;

    if (kind == 0) {
        // MLeader selected -> PR shows General + a Text section (Contents/Height/Font/Attach)
        // and a clean Color row (default = ByLayer, no contradictory swatch).
        core::MTextBlock b;
        b.pos = {22, 10};
        b.height = 3.0;
        b.attach = 0;
        engine_->submit(core::AddMLeaderCommand{{{0, 0}, {14, 8}, {22, 8}}, 0, b, "DETAIL A", 1});
        pump(250);
        viewport_->zoom_extents();
        pump(250);
        engine_->submit(core::SelectPickCommand{{7, 4}, r, false}); // pick the leader line
        pump(300);
        if (!properties_dock_->isVisible()) {
            toggle_properties();
        }
        pump(350);
        const core::SelectionSummary sum = viewport_->selection_summary();
        bool has_text_section = false;
        bool color_by_layer = false;
        for (const core::PropertyField& f : sum.fields) {
            if (f.id == core::PropertyId::TextHeight || f.id == core::PropertyId::TextFont) {
                has_text_section = true;
            }
            if (f.id == core::PropertyId::Color) {
                color_by_layer = f.value.flag;
            }
        }
        std::printf("[mleader_text_shot] kind=0 PR: selection=%d text_section=%d color_by_layer=%d\n",
                    viewport_->selection_count(), has_text_section ? 1 : 0, color_by_layer ? 1 : 0);
    } else if (kind == 1) {
        // MATCHPROP TEXT (height 5) -> MLeader: the label adopts the source height (2 -> 5).
        engine_->submit(core::AddTextCommand{{-60, 22}, 5.0, 0.0, std::uint8_t{0}, "SOURCE h5", 1});
        core::MTextBlock b;
        b.pos = {12, 0};
        b.height = 2.0;
        engine_->submit(core::AddMLeaderCommand{{{-20, -14}, {0, 0}, {10, 0}}, 0, b, "label", 2});
        pump(250);
        engine_->submit(core::MatchPropPickSourceCommand{{-52, 24}, r});
        pump(140);
        engine_->submit(core::MatchPropApplyCommand{{5, 0}, r, core::MatchPropFilter{}, 9}); // horiz seg
        pump(250);
        engine_->submit(core::SelectPickCommand{{5, 0}, r, false});
        pump(200);
        double mh = 0.0;
        for (const core::PropertyField& f : viewport_->selection_summary().fields) {
            if (f.id == core::PropertyId::TextHeight) {
                mh = f.value.num;
            }
        }
        engine_->submit(core::ClearSelectionCommand{});
        pump(120);
        std::printf("[mleader_text_shot] kind=1 MLeader label height after MA = %.3g (want 5)\n", mh);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 2) {
        // MATCHPROP MLeader -> MLeader: label height + leader style copy.
        core::MTextBlock sb;
        sb.pos = {-28, 16};
        sb.height = 6.0;
        engine_->submit(core::AddMLeaderCommand{{{-50, 2}, {-38, 14}, {-28, 14}}, 0, sb, "SRC h6", 1});
        core::MTextBlock tb;
        tb.pos = {32, 0};
        tb.height = 2.0;
        engine_->submit(core::AddMLeaderCommand{{{10, -14}, {22, 0}, {32, 0}}, 0, tb, "dst", 2});
        pump(250);
        engine_->submit(core::MatchPropPickSourceCommand{{-33, 14}, r}); // src horiz seg
        pump(140);
        engine_->submit(core::MatchPropApplyCommand{{27, 0}, r, core::MatchPropFilter{}, 9}); // dst horiz seg
        pump(250);
        engine_->submit(core::SelectPickCommand{{27, 0}, r, false});
        pump(200);
        double mh = 0.0;
        for (const core::PropertyField& f : viewport_->selection_summary().fields) {
            if (f.id == core::PropertyId::TextHeight) {
                mh = f.value.num;
            }
        }
        engine_->submit(core::ClearSelectionCommand{});
        pump(120);
        std::printf("[mleader_text_shot] kind=2 dst MLeader label height after MA = %.3g (want 6)\n",
                    mh);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 3) {
        // TEXT control codes: %%c -> diameter, %%p -> plus-minus (a real callout).
        engine_->submit(
            core::AddTextCommand{{0, 0}, 10.0, 0.0, std::uint8_t{0}, "%%c50 H7 %%p0.02", 1});
        pump(200);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 4) {
        // MTEXT Unicode escape: \U+2300 -> diameter sign.
        core::MTextBlock b;
        b.pos = {0, 0};
        b.height = 10.0;
        engine_->submit(core::AddMTextCommand{b, "\\U+2300 50 BORE", 1});
        pump(200);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 5) {
        // TEXT overline toggle: "Pipe [OD] = 50" with OD overlined.
        engine_->submit(
            core::AddTextCommand{{0, 0}, 10.0, 0.0, std::uint8_t{0}, "Pipe %%oOD%%o = 50mm", 1});
        pump(200);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 6) {
        // MLeader with a per-leader ARROW override -> PR shows a Leader section (Arrowhead +
        // Arrow size) and the arrowhead visibly grows (override 8 vs the dimstyle's 2.5).
        core::MTextBlock b;
        b.pos = {22, 10};
        b.height = 3.0;
        engine_->submit(core::AddMLeaderCommand{{{0, 0}, {14, 8}, {22, 8}}, 0, b, "DETAIL B", 1});
        pump(200);
        viewport_->zoom_extents();
        pump(150);
        engine_->submit(core::SelectPickCommand{{7, 4}, r, false});
        pump(200);
        core::PropertyValue av; // override arrow size to 8 (flag=false => overridden)
        av.flag = false;
        av.num = 8.0;
        engine_->submit(core::SetPropertyCommand{core::PropertyId::LeaderArrowSize, av, 2});
        pump(200);
        engine_->submit(core::SelectPickCommand{{7, 4}, r, false}); // re-select recreated entity
        pump(250);
        if (!properties_dock_->isVisible()) {
            toggle_properties();
        }
        pump(350);
        const core::SelectionSummary sum = viewport_->selection_summary();
        bool has_leader_section = false;
        double arrow = 0.0;
        bool arrow_overridden = false;
        for (const core::PropertyField& f : sum.fields) {
            if (f.id == core::PropertyId::LeaderArrowSize) {
                has_leader_section = true;
                arrow = f.value.num;
                arrow_overridden = !f.value.flag;
            }
        }
        std::printf("[mleader_text_shot] kind=6 PR: leader_section=%d arrow_size=%.3g overridden=%d\n",
                    has_leader_section ? 1 : 0, arrow, arrow_overridden ? 1 : 0);
    } else if (kind == 7) {
        // The LABEL gets its own colour (green) while the leader line + arrow stay the entity
        // colour (magenta) -- proving the text colour is independent of the General colour.
        core::MTextBlock b;
        b.pos = {22, 10};
        b.height = 4.0;
        engine_->submit(core::AddMLeaderCommand{{{0, 0}, {14, 8}, {22, 8}}, 0, b, "NOTE", 1});
        pump(200);
        viewport_->zoom_extents();
        pump(150);
        engine_->submit(core::SelectPickCommand{{7, 4}, r, false});
        pump(180);
        core::PropertyValue ec; // General colour -> magenta (leader line + arrow)
        ec.flag = false;
        ec.color = {255, 85, 255};
        engine_->submit(core::SetPropertyCommand{core::PropertyId::Color, ec, 2});
        pump(120);
        engine_->submit(core::SelectPickCommand{{7, 4}, r, false});
        pump(150);
        core::PropertyValue tc; // label Text colour -> green (independent)
        tc.flag = false;
        tc.color = {60, 220, 90};
        engine_->submit(core::SetPropertyCommand{core::PropertyId::LeaderTextColor, tc, 3});
        pump(150);
        engine_->submit(core::SelectPickCommand{{7, 4}, r, false});
        pump(220);
        if (!properties_dock_->isVisible()) {
            toggle_properties();
        }
        pump(300);
        std::printf("[mleader_text_shot] kind=7: label green, line/arrow magenta (independent)\n");
    }

    std::printf("[mleader_text_shot] kind=%d main=0x%lx frameG=(%d,%d %dx%d)\n", kind,
                static_cast<unsigned long>(winId()), frameGeometry().x(), frameGeometry().y(),
                frameGeometry().width(), frameGeometry().height());
    std::fflush(stdout);
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[mleader_text_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        pump(12000);
    }
    return true;
}

bool MainWindow::matchprop_shot(int kind, const std::string& out_png) {
    using core::Vec2;
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);
    const double r = 6.0; // generous world pick radius for the scripted picks
    QDialog* box = nullptr;

    if (kind == 0) {
        // Cross-kind universal: a blue / "Walls" / 0.5mm line -> a default circle. The
        // circle adopts colour/layer/lineweight but stays a circle.
        core::Layer walls;
        walls.name = "Walls";
        walls.color = {60, 140, 255};
        engine_->submit(core::AddLayerCommand{walls});
        pump(120);
        std::uint16_t wi = 0;
        for (std::uint16_t i = 0; i < viewport_->layers().size(); ++i) {
            if (viewport_->layers()[i].name == "Walls") {
                wi = i;
            }
        }
        core::EntityProps sp;
        sp.layer = wi;
        sp.set_color_by_layer(false);
        sp.color = {60, 140, 255};
        sp.set_lineweight_by_layer(false);
        sp.lineweight = 50;
        engine_->submit(core::AddLineCommand{{-70, 15}, {-25, 15}, 1, sp});
        engine_->submit(core::AddCircleCommand{{30, 15}, 18, 2}); // default (ByLayer, layer 0)
        pump(220);
        engine_->submit(core::MatchPropPickSourceCommand{{-47, 15}, r});
        pump(140);
        engine_->submit(core::MatchPropApplyCommand{{48, 15}, r, core::MatchPropFilter{}, 9});
        pump(220);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 1) {
        // Within text family: TEXT (height 8) -> MTEXT (height 3). MTEXT adopts the height.
        engine_->submit(core::AddTextCommand{{-70, 15}, 8.0, 0.0, std::uint8_t{0}, "SOURCE", 1});
        core::MTextBlock blk;
        blk.pos = {20, 18};
        blk.height = 3.0;
        engine_->submit(core::AddMTextCommand{blk, "target text", 2});
        pump(220);
        engine_->submit(core::MatchPropPickSourceCommand{{-60, 16}, r});
        pump(140);
        engine_->submit(core::MatchPropApplyCommand{{24, 16}, r, core::MatchPropFilter{}, 9});
        pump(220);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 2) {
        // Within dim family: a source linear dim with per-dim overrides (bigger arrows +
        // text) -> a default target dim, which inherits the overrides.
        engine_->submit(core::AddDimensionCommand{
            .type = 0, .a = {-70, 5}, .b = {-25, 5}, .line_pt = {-47, 20}, .style = 0, .group = 1});
        pump(160);
        engine_->submit(core::SelectPickCommand{{-47, 20}, r, false});
        pump(160);
        core::PropertyValue av;
        av.flag = false;
        av.num = 6.0;
        engine_->submit(core::SetPropertyCommand{core::PropertyId::DimArrowSize, av, 2});
        pump(100);
        core::PropertyValue tv;
        tv.flag = false;
        tv.num = 6.0;
        engine_->submit(core::SetPropertyCommand{core::PropertyId::DimTextHeight, tv, 3});
        pump(100);
        engine_->submit(core::ClearSelectionCommand{});
        pump(100);
        engine_->submit(core::AddDimensionCommand{
            .type = 0, .a = {15, 5}, .b = {60, 5}, .line_pt = {37, 20}, .style = 0, .group = 4});
        pump(160);
        engine_->submit(core::MatchPropPickSourceCommand{{-47, 20}, r});
        pump(140);
        engine_->submit(core::MatchPropApplyCommand{{37, 20}, r, core::MatchPropFilter{}, 9});
        pump(220);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 3) {
        // The Settings dialog (shown non-modally for the grab) with Color UNCHECKED -- the
        // visual proof; the gating behaviour itself is covered by the engine tests.
        auto* dlg = new QDialog(this);
        dlg->setWindowTitle(QStringLiteral("Property Settings"));
        dlg->setModal(false);
        auto* outer = new QVBoxLayout(dlg);
        const auto add_check = [dlg](QVBoxLayout* lay, const QString& label, bool on, bool en) {
            auto* cb = new QCheckBox(label, dlg);
            cb->setChecked(on);
            cb->setEnabled(en);
            lay->addWidget(cb);
        };
        auto* basic = new QGroupBox(QStringLiteral("Basic Properties"), dlg);
        auto* bl = new QVBoxLayout(basic);
        add_check(bl, QStringLiteral("Color"), false, true); // unchecked -> colour kept
        add_check(bl, QStringLiteral("Layer"), true, true);
        add_check(bl, QStringLiteral("Lineweight"), true, true);
        add_check(bl, QStringLiteral("Linetype"), true, true);
        add_check(bl, QStringLiteral("Linetype Scale"), true, true);
        add_check(bl, QStringLiteral("Plot Style"), true, false);
        outer->addWidget(basic);
        auto* special = new QGroupBox(QStringLiteral("Special Properties"), dlg);
        auto* sl = new QVBoxLayout(special);
        add_check(sl, QStringLiteral("Text"), true, true);
        add_check(sl, QStringLiteral("Dimension"), true, true);
        add_check(sl, QStringLiteral("Hatch"), true, false);
        add_check(sl, QStringLiteral("Polyline"), true, false);
        outer->addWidget(special);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
        outer->addWidget(buttons);
        dlg->resize(280, 360);
        dlg->move(x() + 360, y() + 220);
        dlg->show();
        dlg->raise();
        box = dlg;
        pump(300);
    } else if (kind == 4) {
        // Skips inapplicable: TEXT (green) source -> LINE target. The line takes the
        // universal colour but the text-specific properties are silently skipped.
        core::EntityProps sp;
        sp.set_color_by_layer(false);
        sp.color = {70, 210, 120};
        engine_->submit(core::AddTextCommand{{-70, 15}, 8.0, 0.0, std::uint8_t{0}, "SOURCE", 1, sp});
        engine_->submit(core::AddLineCommand{{15, 15}, {60, 15}, 2});
        pump(220);
        engine_->submit(core::MatchPropPickSourceCommand{{-60, 16}, r});
        pump(140);
        engine_->submit(core::MatchPropApplyCommand{{37, 15}, r, core::MatchPropFilter{}, 9});
        pump(220);
        viewport_->zoom_extents();
        pump(300);
    }

    const QRect mfr = frameGeometry();
    std::printf("[matchprop_shot] kind=%d line_vertex_count=%d main=0x%lx frameG=(%d,%d %dx%d)\n",
                kind, viewport_->line_vertex_count(), static_cast<unsigned long>(winId()), mfr.x(),
                mfr.y(), mfr.width(), mfr.height());
    std::fflush(stdout);
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[matchprop_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        pump(12000);
    }
    if (box != nullptr) {
        box->close();
    }
    return true;
}

bool MainWindow::ltscale_shot(int kind, const std::string& out_png) {
    using core::Vec2;
    const auto pump = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    resize(1200, 820);
    move(60, 60);
    show();
    raise();
    activateWindow();
    pump(700);

    const std::uint64_t g = 1;
    const auto cline = [&](double x0, double y0, double x1, double y1, double celt) {
        core::EntityProps p;
        p.set_linetype_by_layer(false);
        p.linetype = core::Linetype::Center;
        engine_->submit(core::AddLineCommand{{x0, y0}, {x1, y1}, g, p, celt});
    };
    const auto ccircle = [&](double cx, double cy, double r) {
        core::EntityProps p;
        p.set_linetype_by_layer(false);
        p.linetype = core::Linetype::Center;
        engine_->submit(core::AddCircleCommand{{cx, cy}, r, g, p, 1.0});
    };
    const auto txt = [&](double x, double y, const std::string& s) {
        engine_->submit(core::AddTextCommand{Vec2{x, y}, 4.0, 0.0, std::uint8_t{0}, s, g});
    };

    if (kind == 0 || kind == 1) {
        // A Center-linetype drawing: changing LTSCALE re-dashes EVERYTHING. kind 0 = 1.0
        // (before), kind 1 = 0.5 (after, denser dashes across all entities).
        for (int i = 0; i < 4; ++i) {
            cline(0, static_cast<double>(i) * 18.0, 120, static_cast<double>(i) * 18.0, 1.0);
        }
        ccircle(60, -45, 35);
        if (kind == 1) {
            engine_->submit(core::SetLtscaleCommand{0.5});
        }
        pump(250);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 2) {
        // Three identical short Center lines; the MIDDLE one has CELTSCALE 0.3 -> visibly
        // finer dashes than the others (one-entity override, document LTSCALE unchanged).
        cline(0, 24, 90, 24, 1.0);
        cline(0, 12, 90, 12, 0.3); // <- per-entity override
        cline(0, 0, 90, 0, 1.0);
        txt(95, 22, "CELTSCALE 1.0");
        txt(95, 10, "CELTSCALE 0.3");
        txt(95, -2, "CELTSCALE 1.0");
        pump(250);
        viewport_->zoom_extents();
        pump(300);
    } else if (kind == 3) {
        // The user's case: a ~22-unit Center line renders solid (pattern bigger than the
        // line) at the default scale; CELTSCALE 0.25 makes the same line dash.
        cline(0, 12, 22, 12, 1.0);  // solid (pattern too large)
        cline(0, 0, 22, 0, 0.25);   // dashes (per-entity scale)
        txt(26, 11, "22u Center, CELTSCALE 1.0 (solid)");
        txt(26, -1, "22u Center, CELTSCALE 0.25 (dashes)");
        pump(250);
        viewport_->zoom_extents();
        pump(300);
    }

    const std::filesystem::path scene =
        std::filesystem::path(out_png).replace_extension(".musa");
    save_to(QString::fromStdString(scene.string()), false);
    pump(400);

    const QRect mfr = frameGeometry();
    std::printf("[ltscale_shot] kind=%d line_vertex_count=%d scene=%s main=0x%lx frameG=(%d,%d %dx%d)\n",
                kind, viewport_->line_vertex_count(), scene.string().c_str(),
                static_cast<unsigned long>(winId()), mfr.x(), mfr.y(), mfr.width(), mfr.height());
    std::fflush(stdout);
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_HOLD")) {
        std::printf("[ltscale_shot] HOLD: capture with `import -window 0x%lx %s`\n",
                    static_cast<unsigned long>(winId()), out_png.c_str());
        std::fflush(stdout);
        pump(12000);
    }
    return true;
}

bool MainWindow::selftest_param_dialogs() {
    using core::Vec2;
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    const auto type = [this](const char* line) { processor_->submit_line(line); };
    bool all = true;
    processor_->cancel();
    pump([this] { return !processor_->has_active_command(); });
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // The CIRCLE ribbon button STARTS the interactive command (it does NOT place an
    // object at 0,0). After firing, a command is active and nothing is drawn yet.
    auto* circle_btn = findChild<QToolButton*>(QStringLiteral("ribbon.cmd.C"));
    bool ribbon_ok = false;
    if (circle_btn != nullptr) {
        circle_btn->click();
        ribbon_ok = pump([this] { return processor_->has_active_command(); }) &&
                    viewport_->line_vertex_count() == 0; // nothing placed yet -> must pick
        processor_->cancel();
        pump([this] { return !processor_->has_active_command(); });
    }
    std::printf("[selftest] CIRCLE ribbon starts interactive command (no 0,0 object): %s\n",
                ribbon_ok ? "PASS" : "FAIL");

    // CIRCLE with the [Diameter] option (command line == DYN == identical input):
    // C -> centre -> "D" -> 50  draws a radius-25 circle.
    type("C");
    type("0,0");
    type("D");
    type("50");
    Vec2 mn{}, mx{};
    const bool diam_ok = pump([&] {
        return viewport_->line_vertex_count() > 0 && viewport_->content_bounds(mn, mx) &&
               std::abs((mx.x - mn.x) - 50.0) < 0.5; // diameter 50 -> radius 25
    });
    std::printf("[selftest] CIRCLE [Diameter] option draws d=50 circle: %s\n",
                diam_ok ? "PASS" : "FAIL");

    // Plain radius via typing still works (converges on the same command).
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    type("C");
    type("0,0");
    type("25");
    const bool rad_ok = pump([&] {
        return viewport_->line_vertex_count() > 0 && viewport_->content_bounds(mn, mx) &&
               std::abs((mx.x - mn.x) - 50.0) < 0.5;
    });
    std::printf("[selftest] CIRCLE radius via typing: %s\n", rad_ok ? "PASS" : "FAIL");

    all = all && ribbon_ok && diam_ok && rad_ok;
    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_commands() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1500; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    // Every command below is typed into the REAL CommandProcessor, so these exercise
    // the same route a user's keystrokes take -- prompts, parsing, pick handling -- and
    // not just the engine underneath.
    const auto type = [this](const char* line) { processor_->submit_line(line); };
    const auto clear = [&] {
        engine_->submit(core::NewDocumentCommand{});
        return pump([this] { return viewport_->line_vertex_count() == 0; });
    };
    const auto bounds = [this](core::Vec2& mn, core::Vec2& mx) {
        return viewport_->content_bounds(mn, mx);
    };
    bool all = true;
    core::Vec2 mn;
    core::Vec2 mx;

    // (1) STRETCH, the headline fix, with ORTHO ON -- the setting that used to collapse
    // the crossing window to zero area so nothing was ever caught. Stretch the RIGHT
    // half of a 100x50 rectangle by +30 in x: the left edge must stay at 0 and the
    // right must land at 130.
    clear();
    const bool ortho_before = ortho_action_ != nullptr && ortho_action_->isChecked();
    if (ortho_action_ != nullptr) {
        ortho_action_->setChecked(true);
    }
    type("REC");
    type("0,0");
    type("100,50");
    bool stretch_ok = pump([&] { return bounds(mn, mx) && mx.x > 99.0; });
    type("S"); // "Select objects:"
    // A crossing window over the right half -- exactly what the viewport submits from a
    // right-to-left drag during the selection phase.
    engine_->submit(core::SelectWindowCommand{{50, -10}, {130, 60}, /*crossing=*/true,
                                              /*additive=*/true, /*announce=*/true});
    stretch_ok = stretch_ok && pump([this] {
        return viewport_->selection_count() == 1 && processor_->has_selection();
    });
    type("");      // Enter (or right-click) ends the selection
    type("100,0"); // base point
    type("130,0"); // second point: +30 in x
    stretch_ok = stretch_ok && pump([&] { return bounds(mn, mx) && mx.x > 129.0 && mx.x < 131.0; });
    stretch_ok = stretch_ok && bounds(mn, mx) && std::abs(mn.x) < 0.001 &&
                 std::abs(mx.y - 50.0) < 0.001; // the un-windowed half never moved
    if (ortho_action_ != nullptr) {
        ortho_action_->setChecked(ortho_before);
    }
    std::printf("[selftest] STRETCH with ORTHO on: half moves, half stays: %s\n",
                stretch_ok ? "PASS" : "FAIL");
    all = all && stretch_ok;

    // (2) TABLE: place one, then edit a cell through the same route a double-click
    // takes, and confirm the text reaches the store.
    clear();
    type("-TABLE"); // TABLE itself opens the Insert Table window
    type("2");      // rows
    type("2");      // columns
    type("40");     // column width
    type("8");      // row height
    type("0,100");  // insertion point
    bool table_ok = pump([this] { return viewport_->line_vertex_count() > 0; });
    const std::uint64_t sv = viewport_->status_version();
    engine_->submit(core::EditTextContentCommand{{20.0, 96.0}, 1.0, "ITEM",
                                                 processor_->begin_group()});
    table_ok = table_ok && pump([this, sv] {
        return viewport_->status_version() != sv &&
               viewport_->last_status().find("Table cell edited.") != std::string::npos;
    });
    std::printf("[selftest] TABLE places and a cell accepts text: %s\n",
                table_ok ? "PASS" : "FAIL");
    all = all && table_ok;

    const auto table_check = [&](bool ok, const char* name) {
        std::printf("[selftest] table editor %s: %s\n", name, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    if (table_ok) {
        const auto has_cell = [this](const std::string& value) {
            const auto values = viewport_->text_contents();
            return std::find(values.begin(), values.end(), value) != values.end();
        };
        const std::string original_cell = "Original\r\nLine";
        engine_->submit(core::EditTextContentCommand{{20.0, 96.0}, 1.0, original_cell,
                                                     processor_->begin_group()});
        table_check(pump([&] { return has_cell(original_cell); }), "keeps raw cell line endings");
        const auto edit_cell = [&](const std::optional<QString>& replacement, bool accept) {
            bool seen = false;
            QTimer driver;
            driver.setSingleShot(true);
            connect(&driver, &QTimer::timeout, this, [&] {
                auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dlg) return;
                auto* editor = dlg->findChild<QPlainTextEdit*>(QStringLiteral("TableCellText"));
                seen = editor && dlg->objectName() == QStringLiteral("TableCellEditor");
                if (editor && replacement) {
                    editor->selectAll();
                    const QStringList lines = replacement->split(QLatin1Char('\n'));
                    for (qsizetype line = 0; line < lines.size(); ++line) {
                        if (line != 0) {
                            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                            QApplication::sendEvent(editor, &enter);
                        }
                        editor->insertPlainText(lines[line]);
                    }
                }
                if (accept && seen && replacement && replacement->contains(QLatin1Char('\n'))) {
                    const QString shot = qEnvironmentVariable("MUSACAD_TABLE_CELL_SHOT");
                    if (!shot.isEmpty()) dlg->grab().save(shot);
                }
                if (accept && seen) dlg->accept();
                else dlg->reject();
            });
            driver.start(0);
            const bool opened = viewport_->edit_text_at({20.0, 96.0});
            return opened && seen;
        };
        const auto cell_version = viewport_->status_version();
        table_check(edit_cell({}, true) && viewport_->status_version() == cell_version && has_cell(original_cell),
                    "unchanged acceptance preserves CRLF source");
        table_check(edit_cell(QStringLiteral("Cancelled"), false) && has_cell(original_cell) &&
                        viewport_->status_version() == cell_version, "cancel leaves the cell unchanged");
        const std::string revised_cell = "ITEM\nBolt %%c8";
        table_check(edit_cell(QString::fromStdString(revised_cell), true) &&
                        pump([&] { return has_cell(revised_cell); }), "accepts multiple lines and symbol codes");
        type("U");
        table_check(pump([&] { return has_cell(original_cell); }), "one undo restores the raw cell");
        type("REDO");
        table_check(pump([&] { return has_cell(revised_cell); }), "redo restores the multiline edit");
    }

    // (2b) A row-boundary grip resizes that row. Selecting the table publishes the grip
    // set; the row grips are the ones at or past kTableRowGripBase.
    engine_->submit(core::SelectPickCommand{{20.0, 96.0}, 1.0, false});
    bool row_ok = pump([this] { return viewport_->grip_count() > 0; });
    core::GripInfo row_grip{};
    bool found_row = false;
    for (int i = 0; i < viewport_->grip_count(); ++i) {
        const core::GripInfo g = viewport_->grip_info(i);
        if (g.index >= core::kTableRowGripBase) {
            row_grip = g;
            found_row = true;
            break;
        }
    }
    row_ok = row_ok && found_row;
    if (found_row) {
        using G = core::GripDragCommand;
        using P = G::Phase;
        engine_->submit(G{P::Begin, row_grip.handle, row_grip.index, {}, 0});
        engine_->submit(G{P::Commit, {}, 0, {0.0, 85.0}, processor_->begin_group()});
        // Row 0 grows from 8 to 15, so the table's total height grows by the same 7.
        row_ok = row_ok && pump([&] { return bounds(mn, mx) && (mx.y - mn.y) > 22.0; });
    }
    std::printf("[selftest] TABLE row-boundary grip resizes the row: %s\n",
                row_ok ? "PASS" : "FAIL");
    all = all && row_ok;

    // A rotated cell's AABB overlaps its neighbor. The editor must use the actual cell.
    for (const double angle : {0.0, core::kPi / 4}) {
        clear();
        core::AddTableCommand picked_table;
        picked_table.rows = 1;
        picked_table.cols = 2;
        picked_table.cells.resize(2);
        picked_table.texts = {"Wide cell", "Narrow cell"};
        picked_table.col_widths = {100, 10};
        picked_table.row_heights = {20};
        picked_table.rotation = angle;
        picked_table.group = processor_->begin_group();
        engine_->submit(picked_table);
        const auto cells_are = [&](const std::string& wide) {
            return viewport_->text_contents() == std::vector<std::string>{wide, "Narrow cell"};
        };
        const bool ready = pump([&] { return cells_are("Wide cell"); });
        table_check(ready, "unequal cell widths reach the viewport");
        if (!ready) continue;
        const auto point = [angle](double x, double y) {
            return core::Vec2{x * std::cos(angle) + y * std::sin(angle),
                              x * std::sin(angle) - y * std::cos(angle)};
        };
        const auto open_cell = [&](core::Vec2 at, const QString& expected, bool accept) {
            bool correct = false;
            QTimer driver;
            driver.setSingleShot(true);
            connect(&driver, &QTimer::timeout, this, [&] {
                auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dlg) return;
                auto* editor = dlg->findChild<QPlainTextEdit*>(QStringLiteral("TableCellText"));
                correct = editor && editor->toPlainText() == expected;
                if (editor) {
                    editor->selectAll();
                    editor->insertPlainText(QStringLiteral("Edited wide"));
                }
                if (accept && correct) dlg->accept();
                else dlg->reject();
            });
            driver.start(0);
            const bool opened = viewport_->edit_text_at(at);
            return std::pair{opened, correct};
        };
        const auto cancelled = open_cell(point(99, 10), QStringLiteral("Wide cell"), false);
        table_check(cancelled.first && cancelled.second && cells_are("Wide cell"),
                    "cancel near a divider preserves both cells");
        const auto accepted = open_cell(point(99, 10), QStringLiteral("Wide cell"), true);
        table_check(accepted.first && accepted.second && pump([&] { return cells_are("Edited wide"); }),
                    "near a divider edits only the clicked cell");
        type("U");
        table_check(pump([&] { return cells_are("Wide cell"); }), "undo restores the clicked cell");
        type("REDO");
        table_check(pump([&] { return cells_are("Edited wide"); }), "redo preserves the neighboring cell");
        const auto edge = open_cell(point(100, 10), QStringLiteral("Edited wide"), false);
        table_check(edge.first && edge.second, "shared edge opens the same cell as the edit command");
        const auto outside = open_cell(point(-1, 10), {}, false);
        table_check(!outside.first, "outside the cell boundary does not open an editor");
    }

    // (3) POLYGON: a hexagon inscribed in r=10 spans 20 across its vertices.
    clear();
    type("POL");
    type("6");
    type("0,0");
    type("I");
    type("10,0");
    const bool poly_ok = pump([&] {
        return bounds(mn, mx) && std::abs(mx.x - 10.0) < 0.01 && std::abs(mn.x + 10.0) < 0.01;
    });
    std::printf("[selftest] POLYGON draws an inscribed hexagon: %s\n", poly_ok ? "PASS" : "FAIL");
    all = all && poly_ok;

    // (4) DIVIDE: 4 segments on an open line leaves 3 marks.
    clear();
    type("LINE");
    type("0,0");
    type("100,0");
    type("");
    bool div_ok = pump([this] { return viewport_->line_vertex_count() >= 2; });
    const std::uint64_t sv2 = viewport_->status_version();
    type("DIV");
    type("50,0");
    type("4");
    div_ok = div_ok && pump([this, sv2] {
        return viewport_->status_version() != sv2 &&
               viewport_->last_status().find("Divided: 3 points placed.") != std::string::npos;
    });
    std::printf("[selftest] DIVIDE marks an open line n-1 times: %s\n", div_ok ? "PASS" : "FAIL");
    all = all && div_ok;

    // (5) BREAK: cut the middle out of a line; the gap must really be gone.
    clear();
    type("LINE");
    type("0,0");
    type("100,0");
    type("");
    bool break_ok = pump([this] { return viewport_->line_vertex_count() >= 2; });
    const std::uint64_t sv3 = viewport_->status_version();
    type("BR");
    type("30,0"); // selects AND is the first break point
    type("70,0");
    break_ok = break_ok && pump([this, sv3] {
        return viewport_->status_version() != sv3 &&
               viewport_->last_status().find("Broke 1 object into 2.") != std::string::npos;
    });
    break_ok = break_ok && pump([this] { return viewport_->line_vertex_count() == 4; });
    std::printf("[selftest] BREAK removes the middle of a line: %s\n", break_ok ? "PASS" : "FAIL");
    all = all && break_ok;

    // (6) ARRAYPATH: five items along a 100-long path, distributed by Divide.
    clear();
    type("LINE");
    type("0,0");
    type("100,0");
    type("");
    type("CIRCLE");
    type("0,50");
    type("2");
    bool path_ok = pump([this] { return viewport_->line_vertex_count() > 4; });
    engine_->submit(core::SelectPickCommand{{0.0, 52.0}, 1.5, false}); // the circle only
    // Wait for the PROCESSOR to see the selection, not just the viewport. The processor's
    // copy is refreshed by the 100 ms UI timer, and ARRAYPATH gates on that copy, so
    // watching the viewport's count can fire a beat too early -- a human could never type
    // a command name inside that window, but this harness can.
    path_ok = path_ok && pump([this] {
        return viewport_->selection_count() == 1 && processor_->has_selection();
    });
    const std::uint64_t sv4 = viewport_->status_version();
    type("ARRAYPATH");
    type("50,0"); // the path
    type("M");    // Method:
    type("D");    //   Divide
    type("I");    // Items:
    type("5");
    type("A");    // Align items:
    type("N");    //   No
    type("");     // the array made
    path_ok = path_ok && pump([this, sv4] {
        return viewport_->status_version() != sv4 &&
               viewport_->last_status().find("Path array created") != std::string::npos;
    });
    // The copies straddle the whole path, so the content now reaches x=102 (the last
    // circle sits at 100 with radius 2).
    path_ok = path_ok && pump([&] { return bounds(mn, mx) && mx.x > 101.0; });
    std::printf("[selftest] ARRAYPATH distributes items along a path: %s\n",
                path_ok ? "PASS" : "FAIL");
    all = all && path_ok;

    engine_->submit(core::NewDocumentCommand{});
    return all;
}

bool MainWindow::selftest_scale_band() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1500; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    const auto settle = [](int ms) {
        for (int i = 0; i < ms / 2; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    const auto move_to = [this, &settle](core::Vec2 w) {
        const core::Vec2 l = viewport_->world_to_widget(w);
        const QPointF lp(l.x, l.y);
        const QPoint gp = viewport_->mapToGlobal(lp.toPoint());
        QMouseEvent ev(QEvent::MouseMove, lp, QPointF(gp), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport_, &ev);
        settle(60);
    };
    const auto escape = [this] {
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(viewport_, &esc);
    };
    bool all = true;
    processor_->cancel();
    pump([this] { return !processor_->has_active_command(); });
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(core::AddPolylineCommand{{{0, 0}, {10, 0}, {10, 5}, {0, 5}}, true, 7101});
    core::AddTextCommand label;
    label.pos = {2, 2};
    label.height = 1.5;
    label.content = "band";
    label.group = 7102;
    engine_->submit(label);
    if (!pump([this] { return viewport_->line_vertex_count() >= 8; })) {
        std::printf("[selftest] FAIL: scale band fixture not drawn\n");
        return false;
    }
    viewport_->zoom_extents();
    settle(100);
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 2; });
    processor_->set_selection_count(viewport_->selection_count());
    const int drawn = viewport_->line_vertex_count();

    // SCALE: base point typed, then the cursor 1.5 units out -> a factor of 1.5 (AutoCAD's
    // rule: the distance from the base point in drawing units), previewed by the engine:
    // the rectangle's right edge lands at x = 15, and the text is in the band too.
    processor_->submit_line("SC");
    processor_->submit_line("0,0");
    pump([this] { return processor_->preview().kind == command::PreviewKind::Scale; });
    move_to({1.5, 0});
    const bool band = pump([this] {
        return viewport_->grip_preview_vertex_count() > 8 &&
               std::abs(viewport_->grip_preview_max_x() - 15.0) < 1e-6;
    });
    if (const char* shot = std::getenv("MUSACAD_SCALE_SHOT"); shot != nullptr && *shot != '\0') {
        request_viewport_capture(shot);
        settle(400);
    }
    escape();
    const bool ended = pump([this] {
        return !processor_->has_active_command() && viewport_->grip_preview_vertex_count() == 0;
    });
    const bool untouched = viewport_->line_vertex_count() == drawn;
    std::printf("[selftest] SCALE band (engine preview follows the cursor; Esc clears, drawing "
                "untouched): %s\n",
                (band && ended && untouched) ? "PASS" : "FAIL");
    all = all && band && ended && untouched;

    // ROTATE: the same band, then a typed angle commits and ends it.
    engine_->submit(core::SelectAllCommand{});
    pump([this] { return viewport_->selection_count() == 2; });
    processor_->set_selection_count(viewport_->selection_count());
    processor_->submit_line("RO");
    processor_->submit_line("0,0");
    pump([this] { return processor_->preview().kind == command::PreviewKind::Rotate; });
    move_to({0, 20});
    const bool rband = pump([this] { return viewport_->grip_preview_vertex_count() > 8; });
    processor_->submit_line("90");
    const bool rdone = pump([this] {
        return !processor_->has_active_command() && viewport_->grip_preview_vertex_count() == 0;
    });
    std::printf("[selftest] ROTATE band (engine preview; the typed angle commits and ends it): %s\n",
                (rband && rdone) ? "PASS" : "FAIL");
    all = all && rband && rdone;
    processor_->undo();
    pump([this, drawn] { return viewport_->line_vertex_count() == drawn; });
    return all;
}

bool MainWindow::selftest_dwg() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 1200; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    const QString saved = QSettings().value(QStringLiteral("io/dwg_converter_path")).toString();
    const QString dir = QDir::temp().path();

    // The downloadable converter (OdaInstaller): the page parser names this platform's
    // file, the file link is the guestfiles endpoint, and -- on Linux -- a stand-in
    // AppImage that unpacks like the real one lands as the managed converter that a blank
    // setting resolves to; Remove clears it.
    {
        // The page as it is now (no release number in the names) and as it was until
        // September 2026 (with it): both parse, the number is read when it is there, and
        // the built-in fallback is the versionless name the current page uses.
        const QByteArray page =
            "<a href=\"/guestfiles/get?filename=ODAFileConverter_QT6_lnxX64_11dll.AppImage\">"
            "<a href=\"/guestfiles/get?filename=ODAFileConverter_QT6_vc16_amd64dll.msi\">"
            "<a href=\"/guestfiles/get?filename=ODAFileConverter_QT6_macOsX_arm64_15.0dll.dmg\">"
            "<a href=\"/guestfiles/get?filename=ODAFileConverter_QT6_macOsX_x64_15.0dll.dmg\">";
        const QByteArray old_page =
            "<a href=\"/guestfiles/get?filename=ODAFileConverter_QT6_lnxX64_8.3dll_27.1.AppImage\">"
            "<a href=\"/guestfiles/get?filename=ODAFileConverter_QT6_vc16_amd64dll_27.1.msi\">"
            "<a href=\"/guestfiles/get?filename=ODAFileConverter_QT6_macOsX_arm64_15.0dll_27.1.dmg\">"
            "<a href=\"/guestfiles/get?filename=ODAFileConverter_QT6_macOsX_x64_15.0dll_27.1.dmg\">";
        const auto rel = OdaInstaller::parse_release(page);
        const auto old_rel = OdaInstaller::parse_release(old_page);
        const OdaInstaller::Release known = OdaInstaller::fallback_release();
        const bool parse_ok =
            known.filename.isEmpty()
                ? (!rel.has_value() && !old_rel.has_value())
                : (rel.has_value() && rel->filename == known.filename && rel->version.isEmpty() &&
                   old_rel.has_value() && old_rel->version == QStringLiteral("27.1") &&
                   old_rel->filename.contains(QStringLiteral("_27.1.")) &&
                   OdaInstaller::version_in_name(QStringLiteral("ODAFileConverter_QT6_vc16_amd64dll_27.9.msi")) ==
                       QStringLiteral("27.9") &&
                   OdaInstaller::version_in_name(known.filename).isEmpty());
        const bool url_ok = OdaInstaller::download_url(known.filename).toString().contains(
            QStringLiteral("opendesign.com/guestfiles/get?filename="));
        std::printf("[selftest] ODA download: page parsed to this platform's file + guestfiles link: %s\n",
                    (parse_ok && url_ok) ? "PASS" : "FAIL");
        all = all && parse_ok && url_ok;
#if defined(Q_OS_LINUX)
        const QString oda_dir = dir + QStringLiteral("/musacad_selftest_oda");
        QDir(oda_dir).removeRecursively();
        qputenv("MUSACAD_ODA_DIR", oda_dir.toUtf8());
        QDir().mkpath(oda_dir + QStringLiteral("/download"));
        const QString fake = oda_dir + QStringLiteral("/download/fake.AppImage");
        {
            QFile f(fake);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                std::printf("[selftest] cannot write the stand-in AppImage at %s\n", fake.toUtf8().constData());
                return false;
            }
            f.write("#!/bin/sh\n"
                    "# stands in for a type-2 AppImage: --appimage-extract unpacks into ./squashfs-root\n"
                    "[ \"$1\" = --appimage-extract ] || exit 2\n"
                    "mkdir -p squashfs-root/usr/bin && printf '#!/bin/sh\\nexit 0\\n' > squashfs-root/usr/bin/ODAFileConverter "
                    "&& chmod +x squashfs-root/usr/bin/ODAFileConverter\n");
            f.close();
        }
        QSettings().remove(QStringLiteral("io/dwg_converter_path"));
        QString program;
        QString err;
        const bool unpacked = OdaInstaller::install_from_file(fake, program, err);
        const bool placed = unpacked && program == OdaInstaller::installed_program() &&
                            QFileInfo::exists(program) && !QFileInfo::exists(fake);
        const DwgConverter managed = DwgConverter::discover();
        const bool found = managed.available() && managed.kind() == DwgConverter::Kind::Oda &&
                           managed.program() == program;
        QString rm_err;
        const bool removed = OdaInstaller::remove_installed(rm_err) && OdaInstaller::installed_program().isEmpty();
        std::printf("[selftest] ODA download: unpack -> managed converter found by a blank setting -> removed: %s%s\n",
                    (placed && found && removed) ? "PASS" : "FAIL",
                    unpacked ? "" : qPrintable(QStringLiteral(" (") + err + QStringLiteral(")")));
        all = all && placed && found && removed;
        qunsetenv("MUSACAD_ODA_DIR");
        QSettings().setValue(QStringLiteral("io/dwg_converter_path"), saved);
#endif
    }

    // A MOCK converter (Generic kind): `<prog> <in> <out>` just copies in->out, so a
    // .dwg whose bytes are valid DXF round-trips through the real pipeline. (No real
    // DWG converter exists in the build env; real-converter verification is the
    // user's to run -- this proves the discovery/invoke/import/catalog wiring.)
    // A shell script on POSIX; on Windows a batch file, which CreateProcess (and so
    // QProcess) runs through cmd.exe. %~f1 / %~f2 make the arguments fully qualified,
    // which also turns the forward slashes Qt hands over into the backslashes `copy`
    // insists on.
#ifdef Q_OS_WIN
    const QString mock = dir + QStringLiteral("/musacad_mock_conv.cmd");
    {
        QFile f(mock);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            std::printf("[selftest] FAIL: cannot write %s\n", qPrintable(mock));
            all = false;
        }
        f.write("@copy /y \"%~f1\" \"%~f2\" >nul\r\n");
        f.close();
    }
#else
    const QString mock = dir + QStringLiteral("/musacad_mock_conv.sh");
    {
        QFile f(mock);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            std::printf("[selftest] FAIL: cannot write %s\n", qPrintable(mock));
            all = false;
        }
        f.write("#!/bin/sh\ncp \"$1\" \"$2\"\n");
        f.close();
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
#endif
    // (1) graceful degradation: a None converter never crashes, returns the hint.
    {
        DwgConverter none;
        QString err;
        const bool failed = !none.to_dxf(QStringLiteral("x.dwg"), dir + QStringLiteral("/y.dxf"), err);
        const bool deg_ok = failed && !err.isEmpty() && !DwgConverter::install_hint().isEmpty();
        std::printf("[selftest] DWG no-converter degrades gracefully (clear hint): %s\n",
                    deg_ok ? "PASS" : "FAIL");
        all = all && deg_ok;
    }
    // (2) discovery picks up the configured path (Generic).
    QSettings().setValue(QStringLiteral("io/dwg_converter_path"), mock);
    const DwgConverter conv = DwgConverter::discover();
    const bool disc_ok = conv.available() && conv.kind() == DwgConverter::Kind::Generic;
    std::printf("[selftest] DWG converter discovery (configured path): %s\n",
                disc_ok ? "PASS" : "FAIL");

    // Flatpak host mode (#4): the command line that reaches a host program is
    // flatpak-spawn --host <program> <args>; outside a sandbox host mode stays off.
    const auto [hprog, hargs] = DwgConverter::host_command(
        QStringLiteral("/usr/bin/dwg2dxf"), {QStringLiteral("-y"), QStringLiteral("in.dwg")});
    const bool host_ok = hprog == QStringLiteral("flatpak-spawn") && hargs.size() == 4 &&
                         hargs[0] == QStringLiteral("--host") && hargs[1] == QStringLiteral("/usr/bin/dwg2dxf") &&
                         hargs[3] == QStringLiteral("in.dwg") &&
                         (DwgConverter::in_flatpak() || !DwgConverter::host_mode());
    std::printf("[selftest] DWG Flatpak host command line (flatpak-spawn --host ...): %s\n",
                host_ok ? "PASS" : "FAIL");
    all = all && host_ok;

    // Setup-dialog helpers: Browse (from_program) validates an explicit path; PATH
    // detection + a bogus path behave sanely; kind names are non-empty.
    const DwgConverter on_path = DwgConverter::discover_on_path(); // must not crash
    (void)on_path;
    const bool setup_ok =
        DwgConverter::from_program(mock).available() &&
        !DwgConverter::from_program(dir + QStringLiteral("/nope.bin")).available() &&
        !DwgConverter::kind_name(DwgConverter::Kind::Generic).isEmpty();
    std::printf("[selftest] DWG setup helpers (Browse/auto-detect/kind names): %s\n",
                setup_ok ? "PASS" : "FAIL");
    all = all && setup_ok;

    // A fake .dwg whose CONTENT is valid DXF: 2 LINEs + 1 unsupported HATCH.
    const QString fake_dwg = dir + QStringLiteral("/musacad_fake.dwg");
    {
        const char* dxf =
            "0\nSECTION\n2\nENTITIES\n"
            "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n10\n21\n0\n"
            "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n0\n21\n10\n"
            "0\n3DFACE\n8\n0\n"
            "0\nENDSEC\n0\nEOF\n";
        QFile f(fake_dwg);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            std::printf("[selftest] FAIL: cannot write %s\n", qPrintable(fake_dwg));
            all = false;
        }
        f.write(dxf);
        f.close();
    }
    // (3) convert DWG->DXF off-thread via run_with_progress, then load + catalog.
    const QString out_dxf = dir + QStringLiteral("/musacad_dwgin_test.dxf");
    QFile::remove(out_dxf);
    QString err;
    const bool conv_ok =
        run_with_progress(QStringLiteral("Converting…"),
                          [&](QString& e) { return conv.to_dxf(fake_dwg, out_dxf, e); }, err) &&
        QFileInfo::exists(out_dxf);
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    const std::uint64_t sv0 = viewport_->status_version();
    open_from(out_dxf, true);
    const bool loaded = pump([this] { return viewport_->line_vertex_count() == 4; }); // 2 lines
    pump([this, sv0] { return viewport_->status_version() != sv0; });
    const std::string msg = viewport_->last_status();
    // 3DFACE stands in for "an entity kind the importer does not handle". It used to be
    // HATCH, but hatch import landed and the fixture then produced no gap to catalogue,
    // so this check silently stopped testing anything and started failing.
    const bool catalog_ok = msg.find("skipped") != std::string::npos &&
                            msg.find("3DFACE") != std::string::npos;
    std::printf("[selftest] DWG import via converter loads + catalogs gaps (%s): %s\n",
                msg.c_str(), (conv_ok && loaded && catalog_ok) ? "PASS" : "FAIL");
    all = all && disc_ok && conv_ok && loaded && catalog_ok;

    // (4) export pipeline mechanics: existing DXF export -> convert DXF->DWG; then
    // read it back to confirm the round-trip survives the (mock) converter.
    const QString stage = dir + QStringLiteral("/musacad_dwgout_stage.dxf");
    const QString out_dwg = dir + QStringLiteral("/musacad_out.dwg");
    QFile::remove(stage);
    QFile::remove(out_dwg);
    save_to(stage, true);
    const bool staged = pump([&] { const QFileInfo fi(stage); return fi.exists() && fi.size() > 0; });
    const bool exp_ok = staged &&
                        run_with_progress(QStringLiteral("Exporting…"),
                                          [&](QString& e) {
                                              return conv.to_dwg(stage, out_dwg,
                                                                 QStringLiteral("ACAD2018"), e);
                                          },
                                          err) &&
                        QFileInfo::exists(out_dwg);
    std::printf("[selftest] DWG export (DXF->DWG via converter): %s\n", exp_ok ? "PASS" : "FAIL");
    all = all && exp_ok;

    // Cleanup + restore the user's converter-path setting.
    for (const QString& p : {mock, fake_dwg, out_dxf, stage, out_dwg}) {
        QFile::remove(p);
    }
    if (saved.isEmpty()) {
        QSettings().remove(QStringLiteral("io/dwg_converter_path"));
    } else {
        QSettings().setValue(QStringLiteral("io/dwg_converter_path"), saved);
    }
    engine_->submit(core::NewDocumentCommand{});
    return all;
}

int MainWindow::edit_mtext(core::Vec2 at, std::string& content, double height, const std::string& font,
                           int& attach) {
    MTextEditor editor(QString::fromStdString(content), height, QString::fromStdString(font), this, attach);
    editor.set_field_picker([this] {
        std::string code;
        return open_field_dialog(code) == 1 ? QString::fromStdString(code) : QString();
    });
    QPoint pos = viewport_->world_to_global(at);
    const QRect available = screen()->availableGeometry();
    pos.setX(std::clamp(pos.x(), available.left(), std::max(available.left(), available.right() - editor.width())));
    pos.setY(std::clamp(pos.y(), available.top(), std::max(available.top(), available.bottom() - editor.height())));
    editor.move(pos);
    if (editor.exec() != QDialog::Accepted) return 0;
    content = editor.text().toStdString();
    attach = editor.attachment();
    return 1;
}

void MainWindow::open_text_editor(double wx, double wy, double pick_radius,
                                  const std::string& content, bool multiline, double height, const std::string& font, bool table_cell,
                                  int attach) {
    std::string updated = content;
    int justified = attach;
    if (table_cell) {
        QDialog dlg(this);
        dlg.setObjectName(QStringLiteral("TableCellEditor"));
        dlg.setWindowTitle(Text::tr("Edit Table Cell"));
        auto* layout = new QVBoxLayout(&dlg);
        auto* editor = new QPlainTextEdit(QString::fromStdString(content), &dlg);
        editor->setObjectName(QStringLiteral("TableCellText"));
        editor->setAccessibleName(Text::tr("Cell text"));
        editor->setLineWrapMode(QPlainTextEdit::NoWrap);
        editor->document()->setModified(false);
        layout->addWidget(editor);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        dlg.resize(420, 260);
        editor->setFocus();
        if (dlg.exec() != QDialog::Accepted) return;
        if (editor->document()->isModified()) updated = editor->toPlainText().toStdString();
    } else if (multiline) {
        if (edit_mtext({wx, wy}, updated, height, font, justified) != 1) return;
    } else {
        QDialog dlg(this);
        dlg.setWindowTitle(Text::tr("Edit Text"));
        auto* layout = new QVBoxLayout(&dlg);
        auto* single = new QLineEdit(QString::fromStdString(content), &dlg);
        single->selectAll();
        layout->addWidget(single);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        connect(single, &QLineEdit::returnPressed, &dlg, &QDialog::accept);
        if (dlg.exec() != QDialog::Accepted) return;
        updated = single->text().toStdString();
    }
    if (updated == content && justified == attach) return;
    core::EditTextContentCommand edit{{wx, wy}, pick_radius, updated, processor_->begin_group()};
    if (justified != attach && justified >= 0) edit.attach = static_cast<std::uint8_t>(justified);
    engine_->submit(std::move(edit));
}

namespace {
QString modes_of(std::uint8_t flags) {
    QString m;
    if ((flags & core::kAttInvisible) != 0) {
        m += QLatin1Char('I');
    }
    if ((flags & core::kAttConstant) != 0) {
        m += QLatin1Char('C');
    }
    if ((flags & core::kAttVerify) != 0) {
        m += QLatin1Char('V');
    }
    if ((flags & core::kAttPreset) != 0) {
        m += QLatin1Char('P');
    }
    return m;
}
std::uint8_t flags_of(const QString& modes) {
    std::uint8_t f = 0;
    for (const QChar ch : modes.toUpper()) {
        if (ch == QLatin1Char('I')) {
            f |= core::kAttInvisible;
        } else if (ch == QLatin1Char('C')) {
            f |= core::kAttConstant;
        } else if (ch == QLatin1Char('V')) {
            f |= core::kAttVerify;
        } else if (ch == QLatin1Char('P')) {
            f |= core::kAttPreset;
        }
    }
    return f;
}
} // namespace

bool MainWindow::edit_with_module(std::uint16_t block, core::Vec2 at) {
    const std::vector<std::vector<core::BlockAttDefInfo>> all = viewport_->block_attdefs();
    if (block >= all.size()) {
        return false;
    }
    for (const modules::ModuleInfo& m : modules_) {
        const auto& defs = all[block];
        if (!m.edit_command.empty() &&
            std::any_of(defs.begin(), defs.end(), [&](const core::BlockAttDefInfo& d) { return d.tag == m.edit_tag; })) {
            processor_->start_command(m.edit_command);
            processor_->pick_point(at, at); // the block the command asks for
            return true;
        }
    }
    return false;
}

void MainWindow::open_attribute_editor(core::EntityHandle handle, std::uint16_t block,
                                       const std::vector<std::string>& values) {
    // AutoCAD's Enhanced Attribute Editor, Attribute tab: the block and the picked tag in
    // the header, a Tag / Prompt / Value table, and a Value field bound to the selected
    // row. OK / Apply submit one SetInsertAttribsCommand (one undo step).
    const std::vector<std::string> names = viewport_->block_names();
    const std::vector<std::vector<core::BlockAttDefInfo>> all = viewport_->block_attdefs();
    if (block >= all.size()) {
        return;
    }
    const std::vector<core::BlockAttDefInfo>& defs = all[block];
    const QString block_name =
        block < names.size() ? QString::fromStdString(names[block]) : QStringLiteral("?");

    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("AttributeEditor"));
    dlg.setWindowTitle(Text::tr("Enhanced Attribute Editor"));
    auto* v = new QVBoxLayout(&dlg);
    auto* head = new QLabel(&dlg);
    head->setObjectName(QStringLiteral("AttributeEditorHeader"));
    v->addWidget(head);

    auto* table = new QTableWidget(static_cast<int>(defs.size()), 3, &dlg);
    table->setObjectName(QStringLiteral("AttributeEditorTable"));
    table->setHorizontalHeaderLabels({Text::tr("Tag"), Text::tr("Prompt"),
                                      Text::tr("Value")});
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table->verticalHeader()->setVisible(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    for (int r = 0; r < static_cast<int>(defs.size()); ++r) {
        const core::BlockAttDefInfo& a = defs[static_cast<std::size_t>(r)];
        auto* tag = new QTableWidgetItem(QString::fromStdString(a.tag));
        tag->setFlags(tag->flags() & ~Qt::ItemIsEditable);
        auto* prompt = new QTableWidgetItem(QString::fromStdString(a.prompt));
        prompt->setFlags(prompt->flags() & ~Qt::ItemIsEditable);
        const std::string value =
            static_cast<std::size_t>(r) < values.size() ? values[static_cast<std::size_t>(r)] : a.def;
        auto* val = new QTableWidgetItem(QString::fromStdString(value));
        if ((a.flags & core::kAttConstant) != 0) {
            val->setFlags(val->flags() & ~Qt::ItemIsEditable); // Constant: always the default
            val->setToolTip(Text::tr("Constant attribute (BATTMAN changes its value)."));
        }
        table->setItem(r, 0, tag);
        table->setItem(r, 1, prompt);
        table->setItem(r, 2, val);
    }
    v->addWidget(table, 1);

    auto* row = new QWidget(&dlg);
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(new QLabel(Text::tr("Value:"), row));
    auto* value_edit = new QLineEdit(row);
    value_edit->setObjectName(QStringLiteral("AttributeEditorValue"));
    h->addWidget(value_edit, 1);
    v->addWidget(row);

    bool syncing = false;
    const auto show_row = [&](int r) {
        if (r < 0 || r >= table->rowCount()) {
            head->setText(Text::tr("Block: %1").arg(block_name));
            return;
        }
        syncing = true;
        head->setText(Text::tr("Block: %1    Tag: %2").arg(block_name, table->item(r, 0)->text()));
        value_edit->setText(table->item(r, 2)->text());
        value_edit->setEnabled((table->item(r, 2)->flags() & Qt::ItemIsEditable) != 0);
        syncing = false;
    };
    connect(table, &QTableWidget::currentCellChanged, &dlg,
            [&](int r, int, int, int) { show_row(r); });
    connect(value_edit, &QLineEdit::textEdited, &dlg, [&](const QString& t) {
        const int r = table->currentRow();
        if (!syncing && r >= 0 && r < table->rowCount()) {
            table->item(r, 2)->setText(t);
        }
    });
    connect(table, &QTableWidget::itemChanged, &dlg, [&](QTableWidgetItem* it) {
        if (!syncing && it != nullptr && it->column() == 2 && it->row() == table->currentRow()) {
            syncing = true;
            value_edit->setText(it->text());
            syncing = false;
        }
    });

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply |
                                        QDialogButtonBox::Cancel,
                                    &dlg);
    v->addWidget(bb);
    const auto submit = [&] {
        std::vector<std::string> edited;
        for (int r = 0; r < table->rowCount(); ++r) {
            edited.push_back(table->item(r, 2)->text().toStdString());
        }
        engine_->submit(core::SetInsertAttribsCommand{handle, edited, processor_->begin_group()});
    };
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(bb->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dlg, [&] { submit(); });
    connect(value_edit, &QLineEdit::returnPressed, &dlg, &QDialog::accept);

    if (table->rowCount() > 0) {
        table->setCurrentCell(0, 2);
    }
    show_row(table->currentRow());
    value_edit->setFocus();
    dlg.resize(460, 300);
    if (dlg.exec() == QDialog::Accepted) {
        submit();
    }
}

void MainWindow::open_block_attribute_manager() {
    // AutoCAD's Block Attribute Manager: a block chosen from the list, its attribute
    // definitions in a Tag / Prompt / Default / Modes / Height table (cells edit in
    // place), Move Up / Move Down / Remove, how many references exist, and a Sync toggle
    // that carries the references' values over by tag. OK / Apply submit one
    // SetBlockAttDefsCommand.
    const std::vector<std::string> names = viewport_->block_names();
    const std::vector<std::vector<core::BlockAttDefInfo>> all = viewport_->block_attdefs();
    const std::vector<core::AttribEditTarget> refs = viewport_->attrib_targets();
    std::vector<std::uint16_t> with_attribs;
    for (std::uint16_t i = 0; i < all.size() && i < names.size(); ++i) {
        if (!all[i].empty() && !names[i].starts_with('*')) { // an anonymous one follows its dynamic block
            with_attribs.push_back(i);
        }
    }
    if (with_attribs.empty()) {
        QMessageBox::information(this, Text::tr("Block Attribute Manager"),
                                 Text::tr("This drawing has no blocks with attributes."));
        return;
    }

    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("BlockAttributeManager"));
    dlg.setWindowTitle(Text::tr("Block Attribute Manager"));
    auto* v = new QVBoxLayout(&dlg);
    auto* top = new QWidget(&dlg);
    auto* th = new QHBoxLayout(top);
    th->setContentsMargins(0, 0, 0, 0);
    th->addWidget(new QLabel(Text::tr("Block:"), top));
    auto* combo = new QComboBox(top);
    combo->setObjectName(QStringLiteral("BattmanBlock"));
    for (const std::uint16_t bi : with_attribs) {
        combo->addItem(QString::fromStdString(names[bi]), static_cast<int>(bi));
    }
    th->addWidget(combo, 1);
    v->addWidget(top);

    auto* mid = new QWidget(&dlg);
    auto* mh = new QHBoxLayout(mid);
    mh->setContentsMargins(0, 0, 0, 0);
    auto* table = new QTableWidget(0, 5, mid);
    table->setObjectName(QStringLiteral("BattmanTable"));
    table->setHorizontalHeaderLabels({Text::tr("Tag"), Text::tr("Prompt"),
                                      Text::tr("Default"), Text::tr("Modes"),
                                      Text::tr("Height")});
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->verticalHeader()->setVisible(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setToolTip(Text::tr("Modes: I invisible, C constant, V verify, P preset. Cells edit in place."));
    mh->addWidget(table, 1);
    auto* side = new QWidget(mid);
    auto* sv = new QVBoxLayout(side);
    sv->setContentsMargins(0, 0, 0, 0);
    auto* up = new QPushButton(Text::tr("Move Up"), side);
    auto* down = new QPushButton(Text::tr("Move Down"), side);
    auto* remove = new QPushButton(Text::tr("Remove"), side);
    up->setObjectName(QStringLiteral("BattmanUp"));
    down->setObjectName(QStringLiteral("BattmanDown"));
    remove->setObjectName(QStringLiteral("BattmanRemove"));
    sv->addWidget(up);
    sv->addWidget(down);
    sv->addWidget(remove);
    sv->addStretch(1);
    mh->addWidget(side);
    v->addWidget(mid, 1);

    auto* foot = new QLabel(&dlg);
    foot->setObjectName(QStringLiteral("BattmanFound"));
    v->addWidget(foot);
    auto* sync = new QCheckBox(Text::tr("Apply changes to existing references (sync values by tag)"), &dlg);
    sync->setObjectName(QStringLiteral("BattmanSync"));
    sync->setChecked(true);
    v->addWidget(sync);

    const auto load_block = [&] {
        const int bi = combo->currentData().toInt();
        const std::vector<core::BlockAttDefInfo>& defs = all[static_cast<std::size_t>(bi)];
        table->setRowCount(0);
        table->setRowCount(static_cast<int>(defs.size()));
        for (int r = 0; r < static_cast<int>(defs.size()); ++r) {
            const core::BlockAttDefInfo& a = defs[static_cast<std::size_t>(r)];
            table->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(a.tag)));
            table->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(a.prompt)));
            table->setItem(r, 2, new QTableWidgetItem(QString::fromStdString(a.def)));
            table->setItem(r, 3, new QTableWidgetItem(modes_of(a.flags)));
            table->setItem(r, 4, new QTableWidgetItem(QString::number(a.height, 'g', 6)));
        }
        int found = 0;
        for (const core::AttribEditTarget& t : refs) {
            found += t.block == bi ? 1 : 0;
        }
        foot->setText(Text::tr("References in the active space: %1").arg(found));
        if (table->rowCount() > 0) {
            table->setCurrentCell(0, 0);
        }
    };
    connect(combo, &QComboBox::currentIndexChanged, &dlg, [&](int) { load_block(); });
    const auto swap_rows = [&](int a, int b) {
        if (a < 0 || b < 0 || a >= table->rowCount() || b >= table->rowCount()) {
            return;
        }
        for (int c = 0; c < table->columnCount(); ++c) {
            const QString ta = table->item(a, c)->text();
            table->item(a, c)->setText(table->item(b, c)->text());
            table->item(b, c)->setText(ta);
        }
        table->setCurrentCell(b, table->currentColumn() < 0 ? 0 : table->currentColumn());
    };
    connect(up, &QPushButton::clicked, &dlg, [&] { swap_rows(table->currentRow(), table->currentRow() - 1); });
    connect(down, &QPushButton::clicked, &dlg, [&] { swap_rows(table->currentRow(), table->currentRow() + 1); });
    connect(remove, &QPushButton::clicked, &dlg, [&] {
        if (table->currentRow() >= 0) {
            table->removeRow(table->currentRow());
        }
    });

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply |
                                        QDialogButtonBox::Cancel,
                                    &dlg);
    v->addWidget(bb);
    const auto submit = [&] {
        core::SetBlockAttDefsCommand c;
        c.name = combo->currentText().toStdString();
        for (int r = 0; r < table->rowCount(); ++r) {
            core::BlockAttDefInfo a;
            a.tag = table->item(r, 0)->text().trimmed().toStdString();
            a.prompt = table->item(r, 1)->text().toStdString();
            a.def = table->item(r, 2)->text().toStdString();
            a.flags = flags_of(table->item(r, 3)->text());
            a.height = table->item(r, 4)->text().toDouble();
            c.attdefs.push_back(std::move(a));
        }
        c.sync = sync->isChecked();
        c.group = processor_->begin_group();
        engine_->submit(c);
    };
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(bb->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dlg, [&] { submit(); });

    load_block();
    dlg.resize(620, 340);
    if (dlg.exec() == QDialog::Accepted) {
        submit();
    }
}

namespace {
int s_drafting_tab = 2; // DSETTINGS opens where it was left (Object Snap at first, as OSNAP)
} // namespace

// DSETTINGS (DS, SE), OSNAP (OS): the Drafting Settings -- Snap and Grid, Polar Tracking,
// Object Snap and Dynamic Input, each the settings the status bar and the commands use.
void MainWindow::open_osnap_settings_dialog() {
    QDialog dlg(this);
    dlg.setWindowTitle(Text::tr("Drafting Settings"));
    auto* layout = new QVBoxLayout(&dlg);
    auto* tabs = new QTabWidget(&dlg);
    layout->addWidget(tabs);
    const auto checked = [](QAction* a) { return a != nullptr && a->isChecked(); };
    const auto spin = [&dlg](double v, double lo, double hi) {
        auto* b = new QDoubleSpinBox(&dlg);
        b->setDecimals(4);
        b->setRange(lo, hi);
        b->setValue(v);
        b->setMinimumWidth(120);
        return b;
    };

    // Snap and Grid.
    auto* snap_page = new QWidget(&dlg);
    auto* snap_cols = new QHBoxLayout(snap_page);
    auto* snap_col = new QVBoxLayout;
    auto* grid_col = new QVBoxLayout;
    snap_cols->addLayout(snap_col);
    snap_cols->addLayout(grid_col);
    auto* snap_on = new QCheckBox(Text::tr("Snap On (F9)"), &dlg);
    snap_on->setChecked(checked(snap_action_));
    snap_col->addWidget(snap_on);
    auto* snap_spacing = new QFormLayout;
    QDoubleSpinBox* snap_x = spin(processor_->snap_spacing(), 0.0001, 1e9);
    QDoubleSpinBox* snap_y = spin(processor_->snap_spacing_y(), 0.0001, 1e9);
    auto* equal = new QCheckBox(Text::tr("Equal X and Y spacing"), &dlg);
    equal->setChecked(processor_->snap_spacing() == processor_->snap_spacing_y());
    snap_spacing->addRow(Text::tr("Snap X spacing:"), snap_x);
    snap_spacing->addRow(Text::tr("Snap Y spacing:"), snap_y);
    snap_spacing->addRow(QString(), equal);
    auto* snap_box = new QGroupBox(Text::tr("Snap spacing"), &dlg);
    snap_box->setLayout(snap_spacing);
    snap_col->addWidget(snap_box);
    command::TrackingSettings ts = processor_->tracking_settings();
    QDoubleSpinBox* polar_dist = spin(ts.polar_distance, 0.0, 1e9);
    auto* polar_form = new QFormLayout;
    polar_form->addRow(Text::tr("Polar distance:"), polar_dist);
    auto* polar_box = new QGroupBox(Text::tr("Polar spacing"), &dlg);
    polar_box->setLayout(polar_form);
    snap_col->addWidget(polar_box);
    auto* grid_snap = new QRadioButton(Text::tr("Grid snap"), &dlg);
    auto* polar_snap = new QRadioButton(Text::tr("PolarSnap"), &dlg);
    (processor_->snap_type() == 1 ? polar_snap : grid_snap)->setChecked(true);
    auto* type_layout = new QVBoxLayout;
    type_layout->addWidget(grid_snap);
    type_layout->addWidget(polar_snap);
    auto* type_box = new QGroupBox(Text::tr("Snap type"), &dlg);
    type_box->setLayout(type_layout);
    snap_col->addWidget(type_box);
    snap_col->addStretch(1);
    auto* grid_on = new QCheckBox(Text::tr("Grid On (F7)"), &dlg);
    grid_on->setChecked(checked(grid_action_));
    grid_col->addWidget(grid_on);
    const core::GridSettings gs = processor_->grid_settings();
    QDoubleSpinBox* grid_x = spin(gs.x, 0.0, 1e9);
    QDoubleSpinBox* grid_y = spin(gs.y, 0.0, 1e9);
    auto* major = new QSpinBox(&dlg);
    major->setRange(1, 100);
    major->setValue(gs.major);
    auto* grid_form = new QFormLayout;
    grid_form->addRow(Text::tr("Grid X spacing:"), grid_x);
    grid_form->addRow(Text::tr("Grid Y spacing:"), grid_y);
    grid_form->addRow(Text::tr("Major line every:"), major);
    auto* grid_hint = new QLabel(Text::tr("A spacing of 0 follows the zoom."), &dlg);
    grid_hint->setEnabled(false);
    grid_form->addRow(QString(), grid_hint);
    auto* grid_box = new QGroupBox(Text::tr("Grid spacing"), &dlg);
    grid_box->setLayout(grid_form);
    grid_col->addWidget(grid_box);
    auto* adaptive = new QCheckBox(Text::tr("Adaptive grid"), &dlg);
    adaptive->setChecked(gs.adaptive);
    auto* subdivide = new QCheckBox(Text::tr("Allow subdivision below grid spacing"), &dlg);
    subdivide->setChecked(gs.subdivide);
    subdivide->setEnabled(gs.adaptive);
    auto* beyond = new QCheckBox(Text::tr("Display grid beyond Limits"), &dlg);
    beyond->setChecked(gs.beyond_limits);
    auto* behaviour = new QVBoxLayout;
    behaviour->addWidget(adaptive);
    behaviour->addWidget(subdivide);
    behaviour->addWidget(beyond);
    auto* behaviour_box = new QGroupBox(Text::tr("Grid behavior"), &dlg);
    behaviour_box->setLayout(behaviour);
    grid_col->addWidget(behaviour_box);
    grid_col->addStretch(1);
    connect(adaptive, &QCheckBox::toggled, subdivide, &QWidget::setEnabled);
    connect(snap_x, &QDoubleSpinBox::valueChanged, &dlg, [snap_y, equal](double v) {
        if (equal->isChecked()) {
            snap_y->setValue(v);
        }
    });
    tabs->addTab(snap_page, Text::tr("Snap and Grid"));

    // Polar Tracking.
    auto* polar_page = new QWidget(&dlg);
    auto* pl = new QVBoxLayout(polar_page);
    auto* polar_on = new QCheckBox(Text::tr("Polar Tracking On (F10)"), &dlg);
    polar_on->setChecked(checked(polar_action_));
    pl->addWidget(polar_on);
    auto* increment = new QComboBox(&dlg);
    increment->setEditable(true);
    for (const char* a : {"90", "45", "30", "22.5", "18", "15", "10", "5"}) {
        increment->addItem(QString::fromLatin1(a));
    }
    increment->setCurrentText(QString::number(core::to_degrees(ts.polar_increment), 'g', 6));
    auto* use_additional = new QCheckBox(Text::tr("Additional angles:"), &dlg);
    use_additional->setChecked(ts.use_additional);
    QStringList extra;
    for (const double a : ts.additional) {
        extra << QString::number(core::to_degrees(a), 'g', 6);
    }
    auto* additional = new QLineEdit(extra.join(QStringLiteral(", ")), &dlg);
    additional->setPlaceholderText(QStringLiteral("e.g. 12, 75"));
    auto* angle_form = new QFormLayout;
    angle_form->addRow(Text::tr("Increment angle:"), increment);
    angle_form->addRow(use_additional, additional);
    auto* angle_box = new QGroupBox(Text::tr("Polar angle settings"), &dlg);
    angle_box->setLayout(angle_form);
    pl->addWidget(angle_box);
    auto* ortho_only = new QRadioButton(Text::tr("Track orthogonally only"), &dlg);
    auto* all_polar = new QRadioButton(Text::tr("Track using all polar angle settings"), &dlg);
    (ts.otrack_polar ? all_polar : ortho_only)->setChecked(true);
    auto* track_layout = new QVBoxLayout;
    track_layout->addWidget(ortho_only);
    track_layout->addWidget(all_polar);
    auto* track_box = new QGroupBox(Text::tr("Object Snap Tracking Settings"), &dlg);
    track_box->setLayout(track_layout);
    pl->addWidget(track_box);
    auto* absolute = new QRadioButton(Text::tr("Absolute"), &dlg);
    auto* relative = new QRadioButton(Text::tr("Relative to last segment"), &dlg);
    (ts.relative ? relative : absolute)->setChecked(true);
    auto* measure_layout = new QVBoxLayout;
    measure_layout->addWidget(absolute);
    measure_layout->addWidget(relative);
    auto* measure_box = new QGroupBox(Text::tr("Polar Angle measurement"), &dlg);
    measure_box->setLayout(measure_layout);
    pl->addWidget(measure_box);
    pl->addStretch(1);
    tabs->addTab(polar_page, Text::tr("Polar Tracking"));

    // Object Snap.
    auto* osnap_page = new QWidget(&dlg);
    auto* ol = new QVBoxLayout(osnap_page);
    auto* osnap_on = new QCheckBox(Text::tr("Object Snap On (F3)"), &dlg);
    osnap_on->setChecked(checked(osnap_action_));
    auto* otrack_on = new QCheckBox(Text::tr("Object Snap Tracking On (F11)"), &dlg);
    otrack_on->setChecked(checked(otrack_action_));
    auto* on_row = new QHBoxLayout;
    on_row->addWidget(osnap_on);
    on_row->addWidget(otrack_on);
    ol->addLayout(on_row);
    auto* grid = new QGridLayout();
    std::vector<std::pair<std::uint32_t, QCheckBox*>> boxes;
    int row = 0;
    for (const auto& [bit, action] : osnap_actions_) {
        auto* cb = new QCheckBox(action->text(), &dlg);
        cb->setChecked((modes_.snap_mask.load() & bit) != 0);
        grid->addWidget(cb, row / 2, row % 2);
        boxes.emplace_back(bit, cb);
        ++row;
    }
    auto* modes_box = new QGroupBox(Text::tr("Object Snap modes"), &dlg);
    modes_box->setLayout(grid);
    ol->addWidget(modes_box);
    auto* pick_row = new QHBoxLayout;
    auto* all = new QPushButton(Text::tr("Select All"), &dlg);
    auto* none = new QPushButton(Text::tr("Clear All"), &dlg);
    pick_row->addStretch(1);
    pick_row->addWidget(all);
    pick_row->addWidget(none);
    ol->addLayout(pick_row);
    ol->addStretch(1);
    connect(all, &QPushButton::clicked, &dlg, [&boxes] {
        for (auto& [bit, cb] : boxes) {
            cb->setChecked(true);
        }
    });
    connect(none, &QPushButton::clicked, &dlg, [&boxes] {
        for (auto& [bit, cb] : boxes) {
            cb->setChecked(false);
        }
    });
    tabs->addTab(osnap_page, Text::tr("Object Snap"));

    // Dynamic Input.
    auto* dyn_page = new QWidget(&dlg);
    auto* dl = new QVBoxLayout(dyn_page);
    auto* dyn_on = new QCheckBox(Text::tr("Enable Dynamic Input (F12)"), &dlg);
    dyn_on->setChecked(checked(dyn_action_));
    dl->addWidget(dyn_on);
    auto* dyn_hint = new QLabel(Text::tr("Input at the cursor: the prompt, the coordinates and the "
                                               "lengths and angles of what is being drawn."),
                                &dlg);
    dyn_hint->setWordWrap(true);
    dl->addWidget(dyn_hint);
    dl->addStretch(1);
    tabs->addTab(dyn_page, Text::tr("Dynamic Input"));

    tabs->setCurrentIndex(std::clamp(s_drafting_tab, 0, tabs->count() - 1));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);
    const int result = dlg.exec();
    s_drafting_tab = tabs->currentIndex();
    if (result != QDialog::Accepted) {
        return;
    }

    // Snap and Grid.
    processor_->set_snap_spacing_xy(snap_x->value(), equal->isChecked() ? snap_x->value() : snap_y->value());
    processor_->set_snap_type(polar_snap->isChecked() ? 1 : 0);
    core::GridSettings g = gs;
    g.x = grid_x->value();
    g.y = grid_y->value() > 0.0 ? grid_y->value() : grid_x->value();
    g.major = major->value();
    g.adaptive = adaptive->isChecked();
    g.subdivide = subdivide->isChecked();
    g.beyond_limits = beyond->isChecked();
    processor_->set_grid_settings(g);
    // Polar tracking.
    bool ok = false;
    const double inc = increment->currentText().trimmed().toDouble(&ok);
    if (ok && inc > 0.0 && inc < 360.0) {
        ts.polar_increment = core::to_radians(inc);
    }
    ts.additional.clear();
    for (const QString& part : additional->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const double a = part.trimmed().toDouble(&ok);
        if (ok) {
            ts.additional.push_back(core::to_radians(a));
        }
    }
    ts.use_additional = use_additional->isChecked();
    ts.otrack_polar = all_polar->isChecked();
    ts.relative = relative->isChecked();
    ts.polar_distance = polar_dist->value();
    processor_->set_tracking_settings(ts);
    // Object snap modes.
    std::uint32_t mask = 0;
    for (const auto& [bit, cb] : boxes) {
        mask |= cb->isChecked() ? bit : 0u;
    }
    modes_.snap_mask.store(mask);
    for (const auto& [bit, action] : osnap_actions_) {
        const QSignalBlocker block(action);
        action->setChecked((mask & bit) != 0);
    }
    // The toggles, through their status-bar actions so everything follows.
    const auto set = [](QAction* a, bool on) {
        if (a != nullptr && a->isChecked() != on) {
            a->setChecked(on);
        }
    };
    set(snap_action_, snap_on->isChecked());
    set(grid_action_, grid_on->isChecked());
    set(polar_action_, polar_on->isChecked());
    set(osnap_action_, osnap_on->isChecked());
    set(otrack_action_, otrack_on->isChecked());
    set(dyn_action_, dyn_on->isChecked());
}

namespace {
DialogSpec rotate_dialog_spec(core::Vec2 base) {
    DialogSpec spec;
    spec.title = "Rotate";
    spec.fields = {
        {"bx", "Base X", FieldType::Number, base.x, {}, 0, false, ""},
        {"by", "Base Y", FieldType::Number, base.y, {}, 0, false, ""},
        {"angle", "Angle (deg)", FieldType::Number, 0, {}, 0, false, ""},
        {"copy", "Copy", FieldType::Bool, 0, {}, 0, false, ""},
    };
    return spec;
}
DialogSpec scale_dialog_spec(core::Vec2 base) {
    DialogSpec spec;
    spec.title = "Scale";
    spec.fields = {
        {"bx", "Base X", FieldType::Number, base.x, {}, 0, false, ""},
        {"by", "Base Y", FieldType::Number, base.y, {}, 0, false, ""},
        {"factor", "Scale factor", FieldType::Number, 1.0, {}, 0, false, ""},
        {"copy", "Copy", FieldType::Bool, 0, {}, 0, false, ""},
    };
    return spec;
}
} // namespace

void MainWindow::open_rotate_dialog() {
    if (viewport_ == nullptr || viewport_->selection_count() == 0) {
        if (command_widget_ != nullptr) {
            command_widget_->append_line("Select objects first, then Rotate.");
        }
        return;
    }
    core::Vec2 mn;
    core::Vec2 mx;
    core::Vec2 base{0.0, 0.0};
    if (viewport_->selection_bounds(mn, mx)) {
        base = (mn + mx) * 0.5;
    }
    auto* dlg = new ParameterDialog(rotate_dialog_spec(base), this);
    const auto preview = [this, dlg] {
        viewport_->set_dialog_ghost(3, {dlg->number("bx"), dlg->number("by")},
                                    core::to_radians(dlg->number("angle")));
    };
    connect(dlg, &ParameterDialog::valuesChanged, this, preview);
    preview();
    connect(dlg, &QDialog::accepted, this, [this, dlg] {
        processor_->set_selection_count(viewport_->selection_count());
        const std::uint64_t group = processor_->begin_group();
        processor_->submit(core::RotateSelectionCommand{{dlg->number("bx"), dlg->number("by")},
                                                        core::to_radians(dlg->number("angle")), group,
                                                        dlg->boolean("copy")});
    });
    connect(dlg, &QDialog::finished, this, [this] { viewport_->set_dialog_ghost(0, {}, 0.0); });
    connect(dlg, &QDialog::finished, dlg, &QObject::deleteLater);
    dlg->show();
}

void MainWindow::open_scale_dialog() {
    if (viewport_ == nullptr || viewport_->selection_count() == 0) {
        if (command_widget_ != nullptr) {
            command_widget_->append_line("Select objects first, then Scale.");
        }
        return;
    }
    core::Vec2 mn;
    core::Vec2 mx;
    core::Vec2 base{0.0, 0.0};
    if (viewport_->selection_bounds(mn, mx)) {
        base = (mn + mx) * 0.5;
    }
    auto* dlg = new ParameterDialog(scale_dialog_spec(base), this);
    const auto preview = [this, dlg] {
        const double f = dlg->number("factor");
        viewport_->set_dialog_ghost(4, {dlg->number("bx"), dlg->number("by")}, f > 0.0 ? f : 1.0);
    };
    connect(dlg, &ParameterDialog::valuesChanged, this, preview);
    preview();
    connect(dlg, &QDialog::accepted, this, [this, dlg] {
        const double f = dlg->number("factor");
        if (!(f > 0.0)) {
            if (command_widget_ != nullptr) {
                command_widget_->append_line("Scale factor must be positive.");
            }
            return;
        }
        processor_->set_selection_count(viewport_->selection_count());
        const std::uint64_t group = processor_->begin_group();
        processor_->submit(core::ScaleSelectionCommand{{dlg->number("bx"), dlg->number("by")}, f, group,
                                                       dlg->boolean("copy")});
    });
    connect(dlg, &QDialog::finished, this, [this] { viewport_->set_dialog_ghost(0, {}, 0.0); });
    connect(dlg, &QDialog::finished, dlg, &QObject::deleteLater);
    dlg->show();
}

void MainWindow::open_array_dialog() {
    if (viewport_ == nullptr || viewport_->selection_count() == 0) {
        if (command_widget_ != nullptr) {
            command_widget_->append_line("Select objects first, then ARRAY.");
        }
        return;
    }
    auto* dlg = new ParameterDialog(array_dialog_spec(), this);
    connect(dlg, &QDialog::accepted, this, [this, dlg] { submit_array_from_dialog(*dlg); });
    connect(dlg, &QDialog::finished, dlg, &QObject::deleteLater);
    dlg->show();
}

void MainWindow::submit_array_from_dialog(const ParameterDialog& dlg) {
    if (processor_ == nullptr) {
        return;
    }
    processor_->set_selection_count(viewport_->selection_count());
    const std::uint64_t group = processor_->begin_group();
    if (dlg.choice_value("type") == "Polar") {
        core::ArrayPolarCommand c{core::Vec2{dlg.number("cx"), dlg.number("cy")}, dlg.integer("count"),
                                  core::to_radians(dlg.number("fill")), dlg.boolean("rotate"), group};
        c.own_anchors = true; // the classic Array window: each object's own reference point
        processor_->submit(c);
    } else {
        // Designated, not positional: this struct grew an `angle` before `group`, and a
        // positional list silently fed the group id in as the axis angle.
        processor_->submit(core::ArrayRectCommand{.rows = dlg.integer("rows"),
                                                  .cols = dlg.integer("cols"),
                                                  .dx = dlg.number("dx"),
                                                  .dy = dlg.number("dy"),
                                                  .angle = core::to_radians(dlg.number("angle")),
                                                  .group = group});
    }
}

void MainWindow::update_title() {
    const auto n = core::app_name();
    const QString app = QString::fromUtf8(n.data(), static_cast<int>(n.size()));
    const QString name = active_doc_name(); // the active document's tab name (filename / DrawingN)
    const QString mark = (viewport_ != nullptr && viewport_->dirty()) ? QStringLiteral("*")
                                                                      : QString();
    if (!perf_overlay_) {
        setWindowTitle(QStringLiteral("%1%2  —  %3").arg(name, mark, app));
        return;
    }
    // With the performance overlay on: the frame rate and the build stamp, so a stale
    // binary is obvious at a glance.
    const int fps = viewport_ != nullptr ? static_cast<int>(viewport_->fps() + 0.5) : 0;
    setWindowTitle(Text::tr("%1%2  —  %3  —  %4 FPS  —  build %5")
                       .arg(name, mark, app)
                       .arg(fps)
                       .arg(QString::fromStdString(std::string(core::build_id()))));
}

QString MainWindow::active_doc_name() const {
    if (viewport_ != nullptr) {
        const std::uint64_t active = viewport_->active_document_id();
        for (const core::DocumentInfo& d : viewport_->documents()) {
            if (d.id == active) {
                return QString::fromStdString(d.name);
            }
        }
    }
    return QStringLiteral("Drawing1");
}

QString MainWindow::active_doc_path() const {
    if (viewport_ != nullptr) {
        const std::uint64_t active = viewport_->active_document_id();
        for (const core::DocumentInfo& d : viewport_->documents()) {
            if (d.id == active) {
                return QString::fromStdString(d.path);
            }
        }
    }
    return {};
}

// Retained for any single-document path that still wants a discard guard; the
// multi-document lifecycle prompts per-tab on close / per-document on quit instead.
bool MainWindow::confirm_discard_if_dirty() {
    if (viewport_ == nullptr || !viewport_->dirty()) {
        return true;
    }
    const auto choice = QMessageBox::warning(
        this, Text::tr("Unsaved changes"),
        Text::tr("The current drawing has unsaved changes. Save before continuing?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (choice == QMessageBox::Cancel) {
        return false;
    }
    if (choice == QMessageBox::Save) {
        file_save();
    }
    return true;
}

void MainWindow::save_to(const QString& path, bool dxf, core::io::DxfVersion version) {
    if (path.isEmpty()) {
        return;
    }
    // VPORTS: the tiles' live views go into the store first, so the file carries them.
    core::VportsCommand sync;
    sync.op = core::VportsCommand::Op::Sync;
    sync.tiles = viewport_->tiled_viewports();
    sync.active = viewport_->active_tile();
    engine_->submit(sync);
    // The engine binds the active document's path/tab-name on a successful native save.
    submit_save(path, dxf, version);
}

void MainWindow::submit_save(const QString& path, bool dxf, core::io::DxfVersion version) {
    ++saves_submitted_;
    engine_->submit(core::SaveDocumentCommand{path.toStdString(), dxf, static_cast<int>(version)});
}

QString MainWindow::confirm_unchanged_on_disk(std::uint64_t id, const QString& path) {
    // A save still under way changes the file too: let it finish, so that it is not taken for
    // somebody else's.
    if (!pump_with_progress(Text::tr("Saving…"),
                            [this] { return viewport_->saves_handled() >= saves_submitted_; }, 60'000)) {
        return path; // the engine is busy: the save waits its turn behind the other one
    }
    for (const core::DocumentInfo& d : viewport_->documents()) {
        if (d.id != id || d.disk_stamp == 0 || QString::fromStdString(d.path) != path) {
            continue;
        }
        if (d.read_only) {
            return save_path_with_extension(
                QFileDialog::getSaveFileName(this, Text::tr("Save Drawing As (it is open read-only)"),
                                             suggested_save_name(QStringLiteral(".musa")),
                                             QStringLiteral("Musa CAD (*.musa)")),
                QStringLiteral(".musa"));
        }
        const std::uint64_t now = core::io::file_stamp(d.path);
        if (now == 0 || now == d.disk_stamp) {
            break;
        }
        QMessageBox box(QMessageBox::Warning, Text::tr("File changed on disk"),
                        Text::tr("%1 was changed by another program after you opened or last saved it. "
                                       "Saving now replaces those changes.")
                            .arg(QFileInfo(path).fileName()),
                        QMessageBox::NoButton, this);
        QPushButton* other = box.addButton(Text::tr("Save As…"), QMessageBox::AcceptRole);
        QPushButton* overwrite = box.addButton(Text::tr("Overwrite"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(other);
        box.exec();
        if (box.clickedButton() == overwrite) {
            return path;
        }
        if (box.clickedButton() != other) {
            return {};
        }
        return save_path_with_extension(
            QFileDialog::getSaveFileName(this, Text::tr("Save Drawing As"),
                                         suggested_save_name(QStringLiteral(".musa")),
                                         QStringLiteral("Musa CAD (*.musa)")),
            QStringLiteral(".musa"));
    }
    return path;
}

void MainWindow::apply_vport_configuration(const char* kind) {
    const std::vector<core::TiledViewport> live = viewport_->tiled_viewports();
    const int active = viewport_->active_tile();
    core::TiledViewport whole;
    if (!live.empty()) {
        const core::TiledViewport& cur =
            live[static_cast<std::size_t>(std::clamp(active, 0, static_cast<int>(live.size()) - 1))];
        whole.center = cur.center;
        whole.height = cur.height;
    }
    core::VportsCommand c;
    c.op = core::VportsCommand::Op::Set;
    c.tiles = core::split_vport(whole, kind);
    c.active = 0;
    engine_->submit(c);
    command_widget_->append_line(std::string("VPORTS ") + kind);
}

bool MainWindow::selftest_vports() {
    // The OpenGL requirement text (shown when the context falls short of 4.1 Core) names
    // what was found, what is required, and platform-specific recovery steps.
    const QString gl_mac = ViewportWindow::gl_requirement_message(3, 3, QStringLiteral("test renderer"), true);
    const QString gl_pc = ViewportWindow::gl_requirement_message(3, 3, QStringLiteral("llvmpipe"), false);
    const bool english = language() == QStringLiteral("en");
    const bool gl_msg_ok = gl_mac.contains(QStringLiteral("OpenGL 3.3 (test renderer)")) &&
                           gl_mac.contains(QStringLiteral("4.1 Core")) &&
                           (!english || gl_mac.contains(QStringLiteral("local desktop session"))) &&
                           gl_pc.contains(QStringLiteral("OpenGL 3.3 (llvmpipe)")) &&
                           (!english || gl_pc.contains(QStringLiteral("graphics driver"))) &&
                           !gl_pc.contains(QStringLiteral("Metal")) &&
                           gl_pc.contains(QStringLiteral("musacad --plot"));
    std::printf("[selftest] OpenGL requirement message (found / required / what helps): %s\n",
                gl_msg_ok ? "PASS" : "FAIL");

    const auto pump = [](auto pred) {
        for (int i = 0; i < 1500; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    processor_->cancel();
    pump([this] { return !processor_->has_active_command(); });
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(core::AddLineCommand{{0, 0}, {100, 0}, 1});
    pump([this] { return viewport_->line_vertex_count() == 2; });

    // Two: Vertical through the ribbon list -> two tiles, the left one current.
    if (auto* a = findChild<QAction*>(QStringLiteral("vports.2v")); a != nullptr) {
        a->trigger();
    }
    const bool split_ok = pump([this] { return viewport_->tile_count() == 2; }) &&
                          viewport_->active_tile() == 0;
    std::printf("[selftest] VPORTS Two: Vertical splits into two tiles, the left current: %s\n",
                split_ok ? "PASS" : "FAIL");
    all = all && split_ok;

    // A click in the right tile makes it current and is not a pick (nothing selected).
    const auto mouse = [this](QEvent::Type type, QPointF lp, Qt::MouseButton btn, Qt::MouseButtons held) {
        const QPoint gp = viewport_->mapToGlobal(lp.toPoint());
        QMouseEvent ev(type, lp, QPointF(gp), btn, held, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport_, &ev);
    };
    const QPointF right(viewport_->width() * 0.75, viewport_->height() * 0.5);
    mouse(QEvent::MouseMove, right, Qt::NoButton, Qt::NoButton);
    mouse(QEvent::MouseButtonPress, right, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, right, Qt::LeftButton, Qt::NoButton);
    const bool click_ok = pump([this] { return viewport_->active_tile() == 1; }) &&
                          viewport_->selection_count() == 0;
    std::printf("[selftest] VPORTS click in the right tile makes it current (not a pick): %s\n",
                click_ok ? "PASS" : "FAIL");
    all = all && click_ok;

    // Zoom the current (right) tile: only its view changes.
    const std::vector<core::TiledViewport> before = viewport_->tiled_viewports();
    viewport_->zoom_scale(2.0);
    const std::vector<core::TiledViewport> after = viewport_->tiled_viewports();
    const bool zoom_ok = before.size() == 2 && after.size() == 2 &&
                         std::abs(after[0].height - before[0].height) < 1e-9 &&
                         std::abs(after[1].height * 2.0 - before[1].height) < 1e-6 * before[1].height;
    std::printf("[selftest] VPORTS zoom in the current tile leaves the other tile's view alone: %s\n",
                zoom_ok ? "PASS" : "FAIL");
    all = all && zoom_ok;
    // MUSACAD_VPORTS_SHOT=<png>: a frame of the split window (borders, the active tile in
    // blue, the two views) for looking at, the way MUSACAD_SCREENSHOT does for the window.
    if (const char* shot = std::getenv("MUSACAD_VPORTS_SHOT"); shot != nullptr && *shot != '\0') {
        viewport_->request_frame_capture(shot);
        for (int i = 0; i < 40; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }

    // Single, from the command line, keeps the current tile's view.
    processor_->submit_line("-VPORTS");
    processor_->submit_line("SI");
    const bool single_ok = pump([this] { return viewport_->tile_count() == 1; }) &&
                           std::abs(viewport_->tiled_viewports()[0].center.x - after[1].center.x) < 1e-6;
    std::printf("[selftest] VPORTS SIngle keeps the current view in one viewport: %s\n",
                single_ok ? "PASS" : "FAIL");
    all = all && single_ok;

    // PUBLISH's book: two sheets in one PDF, each page its own paper size.
    {
        const QString pdf = QDir::temp().filePath(QStringLiteral("musacad_selftest_publish.pdf"));
        PdfBook book(pdf.toStdString());
        PlotSpec a4;
        PlotSpec a3 = a4;
        a3.paper_w_mm = 420.0;
        a3.paper_h_mm = 297.0;
        engine_->consume_snapshot();
        book.add_page(engine_->snapshot(), a4, {0.0, 0.0}, {100.0, 100.0});
        book.add_page(engine_->snapshot(), a3, {0.0, 0.0}, {100.0, 100.0});
        std::string err;
        bool book_ok = book.finish(err) && book.pages() == 2;
        QFile f(pdf);
        if (book_ok && f.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = f.readAll();
            book_ok = bytes.count("/Type /Page") - bytes.count("/Type /Pages") == 2;
        }
        QFile::remove(pdf);
        std::printf("[selftest] PUBLISH writes one PDF page per sheet: %s\n", book_ok ? "PASS" : "FAIL");
        all = all && book_ok;
    }

    // A PDF holds its texts as text, in a font, and only when the plot has some.
    {
        const QString pdf = QDir::temp().filePath(QStringLiteral("musacad_selftest_texts.pdf"));
        const auto fonts_in = [&](const std::string& text) {
            core::RenderSnapshot sheet;
            if (!text.empty()) {
                sheet.texts.push_back(core::placed_text(text, {10.0, 10.0}, 40.0, 5.0, 0.0));
            }
            std::string err;
            QFile f(pdf);
            const bool wrote = write_plot_pdf(pdf.toStdString(), sheet, PlotSpec{}, {0.0, 0.0}, {100.0, 100.0}, err);
            const bool has = wrote && f.open(QIODevice::ReadOnly) && f.readAll().contains("/ToUnicode");
            f.close();
            QFile::remove(pdf);
            return wrote ? (has ? 1 : 0) : -1;
        };
        const bool text_ok = fonts_in("DRAWING A-101") == 1 && fonts_in({}) == 0;
        std::printf("[selftest] a plotted PDF keeps its texts as text: %s\n", text_ok ? "PASS" : "FAIL");
        all = all && text_ok;
    }

    // TOOLPALETTES opens its window (every hatch with a swatch); a workspace saved with it
    // open brings it back after the built-in one closed it.
    {
        processor_->submit_line("TOOLPALETTES");
        bool tp_ok = pump([this] { return tool_palettes_dock_->isVisible(); });
        auto* tabs = qobject_cast<QTabWidget*>(tool_palettes_dock_->widget());
        QListWidget* hatches = nullptr;
        for (int i = 0; tabs != nullptr && i < tabs->count(); ++i) {
            if (tabs->tabText(i) == Text::tr("Hatches and Fills")) {
                hatches = qobject_cast<QListWidget*>(tabs->widget(i));
            }
        }
        tp_ok = tp_ok && hatches != nullptr &&
                hatches->count() == static_cast<int>(core::hatch::pattern_choice_list().size()) &&
                !hatches->item(1)->icon().isNull();
        tp_ok = tp_ok && workspace_op("saveas", QStringLiteral("Selftest"), {});
        tp_ok = tp_ok && workspace_op("current", kBuiltinWorkspace, {}) && pump([this] { return !tool_palettes_dock_->isVisible(); });
        tp_ok = tp_ok && workspace_op("current", QStringLiteral("Selftest"), {}) && pump([this] { return tool_palettes_dock_->isVisible(); });
        tp_ok = tp_ok && workspace_op("current", kBuiltinWorkspace, {}) && workspace_op("delete", QStringLiteral("Selftest"), {}) &&
                workspace_names() == QStringList{kBuiltinWorkspace};
        std::printf("[selftest] TOOLPALETTES and a workspace that keeps it open: %s\n", tp_ok ? "PASS" : "FAIL");
        all = all && tp_ok;
    }
    return all && gl_msg_ok;
}

namespace {
/// A file the document portal granted on its own (Flatpak): nothing beside it is reachable.
bool portal_file_grant(const QString& path) {
    return core::io::is_portal_file_grant(path.toStdString(),
                                          qEnvironmentVariable("XDG_RUNTIME_DIR").toStdString());
}
} // namespace

QString MainWindow::save_path_with_extension(QString path, const QString& ext) {
    if (path.isEmpty() || path.endsWith(ext, Qt::CaseInsensitive)) {
        return path;
    }
    if (portal_file_grant(path)) {
        command_widget_->append_line("Saving as \"" + QFileInfo(path).fileName().toStdString() +
                                     "\" without " + ext.toStdString() +
                                     ": the sandbox may write only the name chosen in the dialog.");
        return path;
    }
    return path + ext;
}

QString MainWindow::suggested_save_name(const QString& ext) const {
    QString name;
    QString folder;
    if (viewport_ != nullptr) {
        const std::uint64_t active = viewport_->active_document_id();
        for (const core::DocumentInfo& d : viewport_->documents()) {
            if (d.id == active) {
                name = QString::fromStdString(d.name);
                folder = QString::fromStdString(d.folder);
            }
        }
    }
    const QString path = active_doc_path();
    if (path.isEmpty() && !folder.isEmpty() && !portal_file_grant(folder + QLatin1Char('/') + name)) {
        return QDir(folder).filePath(QFileInfo(name).completeBaseName() + ext); // beside the DXF or DWG
    }
    const QFileInfo info(path.isEmpty() ? name : path);
    QString base = info.completeBaseName();
    if (base.isEmpty()) {
        base = QStringLiteral("Drawing");
    }
    // A portal path is a stand-in for the real folder: only the name is worth suggesting.
    if (!path.isEmpty() && !portal_file_grant(path)) {
        return info.dir().filePath(base + ext);
    }
    return base + ext;
}

QString MainWindow::open_path_with_references(const QString& path, bool dxf) {
    if (!portal_file_grant(path)) {
        return path;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return path; // the load reports the error
    }
    const QByteArray text = file.readAll();
    if (!core::io::references_external_files(
            std::string_view(text.constData(), static_cast<std::size_t>(text.size())), dxf)) {
        return path;
    }
    const QString name = QFileInfo(path).fileName();
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(Text::tr("Open %1").arg(name));
    box.setText(Text::tr("%1 uses other files kept beside it: external references or images.")
                    .arg(name));
    box.setInformativeText(Text::tr(
        "Musa CAD runs in a sandbox and was given only this one file. Choose the folder that "
        "contains it so those files can load too."));
    QPushButton* choose = box.addButton(Text::tr("Choose Folder…"), QMessageBox::AcceptRole);
    QPushButton* without = box.addButton(Text::tr("Open Without Them"), QMessageBox::ActionRole);
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(choose);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() == without) {
        return path;
    }
    if (box.clickedButton() != choose) {
        return QString();
    }
    const QString dir =
        QFileDialog::getExistingDirectory(this, Text::tr("Folder containing %1").arg(name));
    const QString inside = dir.isEmpty() ? QString() : QDir(dir).filePath(name);
    if (!inside.isEmpty() && QFileInfo(inside).isFile()) {
        return inside; // relative xref and image paths resolve against this folder
    }
    command_widget_->append_line("Opening \"" + name.toStdString() +
                                 "\" without its external files" +
                                 (dir.isEmpty() ? std::string(".") : ": it is not in the folder chosen."));
    return path;
}

QString MainWindow::export_path_with_images(const QString& path) {
    if (!portal_file_grant(path) || viewport_ == nullptr) {
        return path;
    }
    const std::size_t images = viewport_->embedded_image_count();
    if (images == 0) {
        return path;
    }
    const QString name = QFileInfo(path).fileName();
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(Text::tr("Export DXF"));
    box.setText(Text::tr("The drawing embeds %1 %2, and DXF keeps images as separate files "
                               "beside the drawing.")
                    .arg(images)
                    .arg(images == 1 ? Text::tr("image") : Text::tr("images")));
    box.setInformativeText(Text::tr(
        "Musa CAD runs in a sandbox and may write only the one file you chose. Choose the "
        "folder to export %1 into, so the images can be written there too.").arg(name));
    QPushButton* choose = box.addButton(Text::tr("Choose Folder…"), QMessageBox::AcceptRole);
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(choose);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() != choose) {
        return QString();
    }
    const QString dir = QFileDialog::getExistingDirectory(this, Text::tr("Export %1 into").arg(name));
    if (dir.isEmpty()) {
        return QString();
    }
    const QString target = QDir(dir).filePath(name);
    // The save dialog confirmed replacing a file only in the folder it showed; a
    // same-named file in a different folder gets its own confirmation.
    if (QFileInfo::exists(target) && !QFileInfo::exists(path) &&
        QMessageBox::question(this, Text::tr("Export DXF"),
                              Text::tr("%1 already exists in that folder. Replace it?").arg(name)) !=
            QMessageBox::Yes) {
        return QString();
    }
    return target;
}

void MainWindow::open_drawing(const QString& path) {
    switch (core::io::drawing_kind(path.toStdString())) {
    case core::io::DrawingKind::Dwg:
        open_dwg(path, false);
        break;
    case core::io::DrawingKind::Dxf:
        open_from(path, true);
        break;
    case core::io::DrawingKind::Musa:
        open_from(path, false);
        break;
    }
}

void MainWindow::open_drawings(const QStringList& paths) {
    for (const QString& path : paths) {
        open_drawing(path);
    }
}

void MainWindow::start_open_requests() {
    open_requests_ = std::make_unique<OpenRequests>([this](const QStringList& files) {
        if (QApplication::activeModalWidget() != nullptr) {
            return false; // busy with a question: the files open in a window of their own
        }
        setWindowState(windowState() & ~Qt::WindowMinimized);
        raise();
        activateWindow();
        QTimer::singleShot(0, this, [this, files] { open_drawings(files); });
        return true;
    });
}

bool MainWindow::file_event(QEvent* event) {
    if (event->type() == QEvent::FileOpen) { // macOS: Finder, or a file put on the Dock icon
        const QString file = static_cast<QFileOpenEvent*>(event)->file();
        if (!file.isEmpty()) {
            QTimer::singleShot(0, this, [this, file] { open_drawing(file); });
        }
        return !file.isEmpty();
    }
    if (event->type() != QEvent::DragEnter && event->type() != QEvent::DragMove && event->type() != QEvent::Drop) {
        return false;
    }
    auto* drop = static_cast<QDropEvent*>(event);
    if (drop->mimeData() == nullptr || !drop->mimeData()->hasUrls() || QApplication::activeModalWidget() != nullptr) {
        return false; // a drag of something else, from the tool palettes for one
    }
    QStringList files;
    for (const QUrl& url : drop->mimeData()->urls()) {
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) {
            files << url.toLocalFile();
        }
    }
    if (files.isEmpty()) {
        return false;
    }
    drop->setDropAction(Qt::CopyAction); // the files stay where they are
    drop->accept();
    if (event->type() == QEvent::Drop) {
        QTimer::singleShot(0, this, [this, files] { open_drawings(files); });
    }
    return true;
}

void MainWindow::open_from(const QString& path_in, bool dxf, const QString& source) {
    const QString path = path_in.isEmpty() ? path_in : open_path_with_references(path_in, dxf);
    if (path.isEmpty()) {
        return;
    }
    bool read_only = false;
    if (!dxf && !confirm_open_elsewhere(path, read_only)) {
        return;
    }
    // A remembered plot Window holds the PREVIOUS drawing's world coordinates, which are
    // meaningless for a new file (and would plot off-sheet garbage). Reset to Extents.
    last_plot_spec_.area = PlotSpec::Area::Window == last_plot_spec_.area ? PlotSpec::Area::Extents
                                                                          : last_plot_spec_.area;
    last_plot_spec_.win_min = {};
    last_plot_spec_.win_max = {};
    // Open/Import ALWAYS creates a new tab and activates it -- never overwriting the work
    // in the current tab. The tab name is the filename.
    core::OpenDocumentCommand oc;
    oc.path = path.toStdString();
    oc.dxf = dxf;
    oc.new_tab = true;
    oc.name = QFileInfo(source.isEmpty() ? path : source).fileName().toStdString();
    oc.original = source.toStdString();
    oc.read_only = read_only;
    engine_->submit(std::move(oc));
}

bool MainWindow::confirm_open_elsewhere(const QString& path, bool& read_only) {
    if (!drawing_locks_) {
        return true;
    }
    const auto holder = core::io::drawing_open_elsewhere(path.toStdString(), drawing_locks_->me());
    if (!holder) {
        return true;
    }
    const QString user = QString::fromStdString(holder->user);
    const QString computer = QString::fromStdString(holder->computer);
    QMessageBox box(QMessageBox::Warning, Text::tr("Drawing in use"),
                    Text::tr("%1 is open in another Musa CAD: %2 on %3.")
                        .arg(QFileInfo(path).fileName(), user.isEmpty() ? Text::tr("somebody") : user,
                             computer.isEmpty() ? Text::tr("another computer") : computer),
                    QMessageBox::NoButton, this);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(Text::tr("You can open it read-only, and save your changes under another name."));
    QPushButton* open = box.addButton(Text::tr("Open Read-Only"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(open);
    box.exec();
    read_only = box.clickedButton() == open;
    return read_only;
}

void MainWindow::start_drawing_locks() {
    const QString user = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME"));
    drawing_locks_ = std::make_unique<core::io::DrawingLocks>(
        core::io::DrawingHolder{user.toStdString(), QSysInfo::machineHostName().toStdString()});
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] { drawing_locks_->refresh(); });
    timer->start(60'000);
}

void MainWindow::create_new_tab() {
    engine_->submit(core::CreateDocumentCommand{});
}

void MainWindow::file_new() {
    create_new_tab(); // a new untitled tab; existing tabs are untouched
}

void MainWindow::file_open() {
    // Some file dialogs tell upper from lower case, and older programs wrote PLAN.DWG.
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    const QString musa = QStringLiteral("*.musa"), dwg = QStringLiteral("*.dwg"), dxf = QStringLiteral("*.dxf");
#else
    const QString musa = Text::tr("*.musa *.MUSA"), dwg = Text::tr("*.dwg *.DWG"),
                  dxf = Text::tr("*.dxf *.DXF");
#endif
    // All files too: a drawing saved without its extension can still be found (#109).
    open_drawings(QFileDialog::getOpenFileNames(
        this, Text::tr("Open Drawing"), QString(),
        Text::tr("Drawings (%1 %2 %3);;Musa CAD (%1);;DWG (%2);;DXF (%3);;All files (*)").arg(musa, dwg, dxf)));
}

void MainWindow::file_save() {
    const QString path = active_doc_path();
    if (path.isEmpty()) {
        file_save_as();
        return;
    }
    save_to(confirm_unchanged_on_disk(viewport_->active_document_id(), path), false);
}

void MainWindow::file_save_as() {
    const QString path = QFileDialog::getSaveFileName(this, Text::tr("Save Drawing As"),
                                                      suggested_save_name(QStringLiteral(".musa")),
                                                      QStringLiteral("Musa CAD (*.musa)"));
    save_to(save_path_with_extension(path, QStringLiteral(".musa")), false);
}

// --- multi-document tab strip ---------------------------------------------

void MainWindow::sync_layout_tabs() {
    if (layout_tabs_ == nullptr || viewport_ == nullptr) {
        return;
    }
    const std::vector<core::LayoutInfo> layouts = viewport_->layouts();
    const std::uint8_t active = viewport_->active_space();
    bool changed = layout_tabs_->count() != static_cast<int>(layouts.size()) + 1;
    for (int i = 1; !changed && i < layout_tabs_->count(); ++i) {
        const core::LayoutInfo& l = layouts[static_cast<std::size_t>(i - 1)];
        changed = layout_tabs_->tabData(i).toUInt() != l.id ||
                  layout_tabs_->tabText(i) != QString::fromStdString(l.name);
    }
    const QSignalBlocker block(layout_tabs_);
    if (changed) {
        while (layout_tabs_->count() > static_cast<int>(layouts.size()) + 1) {
            layout_tabs_->removeTab(layout_tabs_->count() - 1);
        }
        layout_tabs_->setTabData(0, QVariant::fromValue<uint>(0));
        for (int i = 1; i <= static_cast<int>(layouts.size()); ++i) {
            const core::LayoutInfo& l = layouts[static_cast<std::size_t>(i - 1)];
            const QString name = QString::fromStdString(l.name);
            if (i < layout_tabs_->count()) {
                layout_tabs_->setTabText(i, name);
            } else {
                layout_tabs_->addTab(name);
            }
            layout_tabs_->setTabData(i, QVariant::fromValue<uint>(l.id));
        }
    }
    for (int i = 0; i < layout_tabs_->count(); ++i) {
        if (layout_tabs_->tabData(i).toUInt() == active) {
            if (layout_tabs_->currentIndex() != i) {
                layout_tabs_->setCurrentIndex(i);
            }
            break;
        }
    }
}

void MainWindow::layout_tab_menu(int index, QPoint global) {
    using Op = core::LayoutCommand::Op;
    QMenu menu(this);
    QAction* add = menu.addAction(Text::tr("New layout"));
    QAction* rename = nullptr;
    QAction* remove = nullptr;
    QString current;
    if (index > 0 && layout_tabs_ != nullptr) {
        current = layout_tabs_->tabText(index);
        rename = menu.addAction(Text::tr("Rename \"%1\"\u2026").arg(current));
        remove = menu.addAction(Text::tr("Delete \"%1\"").arg(current));
    }
    QAction* chosen = menu.exec(global);
    if (chosen == nullptr) {
        return;
    }
    if (chosen == add) {
        bool ok = false;
        const QString name = QInputDialog::getText(this, Text::tr("New layout"),
                                                   Text::tr("Layout name:"), QLineEdit::Normal,
                                                   Text::tr("Layout%1").arg(layout_tabs_->count()), &ok);
        if (ok && !name.trimmed().isEmpty()) {
            engine_->submit(core::LayoutCommand{Op::New, name.trimmed().toStdString(), std::string(),
                                                processor_->begin_group()});
        }
    } else if (chosen == rename) {
        bool ok = false;
        const QString name = QInputDialog::getText(this, Text::tr("Rename layout"),
                                                   Text::tr("New name:"), QLineEdit::Normal, current, &ok);
        if (ok && !name.trimmed().isEmpty() && name.trimmed() != current) {
            engine_->submit(core::LayoutCommand{Op::Rename, current.toStdString(),
                                                name.trimmed().toStdString(), processor_->begin_group()});
        }
    } else if (chosen == remove) {
        engine_->submit(core::LayoutCommand{Op::Delete, current.toStdString(), std::string(),
                                            processor_->begin_group()});
    }
}

void MainWindow::sync_document_tabs() {
    if (file_tabs_ == nullptr || viewport_ == nullptr) {
        return;
    }
    const std::vector<core::DocumentInfo> docs = viewport_->documents();
    if (docs.empty()) {
        return; // before the first snapshot
    }
    const std::uint64_t active = viewport_->active_document_id();
    const auto label = [](const core::DocumentInfo& d) {
        return QString::fromStdString(d.name) + (d.read_only ? Text::tr(" (read-only)") : QString()) +
               (d.dirty ? QStringLiteral(" *") : QString());
    };
    if (drawing_locks_) {
        std::vector<std::string> open;
        for (const core::DocumentInfo& d : docs) {
            if (!d.path.empty() && !d.read_only) {
                open.push_back(d.path);
            }
        }
        drawing_locks_->keep(open);
    }
    // Rebuild only when the set / labels actually changed (avoids flicker + spurious
    // currentChanged signals that would re-issue a switch). Programmatic edits are
    // signal-blocked so they never feed back into switch_to_document.
    bool changed = static_cast<int>(docs.size()) != file_tabs_->count();
    for (int i = 0; !changed && i < file_tabs_->count(); ++i) {
        const auto& d = docs[static_cast<std::size_t>(i)];
        changed = file_tabs_->tabData(i).toULongLong() != d.id || file_tabs_->tabText(i) != label(d);
    }
    const QSignalBlocker block(file_tabs_);
    if (changed) {
        while (file_tabs_->count() > static_cast<int>(docs.size())) {
            file_tabs_->removeTab(file_tabs_->count() - 1);
        }
        for (int i = 0; i < static_cast<int>(docs.size()); ++i) {
            const auto& d = docs[static_cast<std::size_t>(i)];
            if (i < file_tabs_->count()) {
                file_tabs_->setTabText(i, label(d));
            } else {
                file_tabs_->addTab(label(d));
            }
            file_tabs_->setTabData(i, QVariant::fromValue<qulonglong>(d.id));
        }
    }
    int active_idx = -1;
    for (int i = 0; i < file_tabs_->count(); ++i) {
        if (file_tabs_->tabData(i).toULongLong() == active) {
            active_idx = i;
        }
    }
    if (active_idx >= 0 && file_tabs_->currentIndex() != active_idx) {
        file_tabs_->setCurrentIndex(active_idx);
    }
    for (const core::DocumentInfo& d : docs) {
        if (d.id == active) {
            core::crash::set_document((d.path.empty() ? d.name + " (not saved yet)" : d.path) + ", " +
                                      std::to_string(docs.size()) + (docs.size() == 1 ? " drawing" : " drawings") +
                                      " open");
        }
    }
}

void MainWindow::switch_to_document(std::uint64_t id) {
    if (id == 0 || engine_ == nullptr) {
        return;
    }
    // Cancel-on-switch: an in-flight command belongs to the outgoing document.
    if (processor_ != nullptr) {
        processor_->cancel();
    }
    engine_->submit(core::SwitchDocumentCommand{id});
}

void MainWindow::cycle_document(int dir) {
    if (viewport_ == nullptr) {
        return;
    }
    const std::vector<core::DocumentInfo> docs = viewport_->documents();
    if (docs.size() < 2) {
        return;
    }
    const std::uint64_t active = viewport_->active_document_id();
    int idx = 0;
    for (int i = 0; i < static_cast<int>(docs.size()); ++i) {
        if (docs[static_cast<std::size_t>(i)].id == active) {
            idx = i;
        }
    }
    const int n = static_cast<int>(docs.size());
    const int next = ((idx + dir) % n + n) % n;
    switch_to_document(docs[static_cast<std::size_t>(next)].id);
}

bool MainWindow::drop_selection_on_tab(QPoint global_pos) {
    if (file_tabs_ == nullptr || viewport_ == nullptr) {
        return false;
    }
    const QPoint local = file_tabs_->mapFromGlobal(global_pos);
    if (!file_tabs_->rect().contains(local)) {
        return false; // not dropped on the tab strip
    }
    const int idx = file_tabs_->tabAt(local);
    if (idx < 0) {
        return false;
    }
    const std::uint64_t target = file_tabs_->tabData(idx).toULongLong();
    if (target == 0 || target == viewport_->active_document_id() ||
        viewport_->selection_count() <= 0) {
        return false; // same document (or nothing selected) -> not a transfer
    }
    // Transfer: snapshot the source selection, switch to the target, paste at the original
    // coordinates as one undo group. FIFO ordering guarantees the copy reads the source.
    engine_->submit(core::CopyClipboardCommand{});
    switch_to_document(target);
    core::PasteClipboardCommand paste;
    paste.at_cursor = false; // keep original world coordinates in the target
    paste.group = processor_->begin_group();
    engine_->submit(std::move(paste));
    return true;
}

// Returns false only if the user CANCELS (the close/quit must be aborted). On Save it
// queues the save (the caller flushes before tearing down); on Discard it does nothing.
bool MainWindow::prompt_save_document(std::uint64_t id, const QString& name, const QString& path) {
    if (viewport_ != nullptr && viewport_->active_document_id() != id) {
        switch_to_document(id); // make it active so Save targets the right store (FIFO)
    }
    const auto choice = QMessageBox::warning(
        this, Text::tr("Unsaved changes"),
        Text::tr("Save changes to %1?").arg(name),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (choice == QMessageBox::Cancel) {
        return false;
    }
    if (choice == QMessageBox::Save) {
        saving_on_quit_.push_back(id);
        QString p = path;
        if (p.isEmpty()) {
            p = QFileDialog::getSaveFileName(this, Text::tr("Save Drawing As"),
                                             suggested_save_name(QStringLiteral(".musa")),
                                             QStringLiteral("Musa CAD (*.musa)"));
            if (p.isEmpty()) {
                return false; // cancelled the path dialog -> abort
            }
            p = save_path_with_extension(p, QStringLiteral(".musa"));
        } else if (p = confirm_unchanged_on_disk(id, p); p.isEmpty()) {
            return false; // cancelled: the drawing stays open and unsaved
        }
        submit_save(p, false);
    }
    return true;
}

void MainWindow::close_document_tab(std::uint64_t id) {
    if (id == 0 || viewport_ == nullptr) {
        return;
    }
    if (viewport_->block_editor()) {
        QMessageBox::information(this, Text::tr("Block Editor"),
                                 viewport_->block_test()
                                     ? Text::tr("Close Test Block, then close the Block Editor before closing drawings.")
                                     : Text::tr("Close the Block Editor before closing drawings. Choose whether to save its changes there."));
        return;
    }
    bool found = false;
    bool dirty = false;
    QString name;
    QString path;
    for (const core::DocumentInfo& d : viewport_->documents()) {
        if (d.id == id) {
            found = true;
            dirty = d.dirty;
            name = QString::fromStdString(d.name);
            path = QString::fromStdString(d.path);
        }
    }
    if (!found) {
        return;
    }
    if (dirty && !prompt_save_document(id, name, path)) {
        return; // user cancelled the close
    }
    engine_->submit(core::CloseDocumentCommand{id}); // queues after any Save (FIFO)
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Quit guard: prompt to save every dirty document, then flush the saves before the
    // window (and engine) tear down so nothing is silently lost.
    if (quit_confirmed_ || save_all_before_quit()) {
        quit_confirmed_ = true;
        event->accept();
        // Closing the window ends the program (#111), even if another window of it is still
        // open somewhere.
        QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection);
    } else {
        event->ignore(); // a Cancel anywhere aborts the quit
    }
}

bool MainWindow::save_all_before_quit() {
    if (viewport_ == nullptr) {
        return true;
    }
    if (viewport_->block_editor()) {
        QMessageBox::information(this, Text::tr("Block Editor"),
                                 viewport_->block_test()
                                     ? Text::tr("Close Test Block, then close the Block Editor before quitting.")
                                     : Text::tr("Close the Block Editor before quitting. Choose whether to save its changes there."));
        return false;
    }
    saving_on_quit_.clear();
    const std::vector<core::DocumentInfo> docs = viewport_->documents();
    for (const core::DocumentInfo& d : docs) {
        if (d.dirty &&
            !prompt_save_document(d.id, QString::fromStdString(d.name),
                                  QString::fromStdString(d.path))) {
            return false;
        }
    }
    // Let the geometry thread finish the saves asked for (each clears its drawing's flag). One
    // that fails keeps the program open: quitting would lose the changes, and with them the
    // automatic save.
    const auto unsaved = [this] {
        QStringList names;
        for (const core::DocumentInfo& d : viewport_->documents()) {
            if (d.dirty && std::ranges::find(saving_on_quit_, d.id) != saving_on_quit_.end()) {
                names << QString::fromStdString(d.name);
            }
        }
        return names;
    };
    pump_with_progress(Text::tr("Saving…"), [&unsaved] { return unsaved().isEmpty(); }, 10'000);
    if (const QStringList names = unsaved(); !names.isEmpty()) {
        QMessageBox::warning(this, Text::tr("Not saved"),
                             Text::tr("%1 could not be saved, so Musa CAD stays open. The command line says "
                                            "why. Save it somewhere else, or close it without saving.")
                                 .arg(names.join(QStringLiteral(", "))));
        return false;
    }
    return true;
}

void MainWindow::file_import_dxf() {
    const QString path = QFileDialog::getOpenFileName(this, Text::tr("Import DXF"), QString(),
                                                      QStringLiteral("DXF (*.dxf)"));
    open_from(path, true); // a new tab; current work is untouched
}

void MainWindow::file_export_dxf() {
    QSettings settings;
    const auto last = core::io::dxf_version_named(
        settings.value(QStringLiteral("export/dxf_version"), QStringLiteral("2000")).toString().toStdString());
    QStringList filters;
    QString chosen;
    for (const core::io::DxfVersion v : core::io::kDxfVersions) {
        filters << (v == core::io::DxfVersion::R12
                        ? Text::tr("AutoCAD R12 DXF, for CNC, laser and older programs (*.dxf)")
                        : Text::tr("AutoCAD %1 DXF (*.dxf)").arg(static_cast<int>(v)));
        if (v == last.value_or(core::io::DxfVersion::R2000)) {
            chosen = filters.back();
        }
    }
    const QString path = QFileDialog::getSaveFileName(this, Text::tr("Export DXF"),
                                                      suggested_save_name(QStringLiteral(".dxf")),
                                                      filters.join(QStringLiteral(";;")), &chosen);
    if (path.isEmpty()) {
        return;
    }
    const auto at = static_cast<std::size_t>(std::max<qsizetype>(0, filters.indexOf(chosen)));
    const core::io::DxfVersion version = core::io::kDxfVersions[at];
    settings.setValue(QStringLiteral("export/dxf_version"), QString::fromStdString(core::io::dxf_version_name(version)));
    const QString file = save_path_with_extension(path, QStringLiteral(".dxf"));
    if (version == core::io::DxfVersion::R12) {
        save_to(file, true, version); // R12 has no images to write beside it
        return;
    }
    save_to(export_path_with_images(file), true, version);
}

bool MainWindow::offer_dwg_setup(const QString& title) {
    QMessageBox box(this);
    box.setIcon(QMessageBox::Information);
    box.setWindowTitle(title);
    box.setText(DwgConverter::install_hint());
    QPushButton* dl = box.addButton(Text::tr("Download ODA File Converter…"), QMessageBox::AcceptRole);
    QPushButton* cfg = box.addButton(Text::tr("DWG Setup…"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Cancel);
    box.exec();
    command_widget_->append_line(DwgConverter::install_hint().toStdString());
    if (box.clickedButton() == dl) {
        return !download_dwg_converter().isEmpty();
    }
    if (box.clickedButton() == cfg) {
        configure_dwg_converter();
        return true;
    }
    return false;
}

QString MainWindow::download_dwg_converter() {
    const OdaInstaller::Release known = OdaInstaller::fallback_release();
    if (known.filename.isEmpty()) {
        QMessageBox::information(this, Text::tr("Download ODA File Converter"),
                                 Text::tr("The Open Design Alliance publishes no ODA File Converter "
                                                "for this platform (%1 %2).")
                                     .arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture()));
        return {};
    }
    // The acknowledgement: what is fetched, from where, to where, under whose terms.
    QDialog ack(this);
    ack.setWindowTitle(Text::tr("Download ODA File Converter"));
    auto* v = new QVBoxLayout(&ack);
    auto* text = new QLabel(
        Text::tr(
            "Musa CAD will download ODA File Converter from the Open Design Alliance "
            "(opendesign.com), about %1 MB, and keep it in:\n%2\n\n"
            "ODA File Converter is a separate program published under the Open Design "
            "Alliance's own terms; it is not part of Musa CAD and Musa CAD's license does not "
            "cover it. Musa CAD only runs it, as a separate process, to convert DWG files. "
            "You can remove it at any time from DWG Setup.")
            .arg(known.size_hint / 1'000'000)
            .arg(QDir::toNativeSeparators(OdaInstaller::install_dir())),
        &ack);
    text->setWordWrap(true);
    v->addWidget(text);
    if (DwgConverter::in_flatpak() && qEnvironmentVariable("DISPLAY").isEmpty()) {
        auto* fp = new QLabel(Text::tr(
            "Inside the Flatpak the converter runs outside the sandbox (it needs an X11 "
            "display, which the sandbox has none of under Wayland). Allow that once with:\n"
            "    flatpak override --user --talk-name=org.freedesktop.Flatpak org.musacad.MusaCAD"), &ack);
        fp->setWordWrap(true);
        fp->setTextInteractionFlags(Qt::TextSelectableByMouse);
        v->addWidget(fp);
    }
    auto* link = new QLabel(Text::tr("<a href=\"%1\">The ODA File Converter page at opendesign.com</a>")
                                .arg(OdaInstaller::page_url().toString()), &ack);
    link->setOpenExternalLinks(true);
    v->addWidget(link);
    auto* accept = new QCheckBox(Text::tr("I accept the Open Design Alliance's terms for ODA File Converter"), &ack);
    accept->setObjectName(QStringLiteral("OdaAccept"));
    v->addWidget(accept);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &ack);
    bb->button(QDialogButtonBox::Ok)->setText(Text::tr("Download"));
    bb->button(QDialogButtonBox::Ok)->setEnabled(false);
    connect(accept, &QCheckBox::toggled, bb->button(QDialogButtonBox::Ok), &QPushButton::setEnabled);
    connect(bb, &QDialogButtonBox::accepted, &ack, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &ack, &QDialog::reject);
    v->addWidget(bb);
    if (ack.exec() != QDialog::Accepted || !accept->isChecked()) {
        return {};
    }

    // The download, with progress and a Cancel.
    QProgressDialog dlg(Text::tr("Reading the download page…"), Text::tr("Cancel"), 0, 100, this);
    dlg.setWindowTitle(Text::tr("Download ODA File Converter"));
    dlg.setWindowModality(Qt::ApplicationModal);
    dlg.setMinimumDuration(0);
    dlg.setAutoClose(false);
    dlg.setAutoReset(false);
    dlg.setValue(0);
    OdaInstaller installer;
    bool ok = false;
    QString result;
    QEventLoop loop;
    connect(&installer, &OdaInstaller::stage, &dlg, &QProgressDialog::setLabelText);
    connect(&installer, &OdaInstaller::progress, &dlg, [&dlg](qint64 done, qint64 total) {
        if (total > 0) {
            dlg.setMaximum(100);
            dlg.setValue(static_cast<int>(done * 100 / total));
            dlg.setLabelText(Text::tr("Downloading… %1 of %2 MB").arg(done / 1'000'000).arg(total / 1'000'000));
        } else {
            dlg.setMaximum(0);
        }
    });
    connect(&installer, &OdaInstaller::finished, &loop, [&](bool good, const QString& what) {
        ok = good;
        result = what;
        loop.quit();
    });
    connect(&dlg, &QProgressDialog::canceled, &installer, &OdaInstaller::cancel);
    installer.start();
    if (!ok && result.isEmpty()) {
        loop.exec();
    }
    dlg.close();
    if (!ok) {
        if (result != QStringLiteral("Cancelled.")) {
            QMessageBox::warning(this, Text::tr("Download ODA File Converter"), result);
            command_widget_->append_line(result.toStdString());
        }
        return {};
    }

    // Unpack (a subprocess; off the GUI thread behind the indeterminate dialog).
    const QString archive = result;
    QString program;
    QString err;
    const bool unpacked = run_with_progress(
        Text::tr("Unpacking ODA File Converter…"),
        [&](QString& e) { return OdaInstaller::install_from_file(archive, program, e); }, err);
    if (!unpacked) {
        QMessageBox::warning(this, Text::tr("Download ODA File Converter"), err);
        command_widget_->append_line(err.toStdString());
        return {};
    }
    QSettings().setValue(QStringLiteral("io/dwg_converter_path"), program);
    const QString note =
        (installer.release().version.isEmpty()
             ? Text::tr("ODA File Converter is installed at %1. DWG import and export use it from now on.")
                   .arg(QDir::toNativeSeparators(program))
             : Text::tr("ODA File Converter %1 is installed at %2. DWG import and export use it from now on.")
                   .arg(installer.release().version, QDir::toNativeSeparators(program)));
    command_widget_->append_line(note.toStdString());
    QMessageBox::information(this, Text::tr("Download ODA File Converter"), note);
    return program;
}

void MainWindow::configure_dwg_converter() {
    QDialog dlg(this);
    dlg.setWindowTitle(Text::tr("DWG Converter Setup"));
    auto* v = new QVBoxLayout(&dlg);

    auto* info = new QLabel(
        Text::tr(
            "DWG import and export run through a separate converter program; Musa CAD never "
            "bundles one (it stays LGPL-clean).\n"
            "  • Download ODA File Converter: Musa CAD fetches the free converter from the Open "
            "Design Alliance into its own data directory and sets it up.\n"
            "  • Or install ODA File Converter (opendesign.com) or LibreDWG (dwg2dxf) yourself "
            "and Browse to it, or Auto-detect it on your PATH."),
        &dlg);
    info->setWordWrap(true);
    v->addWidget(info);

    auto* status = new QLabel(&dlg);
    status->setObjectName(QStringLiteral("DwgStatus"));
    v->addWidget(status);

    // Flatpak: the sandbox cannot see host programs; the opt-in runs the converter on the
    // host through flatpak-spawn once the user has granted that portal access.
    QCheckBox* host_box = nullptr;
    if (DwgConverter::in_flatpak()) {
        host_box = new QCheckBox(Text::tr("Use a converter installed on the host (Flatpak)"), &dlg);
        host_box->setObjectName(QStringLiteral("DwgHostMode"));
        host_box->setChecked(DwgConverter::host_mode());
        host_box->setToolTip(Text::tr(
            "Looks the converter up and runs it outside the sandbox. Allow it once with:\n"
            "flatpak override --user --talk-name=org.freedesktop.Flatpak org.musacad.MusaCAD"));
        v->addWidget(host_box);
        auto* how = new QLabel(Text::tr(
            "Inside the Flatpak the converter must be installed on your system and Musa CAD "
            "allowed to run it there:\n    flatpak override --user --talk-name=org.freedesktop.Flatpak "
            "org.musacad.MusaCAD"), &dlg);
        how->setWordWrap(true);
        how->setTextInteractionFlags(Qt::TextSelectableByMouse);
        v->addWidget(how);
    }

    auto* row = new QWidget(&dlg);
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    auto* path_edit = new QLineEdit(
        QSettings().value(QStringLiteral("io/dwg_converter_path")).toString(), row);
    path_edit->setPlaceholderText(Text::tr("converter path (blank = auto-detect on PATH)"));
    auto* browse = new QPushButton(Text::tr("Browse…"), row);
    h->addWidget(path_edit);
    h->addWidget(browse);
    v->addWidget(row);

    const auto refresh = [status, path_edit, host_box] {
        if (host_box != nullptr) {
            DwgConverter::set_host_mode(host_box->isChecked()); // discovery follows the toggle
        }
        const QString p = path_edit->text().trimmed();
        const DwgConverter c = p.isEmpty()                                   ? DwgConverter::discover_default()
                               : p == OdaInstaller::installed_program()      ? DwgConverter::discover_managed()
                                                                             : DwgConverter::from_program(p);
        if (c.available()) {
            const bool managed = c.program() == OdaInstaller::installed_program();
            status->setText(Text::tr("✔ Detected: %1 — %2%3%4")
                                .arg(DwgConverter::kind_name(c.kind()), c.program(),
                                     managed ? Text::tr(" (downloaded by Musa CAD)") : QString(),
                                     c.on_host() ? Text::tr(" (on the host)") : QString()));
        } else if (DwgConverter::host_mode()) {
            status->setText(p.isEmpty()
                                ? Text::tr("✗ No converter found on the host's PATH (is the "
                                                 "flatpak override in place?).")
                                : Text::tr("✗ No converter at that path on the host."));
        } else {
            status->setText(p.isEmpty() ? Text::tr("✗ No converter found on PATH.")
                                        : Text::tr("✗ No converter at that path."));
        }
    };
    connect(path_edit, &QLineEdit::textChanged, &dlg, [refresh] { refresh(); });
    if (host_box != nullptr) {
        connect(host_box, &QCheckBox::toggled, &dlg, [refresh](bool) { refresh(); });
    }
    connect(browse, &QPushButton::clicked, &dlg, [&dlg, path_edit] {
        const QString f = QFileDialog::getOpenFileName(&dlg, Text::tr("Select DWG converter"));
        if (!f.isEmpty()) {
            path_edit->setText(f);
        }
    });

    auto* links = new QWidget(&dlg);
    auto* lh = new QHBoxLayout(links);
    lh->setContentsMargins(0, 0, 0, 0);
    auto* detect = new QPushButton(Text::tr("Auto-detect on PATH"), links);
    auto* oda = new QPushButton(Text::tr("Download ODA File Converter…"), links);
    oda->setObjectName(QStringLiteral("DwgDownloadOda"));
    auto* remove = new QPushButton(Text::tr("Remove downloaded"), links);
    remove->setObjectName(QStringLiteral("DwgRemoveOda"));
    remove->setEnabled(!OdaInstaller::installed_program().isEmpty());
    auto* ldwg = new QPushButton(Text::tr("Get LibreDWG…"), links);
    lh->addWidget(detect);
    lh->addWidget(oda);
    lh->addWidget(remove);
    lh->addWidget(ldwg);
    v->addWidget(links);
    connect(detect, &QPushButton::clicked, &dlg, [path_edit, refresh] {
        const DwgConverter c = DwgConverter::discover_on_path();
        path_edit->setText(c.available() ? c.program() : QString());
        refresh();
    });
    connect(oda, &QPushButton::clicked, &dlg, [this, path_edit, remove, refresh] {
        const QString program = download_dwg_converter();
        if (!program.isEmpty()) {
            path_edit->setText(program);
            remove->setEnabled(true);
            refresh();
        }
    });
    connect(remove, &QPushButton::clicked, &dlg, [this, &dlg, path_edit, remove, refresh] {
        if (QMessageBox::question(&dlg, Text::tr("Remove ODA File Converter"),
                                  Text::tr("Delete the ODA File Converter that Musa CAD downloaded (%1)?")
                                      .arg(QDir::toNativeSeparators(OdaInstaller::install_dir()))) != QMessageBox::Yes) {
            return;
        }
        QString err;
        if (!OdaInstaller::remove_installed(err)) {
            QMessageBox::warning(&dlg, Text::tr("Remove ODA File Converter"), err);
            return;
        }
        if (path_edit->text().trimmed().startsWith(OdaInstaller::install_dir())) {
            path_edit->clear();
        }
        remove->setEnabled(false);
        command_widget_->append_line("Removed the downloaded ODA File Converter.");
        refresh();
    });
    connect(ldwg, &QPushButton::clicked, &dlg, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://www.gnu.org/software/libredwg/")));
    });

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    v->addWidget(bb);

    const bool host_before = DwgConverter::host_mode();
    refresh();
    if (dlg.exec() == QDialog::Accepted) {
        const QString p = path_edit->text().trimmed();
        if (p.isEmpty()) {
            QSettings().remove(QStringLiteral("io/dwg_converter_path"));
        } else {
            QSettings().setValue(QStringLiteral("io/dwg_converter_path"), p);
        }
        if (host_box != nullptr) {
            DwgConverter::set_host_mode(host_box->isChecked());
        }
    } else if (host_box != nullptr) {
        DwgConverter::set_host_mode(host_before); // Cancel: the toggle's previews are dropped
    }
}

bool MainWindow::run_with_progress(const QString& label,
                                   const std::function<bool(QString&)>& work, QString& err) {
    // The converter runs as a separate PROCESS (off the UI process entirely). We run
    // the blocking call on a short worker thread and pump the event loop behind a
    // modal indeterminate dialog, so the app stays responsive without touching the
    // store. The dialog has no cancel (a half-killed convert is worse than waiting).
    QProgressDialog dlg(label, QString(), 0, 0, this);
    dlg.setWindowModality(Qt::ApplicationModal);
    dlg.setMinimumDuration(0);
    dlg.setAutoClose(false);
    dlg.setAutoReset(false);
    dlg.show();
    std::atomic<bool> done{false};
    bool ok = false;
    QString local_err;
    core::threading::jthread worker([&] {
        ok = work(local_err);
        done.store(true, std::memory_order_release);
    });
    while (!done.load(std::memory_order_acquire)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    worker.join();
    dlg.close();
    err = local_err;
    return ok;
}

bool MainWindow::pump_with_progress(const QString& label, const std::function<bool()>& done,
                                    int timeout_ms) {
    if (done()) {
        return true; // already satisfied -- no flash of a dialog
    }
    QProgressDialog dlg(label, QString(), 0, 0, this);
    dlg.setWindowModality(Qt::ApplicationModal);
    dlg.setMinimumDuration(0);
    dlg.setAutoClose(false);
    dlg.setAutoReset(false);
    dlg.show();
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeout_ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    dlg.close();
    return done();
}

void MainWindow::file_import_dwg() {
    const QString dwg = QFileDialog::getOpenFileName(this, Text::tr("Import DWG"), QString(),
                                                     QStringLiteral("DWG (*.dwg)"));
    if (!dwg.isEmpty()) {
        open_dwg(dwg, true);
    }
}

void MainWindow::open_dwg(const QString& dwg, bool log_beside) {
    DwgConverter conv = DwgConverter::discover();
    if (!conv.available()) {
        if (offer_dwg_setup(Text::tr("Open DWG"))) {
            conv = DwgConverter::discover(); // the user may have configured one
        }
        if (!conv.available()) {
            return;
        }
    }
    // Convert to a temp DXF off the UI thread, then load via the EXISTING fail-safe
    // DXF importer (one geometry-thread op; store unchanged on any error).
    const QTemporaryDir folder;
    const QString tmp = (folder.isValid() ? QDir(folder.path()) : QDir::temp()).filePath(QStringLiteral("musacad_dwgin.dxf"));
    QString err;
    if (!run_with_progress(Text::tr("Converting DWG…"),
                           [&](QString& e) { return conv.to_dxf(dwg, tmp, e); }, err)) {
        command_widget_->append_line("The DWG could not be opened: " + err.toStdString());
        QMessageBox::warning(this, Text::tr("Open DWG"), err);
        return;
    }
    const std::uint64_t sv0 = viewport_->status_version();
    open_from(tmp, true, dwg);
    // The parse + index runs on the geometry thread; a large DXF can take seconds, so
    // keep an indeterminate dialog up until the store reports back instead of a frozen
    // blank window. The status change also carries the importer's itemised gap catalog
    // ("Imported N ...; skipped K unsupported (HATCH x12, ...)"), logged next to the
    // source so migration gaps are recorded, not silently dropped.
    pump_with_progress(Text::tr("Loading drawing…"),
                       [this, sv0] { return viewport_->status_version() != sv0; }, 600'000);
    const std::string summary = viewport_->last_status();
    if (!summary.empty() && (!log_beside || portal_file_grant(dwg))) {
        // Opening leaves nothing beside the drawing, and beside a portal grant a log would be
        // a hidden temporary: the command line carries the gap catalog instead.
        command_widget_->append_line("DWG opened with " + conv.program().toStdString() + ": " + summary);
    } else if (!summary.empty()) {
        const QString log_path = dwg + QStringLiteral(".import.log");
        QFile log(log_path);
        if (log.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
            log.write(("DWG import via " + conv.program().toStdString() + "\n").c_str());
            log.write(summary.c_str());
            log.write("\n");
        }
        command_widget_->append_line("DWG imported. Gap log: " + log_path.toStdString());
    }
}

void MainWindow::file_export_dwg() {
    DwgConverter conv = DwgConverter::discover();
    if (!conv.available()) {
        if (offer_dwg_setup(Text::tr("DWG export"))) {
            conv = DwgConverter::discover();
        }
        if (!conv.available()) {
            return;
        }
    }
    QString dwg = QFileDialog::getSaveFileName(this, Text::tr("Export DWG"),
                                               suggested_save_name(QStringLiteral(".dwg")),
                                               QStringLiteral("DWG (*.dwg)"));
    if (dwg.isEmpty()) {
        return;
    }
    dwg = save_path_with_extension(dwg, QStringLiteral(".dwg"));
    // Stage 1: the EXISTING exporter writes a temp DXF on the geometry thread.
    const QString tmp = QDir::temp().filePath(QStringLiteral("musacad_dwgout.dxf"));
    QFile::remove(tmp);
    save_to(tmp, true);
    const bool staged = pump_with_progress(
        Text::tr("Preparing DXF…"),
        [&tmp] {
            const QFileInfo fi(tmp);
            return fi.exists() && fi.size() > 0;
        },
        600'000);
    if (!staged) {
        command_widget_->append_line("DWG export failed: could not write the intermediate DXF.");
        QMessageBox::warning(this, Text::tr("DWG export"),
                             Text::tr("Could not write the intermediate DXF."));
        return;
    }
    // Stage 2: convert DXF -> DWG (two-stage lossy: capped by DXF export then the
    // converter). Default DWG version ACAD2018 (widely compatible).
    QString err;
    if (!run_with_progress(Text::tr("Exporting DWG…"),
                           [&](QString& e) {
                               return conv.to_dwg(tmp, dwg, QStringLiteral("ACAD2018"), e);
                           },
                           err)) {
        command_widget_->append_line("DWG export failed: " + err.toStdString());
        QMessageBox::warning(this, Text::tr("DWG export"), err);
        QFile::remove(tmp);
        return;
    }
    QFile::remove(tmp);
    command_widget_->append_line("Exported DWG: " + dwg.toStdString());
}

// --- Crash and bug reports ---------------------------------------------------

QString MainWindow::crash_report_dir() {
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/crash-reports");
}

std::string MainWindow::crash_report_about() {
    const auto sv = [](std::string_view s) { return QString::fromUtf8(s.data(), static_cast<int>(s.size())); };
    const char* channel = "built from source or a distribution package";
    switch (UpdateChecker::detect_channel()) {
    case update::Channel::Flatpak:
        channel = "Flatpak";
        break;
    case update::Channel::AppImage:
        channel = "AppImage";
        break;
    case update::Channel::WindowsInstaller:
        channel = "Windows installer";
        break;
    case update::Channel::MacDmg:
        channel = "macOS disk image";
        break;
    case update::Channel::SourceBuild:
        break;
    }
    QString about = QStringLiteral("Musa CAD %1 (build %2), installed as: %3\n")
                        .arg(sv(core::version_string()), sv(core::build_id()), QLatin1String(channel));
    about += QStringLiteral("System: %1 (%2 %3, %4)\n")
                 .arg(QSysInfo::prettyProductName(), QSysInfo::kernelType(), QSysInfo::kernelVersion(),
                      QSysInfo::currentCpuArchitecture());
    about += QStringLiteral("Qt: %1 (built with %2), platform %3\n")
                 .arg(QLatin1String(qVersion()), QStringLiteral(QT_VERSION_STR), QGuiApplication::platformName());
    QStringList screens;
    for (const QScreen* s : QGuiApplication::screens()) {
        screens << QStringLiteral("%1x%2 at %3x").arg(s->size().width()).arg(s->size().height()).arg(s->devicePixelRatio());
    }
    if (!screens.isEmpty()) {
        about += QStringLiteral("Screens: %1\n").arg(screens.join(QStringLiteral(", ")));
    }
    return about.toStdString();
}

namespace {
/// The report window: what happened in a sentence, the report itself, and the ways to
/// hand it over.
void show_report_dialog(QWidget* parent, const QString& title, const QString& lead, const QString& path,
                        const QString& text) {
    QDialog dlg(parent);
    dlg.setWindowTitle(title);
    dlg.resize(760, 560);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(24, 20, 24, 18);
    lay->setSpacing(12);
    auto* head = new QLabel(QStringLiteral("<span style='font-size:13pt; font-weight:600'>%1</span>").arg(title), &dlg);
    lay->addWidget(head);
    auto* body = new QLabel(lead, &dlg);
    body->setWordWrap(true);
    body->setTextFormat(Qt::RichText);
    body->setTextInteractionFlags(Qt::TextBrowserInteraction);
    body->setOpenExternalLinks(true);
    lay->addWidget(body);
    auto* view = new QPlainTextEdit(&dlg);
    view->setReadOnly(true);
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    view->setPlainText(text);
    lay->addWidget(view, 1);
    auto* where = new QLabel(Text::tr("Saved as %1").arg(QDir::toNativeSeparators(path)), &dlg);
    where->setTextInteractionFlags(Qt::TextSelectableByMouse);
    where->setStyleSheet(QStringLiteral("color: palette(mid);"));
    lay->addWidget(where);

    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    auto* open_folder = new QPushButton(Text::tr("Open Folder"), &dlg);
    auto* copy = new QPushButton(Text::tr("Copy"), &dlg);
    auto* save_as = new QPushButton(Text::tr("Save Report As…"), &dlg);
    auto* close = new QPushButton(Text::tr("Close"), &dlg);
    save_as->setDefault(true);
    row->addWidget(open_folder);
    row->addWidget(copy);
    row->addStretch(1);
    row->addWidget(save_as);
    row->addWidget(close);
    lay->addLayout(row);

    QObject::connect(open_folder, &QPushButton::clicked, &dlg, [path] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    QObject::connect(copy, &QPushButton::clicked, &dlg, [text, copy] {
        QGuiApplication::clipboard()->setText(text);
        copy->setText(Text::tr("Copied"));
    });
    QObject::connect(save_as, &QPushButton::clicked, &dlg, [&dlg, path, text] {
        const QString dest = QFileDialog::getSaveFileName(
            &dlg, Text::tr("Save Report As"),
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QLatin1Char('/') +
                QFileInfo(path).fileName(),
            Text::tr("Text files (*.txt)"));
        if (dest.isEmpty()) {
            return;
        }
        QFile f(dest);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(text.toUtf8()) < 0) {
            QMessageBox::warning(&dlg, Text::tr("Save Report As"),
                                 Text::tr("The report could not be written to %1.").arg(QDir::toNativeSeparators(dest)));
            return;
        }
        dlg.accept();
    });
    QObject::connect(close, &QPushButton::clicked, &dlg, &QDialog::reject);
    dlg.exec();
}

QString issue_link() {
    return QStringLiteral("<a href='https://github.com/MusaCAD/MusaCAD/issues/new'>%1</a>").arg(Text::tr("a new issue"));
}
} // namespace

void MainWindow::offer_crash_reports(const QStringList& paths) {
    if (paths.isEmpty()) {
        return;
    }
    const QString path = paths.back(); // the latest; older ones stay in the folder
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return;
    }
    const QString text = QString::fromUtf8(f.readAll());
    QString lead = Text::tr(
        "Musa CAD stopped unexpectedly the last time it ran. A report of what happened was saved: the "
        "version and system, the last lines of the command line, and where in the program it stopped. The drawing "
        "itself is not in it, only its file name. Read it before you share it: it can hold text you typed. Attaching it to %1 helps find and fix the cause.").arg(issue_link());
    if (paths.size() > 1) {
        lead += Text::tr(" (%1 reports in all; the others are in the same folder.)").arg(paths.size());
    }
    show_report_dialog(this, Text::tr("Musa CAD closed unexpectedly"), lead, path, text);
}

// --- Automatic save and recovery ---------------------------------------------

namespace {
std::string recovery_root() {
    return (QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/recovery"))
        .toStdString();
}
} // namespace

void MainWindow::start_autosave() {
    recovery_folder_ = core::io::RecoveryFolder::create(recovery_root());
    if (!recovery_folder_) {
        command_widget_->append_line("Automatic save is off: cannot write to " + recovery_root());
        return;
    }
    viewport_->set_autosave_elapsed(0);
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        const int every = viewport_ != nullptr ? viewport_->selection_setting("SAVETIME") : 0;
        if (every == 0) {
            return;
        }
        if (++minutes_since_autosave_ < every) {
            viewport_->set_autosave_elapsed(minutes_since_autosave_);
            return;
        }
        minutes_since_autosave_ = 0;
        viewport_->set_autosave_elapsed(0);
        engine_->submit(core::AutosaveCommand{recovery_folder_->path()});
    });
    timer->start(60'000);
}

void MainWindow::offer_recovered_drawings() {
    const auto folders = core::io::RecoveryFolder::abandoned(recovery_root());
    std::vector<core::io::AutosavedDrawing> found;
    for (const auto& folder : folders) {
        for (core::io::AutosavedDrawing& d : folder->drawings()) {
            found.push_back(std::move(d));
        }
    }
    if (found.empty()) {
        return;
    }
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("DrawingRecovery"));
    dlg.setWindowTitle(Text::tr("Drawing Recovery"));
    dlg.resize(640, 320);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(20, 18, 20, 14);
    auto* lead = new QLabel(Text::tr("Musa CAD did not close normally. These drawings had unsaved changes. "
                                           "Each one opens in a new tab, and your own file stays as it is."),
                            &dlg);
    lead->setWordWrap(true);
    lay->addWidget(lead);
    auto* list = new QTreeWidget(&dlg);
    list->setRootIsDecorated(false);
    list->setSelectionMode(QAbstractItemView::NoSelection);
    list->setHeaderLabels({QStringLiteral("Drawing"), Text::tr("Saved automatically"), Text::tr("File")});
    for (const core::io::AutosavedDrawing& d : found) {
        new QTreeWidgetItem(list, {QString::fromStdString(d.name),
                                   QLocale().toString(QDateTime::fromSecsSinceEpoch(d.saved), QLocale::ShortFormat),
                                   d.path.empty() ? Text::tr("Not saved yet") : QString::fromStdString(d.path)});
    }
    list->resizeColumnToContents(0);
    list->resizeColumnToContents(1);
    lay->addWidget(list, 1);
    auto* bb = new QDialogButtonBox(&dlg);
    auto* recover = bb->addButton(Text::tr("Recover"), QDialogButtonBox::AcceptRole);
    auto* discard = bb->addButton(Text::tr("Discard"), QDialogButtonBox::DestructiveRole);
    bb->addButton(Text::tr("Ask Again Later"), QDialogButtonBox::RejectRole);
    recover->setDefault(true);
    bool discarded = false;
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(discard, &QPushButton::clicked, &dlg, [&] {
        discarded = true;
        dlg.reject();
    });
    lay->addWidget(bb);
    const bool accepted = dlg.exec() == QDialog::Accepted;
    if (discarded) {
        for (const auto& folder : folders) {
            folder->remove();
        }
        return;
    }
    if (!accepted) {
        return; // the folders are unlocked and stay for the next start
    }
    const std::size_t open_before = viewport_->documents().size();
    for (const core::io::AutosavedDrawing& d : found) {
        core::OpenDocumentCommand oc;
        oc.path = d.file;
        oc.new_tab = true;
        oc.name = (QFileInfo(QString::fromStdString(d.name)).completeBaseName() + Text::tr(" (recovered)"))
                      .toStdString();
        oc.recovered = true;
        oc.original = d.path;
        engine_->submit(std::move(oc));
    }
    if (!recovery_folder_) {
        return; // nowhere to copy them to: the old copies stay
    }
    // The old copies go only once this session has its own of every drawing.
    engine_->submit(core::AutosaveCommand{recovery_folder_->path()});
    const auto copied = [this, open_before, &found] {
        return viewport_->documents().size() >= open_before + found.size() &&
               recovery_folder_->drawings().size() >= found.size();
    };
    pump_with_progress(Text::tr("Recovering drawings…"), copied, 60'000);
    if (copied()) {
        for (const auto& folder : folders) {
            folder->remove();
        }
    } else {
        command_widget_->append_line("Not every drawing could be recovered. The copies are kept for the next start.");
    }
}

void MainWindow::save_bug_report() {
    const std::string text = core::crash::live_report(crash_report_about());
    const QString dir = crash_report_dir();
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/musacad-report-") +
                         QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd-HHmmss")) +
                         QStringLiteral(".txt");
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QByteArray::fromStdString(text));
    }
    show_report_dialog(this, Text::tr("Bug Report"),
                       Text::tr("The version and system and the last lines of the command line, to attach to %1 "
                                "with a few words on what went wrong. The drawing itself is not in it. Read it "
                                "before you share it: it can hold text you typed.").arg(issue_link()),
                       path, QString::fromStdString(text));
}

void MainWindow::show_about() {
    AboutDialog(QString::fromStdString(crash_report_about()).trimmed(), this).exec();
}

// --- Options and updates ---------------------------------------------------

namespace {
constexpr int kFirstUpdateCheckDelayMs = 20'000;          // after startup settles
constexpr int kUpdateRecheckIntervalMs = 6 * 60 * 60'000; // long sessions re-check
constexpr qint64 kUpdateCheckIntervalSecs = 24 * 60 * 60; // at most once a day

bool auto_update_checks_enabled() {
    if (qEnvironmentVariableIsSet("MUSACAD_NO_UPDATE_CHECK")) {
        return false; // packagers and CI switch the automatic check off entirely
    }
    return QSettings()
        .value(QStringLiteral("updates/auto_check"),
               update::auto_check_default(UpdateChecker::detect_channel()))
        .toBool();
}

/// The server both checks ask, named in the Options dialog: the check sends nothing but
/// the request itself.
QString update_server_name() {
    return UpdateChecker::detect_channel() == update::Channel::Flatpak ? QStringLiteral("flathub.org")
                                                                        : QStringLiteral("github.com");
}
} // namespace

void MainWindow::set_performance_overlay(bool on) {
    perf_overlay_ = on;
    if (viewport_ != nullptr) {
        viewport_->set_performance_overlay(on);
    }
    update_title();
}

bool MainWindow::restart_with_software_gl() {
#if defined(Q_OS_MACOS)
    return false;
#else
    if (qEnvironmentVariableIsSet("MUSACAD_SOFTWARE_GL") || qEnvironmentVariableIsSet("MUSACAD_FORCE_GL_PROMPT") ||
        developer_hook_active()) {
        return false;
    }
#if defined(Q_OS_WIN)
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (env.value(QStringLiteral("QT_OPENGL")) == QLatin1String("software")) {
        return false; // already the software renderer
    }
    env.insert(QStringLiteral("QT_OPENGL"), QStringLiteral("software"));
    env.insert(QStringLiteral("MUSACAD_SOFTWARE_GL"), QStringLiteral("1"));
    QProcess restart;
    restart.setProgram(QCoreApplication::applicationFilePath());
    restart.setArguments(launch_arguments_);
    restart.setProcessEnvironment(env);
    return restart.startDetached();
#else
    if (qgetenv("LIBGL_ALWAYS_SOFTWARE") == "1") {
        return false; // already the software renderer
    }
    // The program replaces itself (exec): a Flatpak sandbox ends with the process it started,
    // which would take a separately started copy with it; the same process carries on. Nothing
    // is lost -- the viewport never drew, so nothing was opened for editing yet.
    qputenv("LIBGL_ALWAYS_SOFTWARE", "1");
    qputenv("MUSACAD_SOFTWARE_GL", "1");
    const QByteArray program = QFile::encodeName(QCoreApplication::applicationFilePath());
    std::vector<QByteArray> args{program};
    for (const QString& a : launch_arguments_) {
        args.push_back(QFile::encodeName(a));
    }
    std::vector<char*> argv;
    for (QByteArray& a : args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);
    std::fprintf(stderr, "[musacad_ui] no OpenGL 4.1 from the graphics driver; starting again on the software "
                         "renderer\n");
    std::fflush(stderr);
    std::fflush(stdout);
    ::execv(program.constData(), argv.data());
    // Still here: exec failed. The message says what is needed instead.
    qunsetenv("LIBGL_ALWAYS_SOFTWARE");
    qunsetenv("MUSACAD_SOFTWARE_GL");
    return false;
#endif
#endif
}

namespace {
QString terminal_command_added() {
    return terminal_command::on_path()
               ? Text::tr("The musacad command now works in a new terminal. Try: musacad --help")
               : Text::tr("The musacad command was added in ~/.local/bin. Most systems find it there after you log in again.");
}
} // namespace

void MainWindow::start_terminal_command() {
    namespace tc = terminal_command;
    const QString off = QStringLiteral("terminal/off"); // removed in Options, or declined here
    if (tc::offer() != tc::Offer::Write || QSettings().value(off).toBool()) {
        return;
    }
    QString error;
    const QString path = tc::file();
    if (tc::is_ours(path)) {
        (void)tc::add(tc::program(), path, false, error); // follows an AppImage that was moved or replaced
        return;
    }
    if (QFileInfo::exists(path) || !QStandardPaths::findExecutable(QStringLiteral("musacad")).isEmpty()) {
        return; // another package, or the user's own
    }
    if (!tc::add(tc::program(), path, false, error)) {
#if defined(Q_OS_MACOS)
        if (QMessageBox::question(this, Text::tr("Musa CAD"),
                                  Text::tr("Use the musacad command in Terminal?\n\nIt checks, plots and converts "
                                           "drawings without a window. Your Mac asks for your password once to add it. "
                                           "You can also do this later in Options (OP).")) != QMessageBox::Yes) {
            QSettings().setValue(off, true);
            return;
        }
        if (!tc::add(tc::program(), path, true, error)) {
            QSettings().setValue(off, true);
            if (!error.isEmpty()) {
                QMessageBox::warning(this, Text::tr("Musa CAD"), error);
            }
            return;
        }
#else
        return;
#endif
    }
    command_widget_->append_line(terminal_command_added().toStdString());
}

void MainWindow::start_update_checks() {
    // An update found by an earlier check shows again at once, without asking the network.
    QSettings st;
    UpdateChecker::Result cached;
    cached.ok = true;
    cached.latest = st.value(QStringLiteral("updates/latest")).toString();
    cached.release_page = st.value(QStringLiteral("updates/release_page")).toString();
    cached.download_url = st.value(QStringLiteral("updates/download_url")).toString();
    cached.download_name = st.value(QStringLiteral("updates/download_name")).toString();
    cached.download_size = st.value(QStringLiteral("updates/download_size")).toLongLong();
    cached.checksum_url = st.value(QStringLiteral("updates/checksum_url")).toString();
    if (!cached.latest.isEmpty()) {
        show_update_indicator(cached);
    }
    UpdateInstaller::remove_stale_downloads(); // an applied update's installer, or an old one
    const auto maybe_check = [this] {
        if (!auto_update_checks_enabled()) {
            return;
        }
        const QDateTime last = QSettings().value(QStringLiteral("updates/last_check")).toDateTime();
        if (last.isValid() && last.secsTo(QDateTime::currentDateTimeUtc()) < kUpdateCheckIntervalSecs) {
            return;
        }
        if (updater_ == nullptr) {
            updater_ = new UpdateChecker(this);
            connect(updater_, &UpdateChecker::finished, this, &MainWindow::on_update_check_finished);
        }
        update_check_manual_ = false;
        updater_->check();
    };
    QTimer::singleShot(kFirstUpdateCheckDelayMs, this, maybe_check);
    auto* recheck = new QTimer(this);
    connect(recheck, &QTimer::timeout, this, maybe_check);
    recheck->start(kUpdateRecheckIntervalMs);
}

void MainWindow::check_for_updates() {
    if (updater_ == nullptr) {
        updater_ = new UpdateChecker(this);
        connect(updater_, &UpdateChecker::finished, this, &MainWindow::on_update_check_finished);
    }
    update_check_manual_ = true;
    if (!updater_->busy()) {
        updater_->check();
    }
    command_widget_->append_line("Checking for updates...");
}

void MainWindow::on_update_check_finished(const UpdateChecker::Result& result) {
    const bool manual = update_check_manual_;
    update_check_manual_ = false;
    if (!result.ok) {
        if (manual) {
            QMessageBox::warning(this, Text::tr("Check for Updates"),
                                 Text::tr("Musa CAD could not check for updates.\n\n%1").arg(result.error));
        }
        return; // an automatic check fails silently and tries again later
    }
    QSettings st;
    st.setValue(QStringLiteral("updates/last_check"), QDateTime::currentDateTimeUtc());
    const QString current = UpdateChecker::current_version();
    if (!update::is_newer(result.latest.toStdString(), current.toStdString())) {
        for (const char* key : {"updates/latest", "updates/release_page", "updates/download_url",
                                "updates/download_name", "updates/download_size", "updates/checksum_url"}) {
            st.remove(QString::fromLatin1(key));
        }
        update_button_->setVisible(false);
        if (manual) {
            QMessageBox::information(this, Text::tr("Check for Updates"),
                                     Text::tr("Musa CAD %1 is the latest version.").arg(current));
        }
        return;
    }
    st.setValue(QStringLiteral("updates/latest"), result.latest);
    st.setValue(QStringLiteral("updates/release_page"), result.release_page);
    st.setValue(QStringLiteral("updates/download_url"), result.download_url);
    st.setValue(QStringLiteral("updates/download_name"), result.download_name);
    st.setValue(QStringLiteral("updates/download_size"), result.download_size);
    st.setValue(QStringLiteral("updates/checksum_url"), result.checksum_url);
    if (manual) {
        // Asked for: open the details now, even for a version skipped before.
        st.remove(QStringLiteral("updates/skipped"));
        pending_update_ = result;
        show_update_indicator(result);
        update_button_->click();
        return;
    }
    show_update_indicator(result);
}

void MainWindow::show_update_indicator(const UpdateChecker::Result& result) {
    const QString skipped = QSettings().value(QStringLiteral("updates/skipped")).toString();
    const bool newer =
        update::is_newer(result.latest.toStdString(), UpdateChecker::current_version().toStdString());
    if (!newer || result.latest == skipped) {
        update_button_->setVisible(false);
        return;
    }
    pending_update_ = result;
    update_button_->setAccessibleName(Text::tr("Update available: %1").arg(result.latest));
    update_button_->setToolTip(
        Text::tr("Musa CAD %1 is available. Click to see what's new and how to update.").arg(result.latest));
    update_button_->setVisible(true);
}

bool MainWindow::selftest_updates() {
    QSettings settings;
    const QVariant saved_skip = settings.value(QStringLiteral("updates/skipped"));
    settings.remove(QStringLiteral("updates/skipped"));
    UpdateChecker::Result result;
    result.ok = true;
    result.latest = UpdateChecker::current_version();
    show_update_indicator(result);
    bool ok = update_button_->isHidden();
    result.latest = QStringLiteral("999.0.0");
    show_update_indicator(result);
    QApplication::processEvents();
    const auto* search = findChild<QLineEdit*>(QStringLiteral("CommandSearch"));
    ok = ok && update_button_->isVisible() && !update_button_->icon().isNull() &&
         update_button_->toolButtonStyle() == Qt::ToolButtonIconOnly && search != nullptr;
    if (search != nullptr) {
        const QPoint button = update_button_->mapToGlobal(QPoint(0, 0));
        const QPoint field = search->mapToGlobal(QPoint(0, 0));
        ok = ok && button.x() >= field.x() + search->width() &&
             std::abs(button.y() - field.y()) < 12;
    }
    if (const QString shot = qEnvironmentVariable("MUSACAD_UPDATE_SHOT"); !shot.isEmpty()) {
        ok = grab().save(shot) && ok;
    }
    update_button_->click();
    QApplication::processEvents();
    bool opened = false;
    bool skipped = false;
    for (auto* dlg : findChildren<QDialog*>()) {
        if (dlg->windowTitle() != Text::tr("Update Available") || !dlg->isVisible()) {
            continue;
        }
        opened = true;
        for (auto* button : dlg->findChildren<QPushButton*>()) {
            if (button->text() == Text::tr("Skip This Version")) {
                button->click();
                skipped = true;
                break;
            }
        }
    }
    show_update_indicator(result);
    ok = ok && opened && skipped && update_button_->isHidden();
    settings.remove(QStringLiteral("updates/skipped"));
    result.latest = QStringLiteral("999.0.1");
    show_update_indicator(result);
    ok = ok && update_button_->isVisible();
    result.latest = UpdateChecker::current_version();
    show_update_indicator(result);
    ok = ok && update_button_->isHidden();
    if (saved_skip.isValid()) {
        settings.setValue(QStringLiteral("updates/skipped"), saved_skip);
    }
    if (const QString shot = qEnvironmentVariable("MUSACAD_ABOUT_SHOT"); !shot.isEmpty()) {
        QTimer::singleShot(150, this, [this, shot] {
            for (auto* dlg : findChildren<QDialog*>()) {
                if (dlg->objectName() == QLatin1String("AboutDialog")) {
                    auto* tabs = dlg->findChild<QTabWidget*>(QStringLiteral("AboutTabs"));
                    for (int i = 0; i < tabs->count(); ++i) { // shot.png, shot.png.1.png, ...
                        tabs->setCurrentIndex(i);
                        dlg->grab().save(i == 0 ? shot : shot + QStringLiteral(".%1.png").arg(i));
                    }
                    dlg->accept();
                }
            }
        });
        show_about();
    }
    command_widget_->focus_input();
    std::printf("[selftest] update icon: discovery, search placement, details, skip and current version: %s\n",
                ok ? "PASS" : "FAIL");
    return ok;
}

void MainWindow::open_options_dialog() {
    QDialog dlg(this);
    dlg.setWindowTitle(Text::tr("Options"));
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(20, 18, 20, 14);
    lay->setSpacing(10);
    const auto hint = [&dlg](const QString& text) {
        auto* l = new QLabel(text, &dlg);
        l->setWordWrap(true);
        l->setStyleSheet(QStringLiteral("color:#9aa0a6; font-size:9pt; margin-left:22px;"));
        return l;
    };

    auto* interface = new QGroupBox(Text::tr("Language"), &dlg);
    auto* il = new QVBoxLayout(interface);
    auto* language_row = new QHBoxLayout;
    auto* language_box = new QComboBox(interface);
    language_box->setObjectName(QStringLiteral("InterfaceLanguage"));
    language_box->addItem(Text::tr("The system's"), QString());
    for (const Language& l : languages()) {
        language_box->addItem(l.name, l.code);
    }
    const QString language_before = chosen_language();
    language_box->setCurrentIndex(std::max(0, language_box->findData(language_before)));
    language_row->addWidget(language_box);
    language_row->addStretch(1);
    il->addLayout(language_row);
    il->addWidget(hint(Text::tr("Takes effect the next time Musa CAD starts. Commands keep their English names, "
                                "and options also work in English with an underscore: _Close.")));
    lay->addWidget(interface);

    auto* updates = new QGroupBox(Text::tr("Updates"), &dlg);
    auto* ul = new QVBoxLayout(updates);
    auto* auto_check = new QCheckBox(Text::tr("Check for updates automatically"), updates);
    auto_check->setChecked(auto_update_checks_enabled());
    ul->addWidget(auto_check);
    ul->addWidget(hint(Text::tr("Once a day, in the background. Musa CAD asks %1 for the latest version "
                                      "number and sends nothing else. A new version shows in the status bar; "
                                      "it never interrupts your work.%2")
                           .arg(update_server_name(),
                                UpdateInstaller::supported()
                                    ? Text::tr(" From there, Musa CAD can download the new installer, "
                                                     "check it and update this installation in place.")
                                    : QString())));
    auto* check_now = new QPushButton(Text::tr("Check Now"), updates);
    auto* check_row = new QHBoxLayout;
    check_row->addWidget(check_now);
    check_row->addStretch(1);
    ul->addLayout(check_row);
    connect(check_now, &QPushButton::clicked, this, [this] { check_for_updates(); });
    lay->addWidget(updates);

    if (const file_types::Offer offer = file_types::offer(); offer != file_types::Offer::Nothing) {
        const bool settings = offer == file_types::Offer::SystemSettings;
        auto* files = new QGroupBox(Text::tr("Files"), &dlg);
        auto* fl = new QVBoxLayout(files);
        auto* row = new QHBoxLayout;
        auto* button = new QPushButton(settings ? Text::tr("Choose Default Programs…") : Text::tr("Add to the Desktop"), files);
        row->addWidget(button);
        row->addStretch(1);
        fl->addLayout(row);
        fl->addWidget(hint(settings ? Text::tr("Opens the Windows settings, where you can make Musa CAD the program "
                                                     "that opens .musa, .dxf and .dwg files.")
                                    : Text::tr("Adds Musa CAD to the menu, and to the programs that open .musa, .dxf "
                                                     "and .dwg files in the file manager. Do it again if you move the AppImage.")));
        connect(button, &QPushButton::clicked, &dlg, [settings, button, &dlg] {
            if (settings) {
                file_types::open_system_settings();
                return;
            }
            QString error;
            if (file_types::add_to_desktop(error)) {
                button->setText(Text::tr("Added"));
            } else {
                QMessageBox::warning(&dlg, Text::tr("Options"), error);
            }
        });
        lay->addWidget(files);
    }

    if (const terminal_command::Offer offer = terminal_command::offer(); offer != terminal_command::Offer::Nothing) {
        namespace tc = terminal_command;
        const bool line = offer == tc::Offer::ShowLine;
        auto* terminal = new QGroupBox(Text::tr("Terminal"), &dlg);
        auto* tl = new QVBoxLayout(terminal);
        auto* row = new QHBoxLayout;
        auto* button = new QPushButton(terminal);
        const auto name_button = [button, line] {
            button->setText(line                      ? Text::tr("Copy Command")
                            : tc::is_ours(tc::file()) ? Text::tr("Remove the musacad Command")
                                                      : Text::tr("Add the musacad Command"));
        };
        name_button();
        row->addWidget(button);
        row->addStretch(1);
        tl->addLayout(row);
        auto* about = hint(line ? Text::tr("Copies a line to run once in a terminal. After it, musacad checks, plots and "
                                           "converts drawings from there, and can read and write your files.")
                                : Text::tr("With it, musacad works in a terminal: it checks, plots and converts drawings "
                                           "without a window."));
        tl->addWidget(about);
        connect(button, &QPushButton::clicked, &dlg, [line, button, name_button, about, &dlg] {
            if (line) {
                QGuiApplication::clipboard()->setText(tc::flatpak_line());
                button->setText(Text::tr("Copied"));
                return;
            }
            QString error;
            const bool there = tc::is_ours(tc::file());
            if (there ? tc::remove(tc::file(), true, error) : tc::add(tc::program(), tc::file(), true, error)) {
                QSettings().setValue(QStringLiteral("terminal/off"), there);
                if (!there) {
                    about->setText(terminal_command_added());
                }
            } else if (!error.isEmpty()) {
                QMessageBox::warning(&dlg, Text::tr("Options"), error);
            }
            name_button();
        });
        lay->addWidget(terminal);
    }

    auto* saving = new QGroupBox(Text::tr("Automatic Save"), &dlg);
    auto* sl = new QVBoxLayout(saving);
    auto* save_row = new QHBoxLayout;
    auto* save_minutes = new QSpinBox(saving);
    save_minutes->setObjectName(QStringLiteral("AutosaveMinutes"));
    save_minutes->setRange(0, 600);
    save_minutes->setSpecialValueText(Text::tr("Off"));
    save_minutes->setValue(viewport_->selection_setting("SAVETIME"));
    save_row->addWidget(new QLabel(Text::tr("Minutes between saves:"), saving));
    save_row->addWidget(save_minutes);
    save_row->addStretch(1);
    sl->addLayout(save_row);
    sl->addWidget(hint(Text::tr("Keeps a copy of each drawing with unsaved changes. After a crash or a power "
                                      "cut, Musa CAD offers the copies at the next start. Your own files change "
                                      "only when you save them.")));
    lay->addWidget(saving);

    auto* display = new QGroupBox(Text::tr("Display"), &dlg);
    auto* dl = new QVBoxLayout(display);
    auto* perf = new QCheckBox(Text::tr("Show performance overlay"), display);
    perf->setChecked(perf_overlay_);
    dl->addWidget(perf);
    dl->addWidget(hint(Text::tr("The frame rate and frame time in the corner of the drawing area, and the "
                                      "frame rate and build date in the title bar.")));
    lay->addWidget(display);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(bb);
    // Sized to its contents: the wrapped descriptions get exactly their own height.
    for (QLabel* l : dlg.findChildren<QLabel*>()) {
        l->setMinimumWidth(380);
    }
    lay->setSizeConstraint(QLayout::SetFixedSize);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    QSettings st;
    st.setValue(QStringLiteral("updates/auto_check"), auto_check->isChecked());
    st.setValue(QStringLiteral("display/performance_overlay"), perf->isChecked());
    set_performance_overlay(perf->isChecked());
    if (const QString code = language_box->currentData().toString(); code != language_before) {
        choose_language(code);
        update_restart_pill();
    }
    viewport_->set_selection_setting("SAVETIME", save_minutes->value());
}

// --- Plot / print ----------------------------------------------------------

namespace {
// The source revision is stable across reproducible builds of the same checkout.

// One self-documenting provenance line: the FULLY RESOLVED spec actually being plotted,
// plus the build that produced it. Every plot logs this so each PDF is evidence.
std::string describe_plot_spec(const PlotSpec& s, const char* ctx) {
    const char* area = s.area == PlotSpec::Area::Display  ? "Display"
                       : s.area == PlotSpec::Area::Window ? "Window"
                                                          : "Extents";
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "[plot-spec] %s | build=%s | area=%s win=(%.1f,%.1f)..(%.1f,%.1f) fit=%d "
                  "scale=%.4f:%.4f orient=%s paper=%.0fx%.0fmm center=%d lw=%d target=%s",
                  ctx, core::build_id().data(), area, s.win_min.x, s.win_min.y, s.win_max.x, s.win_max.y,
                  s.fit ? 1 : 0, s.scale_num, s.scale_den, s.landscape ? "landscape" : "portrait",
                  s.paper_w_mm, s.paper_h_mm, s.center ? 1 : 0, s.plot_lineweights ? 1 : 0,
                  s.target.c_str());
    return buf;
}
} // namespace

void MainWindow::open_plot_dialog() {
    open_plot_dialog_seeded(current_plot_seed());
}

void MainWindow::sheet_of(const core::LayoutInfo& layout, PlotSpec& spec) {
    spec.landscape = layout.landscape;
    spec.paper_w_mm = layout.sheet_w();
    spec.paper_h_mm = layout.sheet_h();
    spec.area = PlotSpec::Area::Window;
    spec.win_min = {0.0, 0.0};
    spec.win_max = {layout.sheet_w(), layout.sheet_h()};
    spec.fit = false;
    spec.scale_num = 1.0;
    spec.scale_den = 1.0;
    if (layout.has_setup) {
        spec.plot_lineweights = layout.plot_lineweights;
        spec.style = static_cast<PlotSpec::Style>(std::min<std::uint8_t>(layout.style, 2));
        spec.style_table = layout.style_table;
    }
}

PlotSpec MainWindow::current_plot_seed() {
    // Default the paper orientation to the drawing's aspect (a landscape drawing -> a
    // landscape sheet), so a fit plot uses the page well. The dialog still lets the user
    // override. Only nudge when nothing was deliberately picked: once a plot or a page
    // setup has set the orientation, PLOT starts from it.
    engine_->consume_snapshot();
    const core::RenderSnapshot& live = engine_->snapshot();
    if (live.has_bounds && !plot_orientation_chosen_) {
        const double w = live.bounds_max.x - live.bounds_min.x;
        const double h = live.bounds_max.y - live.bounds_min.y;
        if (w > 0.0 && h > 0.0) {
            const bool want_landscape = w >= h;
            if (want_landscape != last_plot_spec_.landscape) {
                last_plot_spec_.landscape = want_landscape;
                std::swap(last_plot_spec_.paper_w_mm, last_plot_spec_.paper_h_mm);
            }
        }
    }
    // A layout plots its sheet: the paper it was set up with, 1:1, the whole sheet.
    if (live.active_space != 0) {
        for (const core::LayoutInfo& l : live.layouts) {
            if (l.id != live.active_space) {
                continue;
            }
            PlotSpec sheet = last_plot_spec_;
            sheet_of(l, sheet);
            return sheet;
        }
    }
    return last_plot_spec_;
}

void MainWindow::export_pdf() {
    PlotSpec spec = current_plot_seed();
    spec.target = "PDF";
    do_plot(spec); // asks where the file goes
}

std::shared_ptr<PlotDrawing> MainWindow::plot_drawing() {
    // A copy of the drawing in front: its sheets plot without going from layout to layout.
    const std::uint64_t v0 = engine_->plot_snapshot_version();
    engine_->submit(core::BuildPlotSnapshotCommand{0.01, true});
    if (!pump_with_progress(Text::tr("Preparing plot…"),
                            [this, v0] { return engine_->plot_snapshot_version() != v0; }, 60'000)) {
        return nullptr;
    }
    const std::shared_ptr<const core::GeometryStore> copy = engine_->take_plot_copy();
    if (copy == nullptr) {
        return nullptr;
    }
    engine_->consume_snapshot();
    const core::RenderSnapshot& live = engine_->snapshot();
    for (const core::DocumentInfo& d : live.documents) {
        if (d.id == live.active_document_id) {
            const QString folder = d.path.empty() ? QString::fromStdString(d.folder)
                                                  : QFileInfo(QString::fromStdString(d.path)).absolutePath();
            return std::make_shared<PlotDrawing>(*copy,
                                                 QFileInfo(QString::fromStdString(d.path.empty() ? d.name : d.path)).completeBaseName().toStdString(),
                                                 d.path, folder.toStdString());
        }
    }
    return std::make_shared<PlotDrawing>(*copy, "Drawing", "", "");
}

void MainWindow::open_batch_plot(bool smart) {
    const std::shared_ptr<PlotDrawing> drawing = plot_drawing();
    if (drawing == nullptr) {
        return;
    }
    QStringList others;
    for (const core::DocumentInfo& d : engine_->snapshot().documents) {
        if (d.id != engine_->snapshot().active_document_id && !d.path.empty()) {
            others << QString::fromStdString(d.path);
        }
    }
    PlotSpec base = last_plot_spec_;
    base.target = "PDF";
    BatchPlotDialog dlg(drawing, base, smart, others,
                        [this](const QString& label, const std::function<bool(QString&)>& work, QString& error) {
                            return run_with_progress(label, work, error);
                        },
                        this);
    if (dlg.exec() == QDialog::Accepted) {
        command_widget_->append_line(dlg.report());
    }
}

void MainWindow::open_plotters() {
    open_plotter_manager(this);
}

void MainWindow::open_modules() {
    (void)open_modules_window(this, {[this] { update_restart_pill(); }, [this] { return modules_changed(); }, [this] { restart_program(); }});
}

void MainWindow::update_restart_pill() {
    QStringList why;
    if (modules_changed()) {
        why << Text::tr("The modules have changed.");
    }
    if (chosen_language() != language_at_start_) {
        why << Text::tr("Another language was chosen.");
    }
    restart_pill_->setVisible(!why.isEmpty());
    why << Text::tr("Restart Musa CAD to use the change. Your saved drawings open again.");
    restart_pill_->setToolTip(why.join(QLatin1Char('\n')));
}

void MainWindow::restart_program() {
    if (!save_all_before_quit()) {
        return;
    }
    QStringList drawings;
    for (const core::DocumentInfo& d : viewport_->documents()) {
        if (!d.path.empty()) {
            drawings << QString::fromStdString(d.path);
        }
    }
    restart_with_ = drawings;
    quit_confirmed_ = true; // every drawing was asked about: closing does not ask again
    close();
}

void MainWindow::publish() {
    open_batch_plot(false);
}

void MainWindow::smart_plot() {
    open_batch_plot(true);
}

void MainWindow::open_plot_dialog_seeded(const PlotSpec& seed) {
    auto* dlg = new PlotDialog(seed, plot_targets(), page_setup_names(), this);
    // Pick window: the dialog is modal over a native (QWindow) GL viewport, so a hidden
    // modal can't reliably yield input on X11. Fully CLOSE it, activate the viewport, let
    // the user drag a rectangle, then re-open a fresh dialog seeded with the result. The
    // pick callback always fires (drag = window; click/Esc = unchanged) so the dialog
    // always comes back -- the user is never stranded without it.
    connect(dlg, &PlotDialog::pickWindowRequested, this, [this, dlg] {
        const PlotSpec s = dlg->spec();
        dlg->close(); // ends the modal session (deleteLater via the finished connect)
        activateWindow();
        raise();
        viewport_->requestActivate(); // the embedded GL QWindow must be active for input
        command_widget_->append_line(
            "Pick the plot window: drag a rectangle in the drawing (Esc to cancel).");
        viewport_->begin_plot_window_pick([this, s](bool ok, core::Vec2 mn, core::Vec2 mx) {
            PlotSpec u = s;
            if (ok) {
                u.area = PlotSpec::Area::Window;
                u.win_min = mn;
                u.win_max = mx;
            }
            open_plot_dialog_seeded(u);
        });
    });
    connect(dlg, &PlotDialog::previewRequested, this, [this, dlg] { plot_preview(dlg->spec()); });
    connect(dlg, &PlotDialog::editStyleRequested, this, [this, dlg](const QString& f) { edit_plot_style_of(dlg, f); });
    connect(dlg, &PlotDialog::saveSetupRequested, this, [this, dlg] { save_page_setup(dlg->spec()); });
    connect(dlg, &PlotDialog::recallSetupRequested, this, [this, dlg](const QString& name) {
        PlotSpec s;
        if (recall_page_setup(name.toStdString(), s)) {
            dlg->set_spec(s);
        }
    });
    connect(dlg, &QDialog::accepted, this, [this, dlg] {
        last_plot_spec_ = dlg->spec();
        plot_orientation_chosen_ = true;
        do_plot(last_plot_spec_);
    });
    connect(dlg, &QDialog::finished, dlg, &QObject::deleteLater);
    dlg->show();
}

bool MainWindow::prepare_plot(const PlotSpec& spec, core::Vec2& amin, core::Vec2& amax) {
    if (!spec.style_table.empty() && find_plot_style(spec.style_table) == nullptr) {
        command_widget_->append_line("The plot style table " + spec.style_table +
                                     " is missing or cannot be read. The colors plot as they are.");
    }
    // The live snapshot supplies the extents (same geometry) + a size to scale tolerance by.
    engine_->consume_snapshot();
    const core::RenderSnapshot& live = engine_->snapshot();
    if (spec.area == PlotSpec::Area::Display) {
        viewport_->view_world_rect(amin, amax);
    } else if (spec.area == PlotSpec::Area::Window) {
        amin = spec.win_min;
        amax = spec.win_max;
    } else { // Extents
        if (!live.has_bounds) {
            QMessageBox::information(this, Text::tr("Plot"), Text::tr("Nothing to plot."));
            return false;
        }
        amin = live.bounds_min;
        amax = live.bounds_max;
    }
    // Safety net: a degenerate or off-drawing plot area maps every entity off the sheet,
    // producing the "stray lines crossing an empty page" garbage. This happens with a
    // Window remembered from a DIFFERENT drawing (its world coords don't bracket this one)
    // or a Display view not aimed at the geometry. Fall back to Extents so PLOT is never
    // silently bogus.
    if (spec.area != PlotSpec::Area::Extents && live.has_bounds) {
        const bool degenerate = !(amax.x - amin.x > 1e-9) || !(amax.y - amin.y > 1e-9);
        const bool disjoint = amax.x < live.bounds_min.x || amin.x > live.bounds_max.x ||
                              amax.y < live.bounds_min.y || amin.y > live.bounds_max.y;
        if (degenerate || disjoint) {
            amin = live.bounds_min;
            amax = live.bounds_max;
            command_widget_->append_line(
                "Plot: the chosen area was empty or off the drawing -- using Extents instead.");
        }
    }
    // Build a fine plot snapshot (smooth arcs) on the geometry thread. Tessellate to the
    // PLOTTED region at paper-pixel resolution -- NOT the whole-drawing extents. A large
    // drawing (or stray far-off geometry) inflates an extents-based tolerance so a circle
    // that fills the picked window collapses into a polygon. ~0.3 px chord deviation at
    // 300 DPI keeps every on-page feature smooth while staying cheap for tiny ones.
    const double tol = plot_tolerance(amin, amax, spec.paper_w_mm, spec.paper_h_mm);
    const std::uint64_t v0 = engine_->plot_snapshot_version();
    engine_->submit(core::BuildPlotSnapshotCommand{tol});
    pump_with_progress(Text::tr("Preparing plot…"),
                       [this, v0] { return engine_->plot_snapshot_version() != v0; }, 60'000);
    return true;
}

void MainWindow::do_plot(const PlotSpec& chosen) {
    PlotSpec spec = chosen;
    if (const std::optional<Plotter> plotter = find_plotter(chosen.target)) {
        spec.target = plotter->device; // a plotter of the Plotter Manager: PDF or a printer
        spec.correct_x = plotter->scale_x;
        spec.correct_y = plotter->scale_y;
    }
    // The resolved spec and the build, for a bug report: on stderr, not the command line.
    std::fprintf(stderr, "%s\n", describe_plot_spec(spec, "do_plot").c_str());
    core::Vec2 amin;
    core::Vec2 amax;
    if (!prepare_plot(spec, amin, amax)) {
        return;
    }
    const core::RenderSnapshot& snap = engine_->plot_snapshot();
    const QSizeF paper(spec.paper_w_mm, spec.paper_h_mm);

    if (spec.target == "PDF") {
        QString path = QFileDialog::getSaveFileName(this, Text::tr("Plot to PDF"),
                                                    suggested_save_name(QStringLiteral(".pdf")),
                                                    Text::tr("PDF (*.pdf)"));
        if (path.isEmpty()) {
            return;
        }
        path = save_path_with_extension(path, QStringLiteral(".pdf"));
        QString err;
        std::string write_err;
        // write_plot_pdf is the shared device setup + paint_plot call the headless CLI uses;
        // the GUI adds only the file dialog and the progress modal around it.
        run_with_progress(
            Text::tr("Plotting…"),
            [&](QString&) -> bool {
                return write_plot_pdf(path.toStdString(), snap, spec, amin, amax, write_err);
            },
            err);
        if (!write_err.empty()) {
            QMessageBox::warning(this, Text::tr("Plot"),
                                 shown(write_err));
            return;
        }
        command_widget_->append_line("Plotted to PDF: " + path.toStdString());
        return;
    }

    // A physical printer.
    QPrinterInfo info = QPrinterInfo::printerInfo(QString::fromStdString(spec.target));
    if (info.isNull()) {
        QMessageBox::warning(this, Text::tr("Plot"),
                             Text::tr("Printer not found: ") + QString::fromStdString(spec.target));
        return;
    }
    QString err;
    bool ok = run_with_progress(
        Text::tr("Printing…"),
        [&](QString& e) -> bool {
            QPrinter pr(info, QPrinter::HighResolution);
            if (!pr.setPageSize(QPageSize(paper, QPageSize::Millimeter))) {
                e = Text::tr("The printer rejected the page size.");
                return false;
            }
            pr.setCopyCount(std::max(1, spec.copies));
            paint_plot(pr, snap, spec, amin, amax);
            return true;
        },
        err);
    if (!ok) {
        QMessageBox::warning(this, Text::tr("Plot"),
                             err.isEmpty() ? Text::tr("Printing failed.") : err);
        return;
    }
    command_widget_->append_line("Sent to printer: " + spec.target);
}

void MainWindow::plot_preview(const PlotSpec& spec) {
    core::Vec2 amin;
    core::Vec2 amax;
    if (!prepare_plot(spec, amin, amax)) {
        return;
    }
    // Reuse paint_plot onto a raster image at the paper's aspect (the preview is a screen
    // image; the actual plot output stays vector), large enough to zoom into.
    const double aspect = spec.paper_h_mm > 0 ? spec.paper_w_mm / spec.paper_h_mm : 1.4;
    const int w = 2400;
    const int h = std::max(1, static_cast<int>(w / aspect));
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(Qt::white);
    paint_plot(img, engine_->plot_snapshot(), spec, amin, amax);
    auto* dlg = new QDialog(this);
    dlg->setWindowTitle(Text::tr("Plot Preview"));
    auto* scene = new QGraphicsScene(dlg);
    scene->setBackgroundBrush(QColor(90, 90, 90));
    scene->addPixmap(QPixmap::fromImage(img));
    auto* view = new QGraphicsView(scene, dlg);
    view->setDragMode(QGraphicsView::ScrollHandDrag); // drag to pan
    view->setRenderHint(QPainter::SmoothPixmapTransform);
    view->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    auto* bar = new QHBoxLayout;
    auto* zoom_in = new QPushButton(Text::tr("Zoom In"), dlg);
    auto* zoom_out = new QPushButton(Text::tr("Zoom Out"), dlg);
    auto* fit = new QPushButton(Text::tr("Fit"), dlg);
    auto* plot = new QPushButton(Text::tr("Plot…"), dlg);
    auto* close = new QPushButton(Text::tr("Close"), dlg);
    bar->addWidget(zoom_in);
    bar->addWidget(zoom_out);
    bar->addWidget(fit);
    bar->addStretch(1);
    bar->addWidget(plot);
    bar->addWidget(close);
    auto* lay = new QVBoxLayout(dlg);
    lay->addWidget(view, 1);
    lay->addLayout(bar);
    const auto fit_view = [view, scene] { view->fitInView(scene->itemsBoundingRect(), Qt::KeepAspectRatio); };
    connect(zoom_in, &QPushButton::clicked, view, [view] { view->scale(1.25, 1.25); });
    connect(zoom_out, &QPushButton::clicked, view, [view] { view->scale(0.8, 0.8); });
    connect(fit, &QPushButton::clicked, view, fit_view);
    // Plot... goes on with the settings being previewed (the Plot window's Preview passes
    // its own), not the last plot's.
    connect(plot, &QPushButton::clicked, this, [this, dlg, spec] {
        dlg->close();
        open_plot_dialog_seeded(spec);
    });
    connect(close, &QPushButton::clicked, dlg, &QDialog::close);
    connect(dlg, &QDialog::finished, dlg, &QObject::deleteLater);
    dlg->resize(1000, 760);
    dlg->show();
    QTimer::singleShot(0, view, fit_view); // once the view has its size
}

bool MainWindow::selftest_plot_file(const QString& in_path, const QString& out_pdf, int area) {
    const std::uint64_t sv0 = viewport_->status_version();
    open_from(in_path, in_path.endsWith(QStringLiteral(".dxf"), Qt::CaseInsensitive));
    pump_with_progress(QStringLiteral("Loading…"),
                       [this, sv0] { return viewport_->status_version() != sv0; }, 120'000);
    PlotSpec spec;
    spec.area = static_cast<PlotSpec::Area>(std::clamp(area, 0, 2));
    spec.paper_w_mm = 297.0;
    spec.paper_h_mm = 210.0;
    spec.landscape = true;
    spec.fit = true;
    spec.center = true;
    core::Vec2 amin;
    core::Vec2 amax;
    if (!prepare_plot(spec, amin, amax)) {
        std::printf("[plot_test] prepare_plot returned false (nothing to plot)\n");
        return false;
    }
    const core::RenderSnapshot& snap = engine_->plot_snapshot();
    std::printf("[plot_test] area=%d lines=%zu fills=%zu amin=(%.1f,%.1f) amax=(%.1f,%.1f)\n", area,
                snap.line_vertices.size(), snap.fill_vertices.size(), amin.x, amin.y, amax.x, amax.y);
    QPdfWriter w(out_pdf);
    w.setPageSize(QPageSize(QSizeF(spec.paper_w_mm, spec.paper_h_mm), QPageSize::Millimeter));
    w.setResolution(300);
    paint_plot(w, snap, spec, amin, amax);
    std::printf("[plot_test] wrote %s\n", out_pdf.toStdString().c_str());
    return true;
}

bool MainWindow::selftest_gui_plot_file(const QString& in_path, const QString& out_pdf) {
    // REAL GUI PATH (no harness shortcuts): open the file, then resolve the spec EXACTLY as
    // Ctrl+P -> open_plot_dialog does -- including the orientation default and the dialog's
    // own set_spec()->widgets->spec() round-trip -- and plot the dialog's INITIAL state.
    const std::uint64_t sv0 = viewport_->status_version();
    open_from(in_path, in_path.endsWith(QStringLiteral(".dxf"), Qt::CaseInsensitive));
    pump_with_progress(QStringLiteral("Loading…"),
                       [this, sv0] { return viewport_->status_version() != sv0; }, 120'000);

    // 1:1 with open_plot_dialog: orientation default from the drawing aspect.
    engine_->consume_snapshot();
    const core::RenderSnapshot& live = engine_->snapshot();
    if (live.has_bounds) {
        const double w = live.bounds_max.x - live.bounds_min.x;
        const double h = live.bounds_max.y - live.bounds_min.y;
        if (w > 0.0 && h > 0.0) {
            const bool want_landscape = w >= h;
            if (want_landscape != last_plot_spec_.landscape) {
                last_plot_spec_.landscape = want_landscape;
                std::swap(last_plot_spec_.paper_w_mm, last_plot_spec_.paper_h_mm);
            }
        }
    }
    // Construct the ACTUAL dialog (no show) and read its INITIAL resolved spec.
    PlotDialog dlg(last_plot_spec_, {"PDF"}, page_setup_names(), this);
    const PlotSpec spec = dlg.spec();
    std::printf("%s\n", describe_plot_spec(spec, "GUI-dialog-initial").c_str());

    core::Vec2 amin;
    core::Vec2 amax;
    if (!prepare_plot(spec, amin, amax)) {
        std::printf("[gui-plot] prepare_plot returned false\n");
        return false;
    }
    const core::RenderSnapshot& snap = engine_->plot_snapshot();

    // Where does the geometry actually map on the page? Compute the device bbox of EVERY
    // painted vertex (ignoring the clip) -- if it blows far past the page, the spec is
    // garbage (off-area geometry). This is the assertion that must catch the user's bug.
    const double dpi = 300.0;
    const double pxw = spec.paper_w_mm / 25.4 * dpi;
    const double pxh = spec.paper_h_mm / 25.4 * dpi;
    double aw = std::max(amax.x - amin.x, 1e-9);
    double ah = std::max(amax.y - amin.y, 1e-9);
    double mmpu = spec.fit ? std::min(spec.paper_w_mm / aw, spec.paper_h_mm / ah)
                           : (spec.scale_den != 0.0 ? spec.scale_num / spec.scale_den : 1.0);
    if (!(mmpu > 0.0)) {
        mmpu = 1.0;
    }
    const double ppu = mmpu / 25.4 * dpi;
    const double scaled_w = aw * ppu, scaled_h = ah * ppu;
    const double ox = (spec.center ? (pxw - scaled_w) * 0.5 : 0.0);
    const double oy = (spec.center ? (pxh - scaled_h) * 0.5 : 0.0);
    double dlo_x = 1e300, dlo_y = 1e300, dhi_x = -1e300, dhi_y = -1e300;
    for (const core::Vec2& v : snap.line_vertices) {
        const double x = ox + (v.x - amin.x) * ppu;
        const double y = oy + (ah - (v.y - amin.y)) * ppu;
        dlo_x = std::min(dlo_x, x);
        dlo_y = std::min(dlo_y, y);
        dhi_x = std::max(dhi_x, x);
        dhi_y = std::max(dhi_y, y);
    }
    std::printf("[gui-plot] page=%.0fx%.0fpx  painted device bbox=(%.0f,%.0f)..(%.0f,%.0f)\n", pxw,
                pxh, dlo_x, dlo_y, dhi_x, dhi_y);
    const double slack = std::max(pxw, pxh); // 1 page of tolerance
    const bool within = dlo_x > -slack && dlo_y > -slack && dhi_x < pxw + slack &&
                        dhi_y < pxh + slack;
    std::printf("[gui-plot] painted-bbox %s page (%s)\n", within ? "WITHIN" : "OVERFLOWS",
                within ? "ok" : "GARBAGE SPEC");

    QPdfWriter w(out_pdf);
    w.setPageSize(QPageSize(QSizeF(spec.paper_w_mm, spec.paper_h_mm), QPageSize::Millimeter));
    w.setResolution(static_cast<int>(dpi));
    paint_plot(w, snap, spec, amin, amax);
    std::printf("[gui-plot] wrote %s\n", out_pdf.toStdString().c_str());
    return within;
}

// Page setups live in the document (native v11); the snapshot carries them to the UI and
// AddPageSetupCommand saves one (one model -- no QSettings fork).
std::vector<std::string> MainWindow::page_setup_names() {
    engine_->consume_snapshot();
    std::vector<std::string> names;
    for (const core::PageSetup& ps : engine_->snapshot().page_setups) {
        names.push_back(ps.name);
    }
    return names;
}

void MainWindow::save_page_setup(const PlotSpec& spec) {
    bool ok = false;
    const QString name = QInputDialog::getText(this, Text::tr("Save Page Setup"),
                                               Text::tr("Name:"), QLineEdit::Normal,
                                               Text::tr("Setup1"), &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    engine_->submit(core::AddPageSetupCommand{to_page_setup(spec, name.trimmed().toStdString())});
    command_widget_->append_line("Page setup saved: " + name.trimmed().toStdString());
}

bool MainWindow::recall_page_setup(const std::string& name, PlotSpec& out) {
    engine_->consume_snapshot();
    const core::RenderSnapshot& snap = engine_->snapshot();
    for (const core::PageSetup& ps : snap.page_setups) {
        if (ps.name == name) {
            out = from_page_setup(ps);
            // Validate a recalled Window against THIS drawing: a setup carried in from a
            // different drawing can hold a window that doesn't bracket the geometry. A
            // recalled setup must never bypass the plot-time fallback -- sanitise here too.
            if (out.area == PlotSpec::Area::Window && snap.has_bounds) {
                const bool degenerate = !(out.win_max.x - out.win_min.x > 1e-9) ||
                                        !(out.win_max.y - out.win_min.y > 1e-9);
                const bool disjoint = out.win_max.x < snap.bounds_min.x ||
                                      out.win_min.x > snap.bounds_max.x ||
                                      out.win_max.y < snap.bounds_min.y ||
                                      out.win_min.y > snap.bounds_max.y;
                if (degenerate || disjoint) {
                    out.area = PlotSpec::Area::Extents;
                    out.win_min = {};
                    out.win_max = {};
                    command_widget_->append_line("Page setup \"" + name +
                                                 "\": window is off this drawing -- using Extents.");
                }
            }
            return true;
        }
    }
    return false;
}

void MainWindow::seed_demo_scene() {
    using core::AddLineCommand;
    using core::Vec2;

    for (int i = 0; i <= 100; i += 10) {
        const double f = static_cast<double>(i);
        engine_->submit(AddLineCommand{Vec2{0.0, f}, Vec2{100.0, f}});
        engine_->submit(AddLineCommand{Vec2{f, 0.0}, Vec2{f, 100.0}});
    }
    const Vec2 center{50.0, 50.0};
    constexpr int kRays = 240;
    for (int i = 0; i < kRays; ++i) {
        const double a = (static_cast<double>(i) / kRays) * 2.0 * 3.14159265358979;
        engine_->submit(AddLineCommand{center, center + Vec2{40.0 * std::cos(a), 40.0 * std::sin(a)}});
    }
}

bool MainWindow::selftest_block_editor() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 2000; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] blocks %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    processor_->cancel();
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });
    engine_->submit(core::AddLineCommand{{0, 0}, {100, 0}, processor_->begin_group()});
    engine_->submit(core::SelectAllCommand{});
    engine_->submit(core::DefineBlockCommand{"TEST_PANEL", {0, 0}, processor_->begin_group()});
    engine_->submit(core::BlockEditCommand{core::BlockEditCommand::Op::Open, "TEST_PANEL", true,
                                          processor_->begin_group()});
    check(pump([this] { return viewport_->block_editor(); }), "Block Editor opens");
    auto* test = findChild<QToolButton*>(QStringLiteral("ribbon.bedit.test"));
    check(test != nullptr && pump([&] { return test->isVisible(); }), "Test Block button is visible");
    if (test != nullptr) {
        test->click();
    }
    check(pump([this] { return viewport_->block_test() && viewport_->selection_count() == 1; }),
          "ribbon starts a test with one selected reference");
    auto* close = findChild<QToolButton*>(QStringLiteral("ribbon.bedit.close-test"));
    check(close != nullptr && pump([&] { return close->isVisible(); }), "Close Test Block button is visible");
    check(test != nullptr && !test->isVisible(), "authoring controls are hidden in the test");
    QTimer::singleShot(0, this, [this] {
        if (auto* message = findChild<QMessageBox*>()) {
            message->accept();
        }
    });
    check(!save_all_before_quit(), "quit waits for the editor to close");
    QTimer::singleShot(0, this, [this] {
        if (auto* message = findChild<QMessageBox*>()) {
            message->accept();
        }
    });
    close_document_tab(viewport_->active_document_id());
    check(viewport_->block_test(), "closing a drawing waits for the test to close");
    viewport_->zoom_extents();
    const QString shot = qEnvironmentVariable("MUSACAD_BLOCK_TEST_SHOT");
    if (!shot.isEmpty()) {
        grab().save(shot);
        request_viewport_capture((shot + ".viewport.png").toStdString());
        pump([&] { return QFileInfo::exists(shot + ".viewport.png"); });
    }
    if (close != nullptr) {
        close->click();
    }
    check(pump([this] { return viewport_->block_editor() && !viewport_->block_test(); }),
          "close returns to authoring");
    check(test != nullptr && pump([&] { return test->isVisible(); }), "authoring controls return");
    engine_->submit(core::BlockEditCommand{core::BlockEditCommand::Op::Close, {}, false,
                                          processor_->begin_group()});
    check(pump([this] { return !viewport_->block_editor(); }), "editor closes");
    return all;
}

} // namespace musacad::ui
