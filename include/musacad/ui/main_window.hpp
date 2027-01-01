// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QVariant>
#include <QMap>
#include <QMainWindow>
#include <QImage>
#include <QByteArray>
#include <QString>
#include <QStringList>

#include "musacad/core/io/dxf.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/drawing_lock.hpp"
#include "musacad/core/io/recovery.hpp"
#include "musacad/command/tracking.hpp"
#include "musacad/modules/manifest.hpp"
#include "musacad/core/properties_palette.hpp"
#include "musacad/ui/qt_image_decoder.hpp"
#include "musacad/ui/image_export.hpp"
#include "musacad/ui/plot.hpp"
#include "musacad/ui/update_checker.hpp"
#include "musacad/ui/viewport_modes.hpp"

class QTimer;
class QDockWidget;
class QLabel;
class QAction;
class QPushButton;
class QToolButton;
class QComboBox;
class QEvent;
class QObject;
class QCloseEvent;
class QTabBar;
class QTabWidget;
class QToolBar;
class QMenu;
class QListWidget;
class QPoint;
class QJsonObject;

namespace musacad::command {
class CommandOutput;
class CommandProcessor;
class ViewControl;
struct InsertTableSettings;
struct DataExtractionSettings;
struct QLeaderSettings;
}

namespace musacad::ui {

class PlotDialog;
class PlotDrawing;

class ViewportWindow;
class CommandLineWidget;
class RibbonBar;
class OpenRequests;
class ParameterDialog;
class PropertiesPanel;
class DynInput;
class FanoutOutput;
class QtFontEngine;

/// The application's top-level window: an AutoCAD-2023-style Ribbon frame
/// (Quick Access Toolbar + tabbed ribbon panels + file/layout tabs), an OpenGL
/// viewport in the centre, the command-line palette, and a status bar with mode
/// toggle buttons and the live coordinate readout.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    /// Prints the widget tree and fires the Line/Circle ribbon buttons (for
    /// headless structural verification).
    void dump_ui();
    /// The interface as data, for `musacad --dump-wiki-data`: every ribbon tab, panel and
    /// tool with the command it starts (placeholders for the tools Musa CAD does not have
    /// yet), the Quick Access Toolbar, and every keyboard shortcut the window answers to.
    [[nodiscard]] QJsonObject wiki_ui_data() const;
    /// The drawing area as the commands see it, for `musacad --dump-wiki-data`: it reads
    /// the settings a fresh window starts with (the running object snaps, the selection
    /// settings ...) so the documented defaults are the real ones.
    [[nodiscard]] command::ViewControl* view_control() const;
    /// `musacad --script`: opens `drawing` ("" = a new one) in this window, which is never
    /// shown, runs the script and reports each message on stdout. Returns an exit code of the
    /// command line: 0, 2 (the drawing), 5 (the script), with the reason in `error`.
    int run_script_headless(const QString& script, const QString& drawing, bool dxf, std::string& error);
    /// Developer capture of the GL viewport's next frame to a PNG (see ViewportWindow).
    void request_viewport_capture(const std::string& png_path);

    /// Real-window self-test: select an entity, post a Delete key event, and
    /// confirm it is erased. Returns true on success.
    bool selftest_delete();

    /// Real-window self-test: drive Scale (on a selected polyline) and Chamfer (a
    /// rectangle corner) through the real command line, and confirm the geometry
    /// changes AND the engine's result message reaches the command-line scrollback.
    bool selftest_modify();

    /// Real-window self-test: open the ARRAY dialog, set fields, accept, and
    /// confirm the array reaches the engine and grows the rendered geometry.
    bool selftest_dialog();

    /// Real-window self-test: save the drawing, New (clears + dirty cleared),
    /// reopen it, and confirm geometry returns and the title/dirty flag track.
    bool selftest_persist();

    /// Real-window self-test: the dark palette/style propagate to freshly-created
    /// dialogs (file picker, message box), so the UI is visually consistent.
    bool selftest_theme();

    /// Real-window self-test: the Layer Manager creates a layer, sets it current,
    /// toggles it off (hiding geometry) -- all via the dialog, observed in the
    /// published snapshot.
    bool selftest_layers();

    /// Real-window self-test: place TEXT and a DIMLINEAR via the command line,
    /// confirm they render, and the DIMSTYLE dialog uses the dark palette.
    bool selftest_annotation();

    /// Real-window self-test: grips show on selection, a grip drag previews without
    /// mutating the store, commits on release, undo restores; dim-line-offset drag.
    bool selftest_grips();

    /// Real-window self-test: create MTEXT (two corners + text) and QLEADER (arrow
    /// + vertices + text) via the command line; both render.
    bool selftest_mtext();
    bool selftest_drafting();
    bool selftest_input();
    bool selftest_qat();
    bool selftest_tool_palettes();
    bool selftest_ribbon_order();
    bool selftest_workspace_ribbon();
    bool selftest_page_setups();
    bool selftest_modules();    ///< a module's form and the Modules window
    bool selftest_batch_plot(); ///< PUBLISH, SMARTPLOT and the plotters
    bool selftest_block_editor();
    /// Real-window self-test: PR palette multiplicity (none/one/many-same/mixed),
    /// universal + text property edits via the panel, observed store change + undo.
    bool selftest_properties();
    /// Real-window self-test: PR linetype dashes the entity (Ph22 gap closed) and
    /// LTSCALE re-dashes live; Continuous renders solid.
    bool selftest_linetype();
    /// Real-window self-test: PR dimension per-dim overrides (set/reset/undo/multi).
    bool selftest_dim_properties();
    /// Real-window self-test: Dynamic Input (toggle, type-at-cursor, exact length,
    /// and THE focus rule -- Delete/typing-guard/Esc still correct with DYN on).
    bool selftest_dyn();
    /// Update discovery, ribbon placement, details and skipped-version behavior.
    bool selftest_updates();
    /// Real-window self-test for the commands added in the STRETCH/tables/arrays pass:
    /// STRETCH through the GUI with ORTHO ON (the setting that used to defeat it),
    /// table cell editing and row resize, POLYGON, DIVIDE, BREAK and ARRAYPATH. Each is
    /// driven through the real CommandProcessor, so it exercises the same path a user's
    /// keystrokes take rather than submitting engine commands directly.
    bool selftest_commands();
    /// Real-window capture: drive a RECTANGLE/LINE/CIRCLE rubber-band with DYN on,
    /// print the anchor->project->tip-geometry diagnostic, and grab the app region to
    /// `out_png` for eyes-on verification of the on-geometry tooltips. `kind`: 0 REC,
    /// 1 LINE, 2 CIRCLE. Returns true if the tips landed on their geometry anchors.
    bool dyn_shot(int kind, const std::string& out_png);
    /// Real-window STRETCH capture, driven entirely by synthetic MOUSE events through the
    /// viewport's own handlers -- a right-to-left crossing drag at "Select objects:", a
    /// right-click to finish, a click for the base point, a move (the live preview), a
    /// click to commit -- grabbing a PNG at each stage into `out_dir`.
    bool stretch_shot(const std::string& out_dir);
    /// Real-window capture for the OFFSET-polyline fix + JOIN. Builds geometry, runs the
    /// op, zooms to extents, and grabs the app region. `kind`: 0 rectangle offset inward,
    /// 1 filleted-rectangle offset, 2 open-polyline offset, 3 over-large offset (graceful
    /// failure message), 4 JOIN four lines -> closed polyline -> uniform offset.
    bool offset_shot(int kind, const std::string& out_png);
    /// Real-window capture for multi-document (Phase A). `kind`: 0 two tabs (content +
    /// empty, dirty markers), 1 per-tab view preserved across a switch, 2 close-dirty
    /// Save/Discard/Cancel prompt, 3 Open makes a new tab (original intact), 4 undo
    /// per-tab. Sets up the scenario, then grabs the app region for eyes-on review.
    bool multidoc_shot(int kind, const std::string& out_png);
    /// Real-window capture for the TEXT-QUALITY phase: builds a representative title
    /// block (border + mixed-case single-line TEXT + a lowercase MTEXT note), zooms to
    /// fit, saves the scene to `<out_png>.musa` for the plot-unchanged proof, and grabs
    /// the app region. `kind` 0 = title block. Used for the before/after stroke-text
    /// comparison; the scene is rendering-neutral (same geometry before and after).
    bool text_shot(int kind, const std::string& out_png);
    /// Real-window capture for MATCHPROP / MA. `kind`: 0 cross-kind universal (line ->
    /// circle), 1 within text family (TEXT -> MTEXT), 2 within dim family (overrides), 3
    /// the Settings dialog (Color unchecked), 4 skips inapplicable (TEXT -> LINE, universal
    /// only). Builds the scene, runs the match, zooms, and grabs the app region.
    bool matchprop_shot(int kind, const std::string& out_png);
    /// Real-window capture for LTSCALE / CELTSCALE. `kind`: 0 Center geometry at LTSCALE 1.0
    /// (before), 1 same at LTSCALE 0.5 (after), 2 three short Center lines with the middle
    /// at CELTSCALE 0.3, 3 the user's ~22-unit Center line solid vs CELTSCALE 0.25. Saves
    /// the scene to "<out>.musa" for the plot-consistency proof.
    bool ltscale_shot(int kind, const std::string& out_png);
    /// Real-window capture for DYN COMMAND CONTROL (canvas mode). Sends Esc/Enter/Space
    /// through the app-wide event filter while a command is active and reports whether they
    /// reach the command processor. `kind`: 0 Esc cancels a LINE mid-rubber-band (even with a
    /// pending typed value), 1 Enter ends a LINE at a next-point prompt, 2 Enter two-step
    /// (commit a typed length, then end), 3 a ribbon click cancels the active command and
    /// starts the new one. Returns true if the expected dispatch happened.
    bool cmdctl_shot(int kind, const std::string& out_png);
    /// Real-window capture for MLeader text-family PR + text control codes. `kind`: 0 MLeader
    /// selected -> PR shows General + a Text section (font/height/justify) + a clean Color row,
    /// 1 MATCHPROP TEXT(height 5) -> MLeader label adopts the height, 2 MATCHPROP MLeader ->
    /// MLeader (label + leader props copy), 3 TEXT "%%c50 H7 %%p0.02" -> diameter/plus-minus,
    /// 4 MTEXT "\\U+2300 50" -> diameter via the Unicode escape, 5 TEXT "Pipe %%oOD%%o" overline.
    bool mleader_text_shot(int kind, const std::string& out_png);
    /// Real-window capture for HATCH. `kind` 0: a closed polyline -> SOLID hatch (selected),
    /// with the Properties palette showing the Hatch section. Prints a PASS/FAIL diagnostic.
    bool hatch_shot(int kind, const std::string& out_png);
    /// Real-window capture for the Ribbon (Phase A). `kind` 0: the ribbon with real SVG
    /// icons; 1: a forced hover tooltip on the LINE button (name + alias + description).
    bool ribbon_shot(int kind, const std::string& out_png);
    /// The Flathub / README screenshots (tools/screenshots/capture.sh): the drawings in
    /// `dir` open in tabs, one scene per `kind` (0 overview with the Properties palette,
    /// 1 architectural, 2 mechanical, 3 the Hatch Editor, 4 a command typed at the
    /// cursor, 5 PLINE with Dynamic Input and polar tracking), written to `out_png`.
    bool listing_shot(int kind, const std::string& dir, const std::string& out_png, QSize size = {1000, 700});
    /// Real-window self-test: parametric CIRCLE/RECTANGLE/ROTATE dialogs collect +
    /// submit the existing Command; the typed path converges; undo restores.
    bool selftest_param_dialogs();
    /// Real-window self-test: split into two tiles, click the right one (it becomes
    /// current), zoom it (the left keeps its view), then back to a single viewport.
    bool selftest_vports();
    /// Real-window self-test: the SCALE band -- after the base point the cursor scales
    /// the selection through the engine's preview (every kind, re-tessellated), Esc ends
    /// it with the drawing untouched; ROTATE the same. MUSACAD_SCALE_SHOT=<png> captures
    /// the band as drawn.
    bool selftest_scale_band();
    /// Real-window self-test: DWG import/export via a MOCK external converter --
    /// discovery, off-thread convert, fail-safe load, gap catalog, export round-trip.
    bool selftest_dwg();
    bool selftest_open_files(); // open_tests.cpp
    bool selftest_terminal_command(); // open_tests.cpp
    bool selftest_language();   // translate_tests.cpp
    /// Headless plot of a real file through the EXACT app path (engine load -> prepare_plot
    /// -> paint_plot to PDF), bypassing the file dialogs. `area`: 0 Display, 1 Extents,
    /// 2 Window. For diagnosing plot output without the GUI.
    bool selftest_plot_file(const QString& in_path, const QString& out_pdf, int area);
    /// Headless reproduction of the REAL Ctrl+P GUI path: open the file, resolve the spec
    /// exactly as open_plot_dialog (orientation + the dialog's set/get round-trip), plot the
    /// dialog's INITIAL state, and assert the painted geometry maps within the page.
    bool selftest_gui_plot_file(const QString& in_path, const QString& out_pdf);

    /// Open a drawing into a new tab by submitting the EXISTING OpenDocumentCommand
    /// (the same geometry-thread path File ▸ Open uses -- there is no second load
    /// path). Public so `musacad <file>` can hand the CLI's argument straight in.
    /// `source`: the DWG that `path` was converted from, whose name and folder it gets.
    void open_from(const QString& path, bool dxf, const QString& source = {});
    /// Open a .musa, .dxf or .dwg drawing, whichever it is (io::drawing_kind), in a new tab.
    void open_drawing(const QString& path);
    void open_drawings(const QStringList& paths);
    /// From now on drawings opened from the file manager come to this window. main() calls it
    /// for an interactive session only.
    void start_open_requests();

    /// Start the background update check (once a day, when the Options allow it) and
    /// restore an update found earlier. main() calls this for an interactive session only
    /// -- never under the self-test and capture harnesses.
    void start_update_checks();

    /// AppImage and macOS app: make `musacad` work in a terminal, or point it at this copy.
    void start_terminal_command();
    /// Where crash reports are kept, and the lines that open every report (version,
    /// installation, system, Qt, display).
    [[nodiscard]] static QString crash_report_dir();
    [[nodiscard]] static std::string crash_report_about();
    /// The reports a crash left (paths): offered to save and send, on start.
    void offer_crash_reports(const QStringList& paths);
    /// Start the automatic saves (SAVETIME). main() calls this for an interactive session
    /// only, like the update check.
    void start_autosave();
    /// From now on a drawing that is open here says so to others, and opening one that is
    /// open elsewhere asks first.
    void start_drawing_locks();
    /// The drawings a session that ended without a normal exit left: offered to open again.
    void offer_recovered_drawings();
    /// The program's own command line (after the program name), kept by main() so that a
    /// restart on the software renderer opens what this run was asked to (#98).
    void set_launch_arguments(const QStringList& args) { launch_arguments_ = args; }
    /// Once the program has ended: the drawings to open when it was asked to start again, or nothing.
    [[nodiscard]] const std::optional<QStringList>& restart_with() const noexcept { return restart_with_; }
    /// The application menu's "Save Bug Report…": a report now, with nothing crashed.
    void save_bug_report();

protected:
    /// Application-wide Delete/Backspace handling (erase selection unless a text
    /// field is focused).
    bool eventFilter(QObject* watched, QEvent* event) override;
    /// Quit guard: prompt to save every dirty document before the window closes.
    void closeEvent(QCloseEvent* event) override;

private:
    std::optional<QStringList> restart_with_;
    QPushButton* restart_pill_ = nullptr;
    QStringList modules_at_start_; ///< as modules_in_folder() gave them
    QString language_at_start_;
    QStringList launch_arguments_;
    /// No OpenGL 4.5 from the graphics driver (#98): run this program again on the software
    /// renderer -- Mesa's llvmpipe on Linux, where the process replaces itself (exec), so a
    /// Flatpak sandbox lives on; Qt's opengl32sw on Windows, as a new process -- and say whether
    /// it did (on Linux a success does not return). Never from a run that already is that
    /// restart, under a developer hook, or on macOS (no software renderer there gives 4.5).
    bool restart_with_software_gl();
    void seed_demo_scene();

    // --- multi-document tab strip (Phase A) --------------------------------
    void sync_document_tabs();                  ///< mirror the engine's doc list into FileTabs
    void sync_layout_tabs();                    ///< mirror the layout table + active space into LayoutTabs
    void layout_tab_menu(int index, QPoint global); ///< right-click: New / Rename / Delete
    void create_new_tab();                      ///< File->New / "+" : a new untitled tab
    void switch_to_document(std::uint64_t id);  ///< click/Ctrl+Tab: cancel-on-switch + Switch cmd
    void close_document_tab(std::uint64_t id);  ///< ×/Ctrl+F4: dirty prompt, then Close cmd
    void cycle_document(int dir);               ///< Ctrl+Tab (+1) / Ctrl+Shift+Tab (-1)
    /// Tab-to-tab drag: if `global_pos` lands on a different document's tab, transfer the
    /// current selection there (copy -> switch -> paste). Returns true if it transferred.
    [[nodiscard]] bool drop_selection_on_tab(QPoint global_pos);
    /// Prompt Save/Discard/Cancel for one document (queues the Save). Returns false on Cancel.
    bool prompt_save_document(std::uint64_t id, const QString& name, const QString& path);
    [[nodiscard]] QString active_doc_path() const; ///< the active document's native path ("")
    /// The name a save dialog starts with: the drawing's name with `ext` (".musa", ".pdf" ...),
    /// in its folder when it has one. The file portal saves exactly the name picked, so the
    /// extension has to be in the dialog already (#109).
    [[nodiscard]] QString suggested_save_name(const QString& ext) const;
    [[nodiscard]] QString active_doc_name() const; ///< the active document's display name
    void build_ribbon();
    /// The ribbon's Properties controls (ribbon_layout.cpp): apply a pick, mirror the state.
    void apply_property_combo(core::PropertyId id, int index);
    void refresh_property_combos(bool force = false);
    void build_contextual_tabs();   ///< Hatch/Text/Block editor tabs (shown reactively)
    void sync_ribbon_context();     ///< re-evaluate contextual-tab predicates on selection change
    void fill_contextual_fields(const core::SelectionSummary& s); ///< the selection's values in them
    QWidget* build_central();
    void build_status_bar();
    QAction* make_mode_action(const QString& text, int func_key, bool initial,
                              const QString& description);

    // ARRAY command dialog (AutoCAD-style parametric input). Draw/transform commands
    // are interactive (ribbon starts the command, pick on screen); the cursor value
    // surface is Dynamic Input (Ph25), which mirrors the command line.
    void open_array_dialog();
    void open_rotate_dialog();
    void open_scale_dialog();
    void open_osnap_settings_dialog();
    void submit_array_from_dialog(const ParameterDialog& dlg);

    // Double-click text editor: a dark-themed modal editor pre-filled with the
    // entity's content; on confirm submits an EditTextContentCommand at (wx,wy).
    int edit_mtext(core::Vec2 at, std::string& content, double height, const std::string& font,
                   int& attach);
    void open_text_editor(double wx, double wy, double pick_radius, const std::string& content,
                          bool multiline, double height = 2.5, const std::string& font = {}, bool table_cell = false,
                          int attach = -1);

    // VPORTS: apply one of the standard tiled-viewport configurations to the whole model
    // window (the View tab's Viewport Configuration list); the current view is kept in
    // every tile.
    void apply_vport_configuration(const char* kind);
    /// Starts the command of the module that drew the block, for the one at the point. False when
    /// none of the modules did.
    bool edit_with_module(std::uint16_t block, core::Vec2 at);
    // Block attributes: the Enhanced Attribute Editor (EATTEDIT / double-click) for one
    // reference, and the Block Attribute Manager (BATTMAN) for a definition.
    void open_attribute_editor(core::EntityHandle handle, std::uint16_t block,
                               const std::vector<std::string>& values);
    void open_block_attribute_manager();

    // Annotation (UI side: dimension-style dialog).
    void open_dimstyle_dialog();
    // The system clipboard: a copy goes out as Musa CAD objects and a picture; a paste
    // takes what is there (objects from any Musa CAD window, an image, text).
    void export_to_system_clipboard(const core::ClipboardExport& e);
    void open_find_dialog(); ///< FIND: Find and Replace
    void open_layer_walk_dialog(); ///< LAYWALK
    void open_text_style_dialog(); ///< STYLE
    void open_view_manager();      ///< VIEW
    void open_layer_states_manager(); ///< LAYERSTATE
    int open_dim_inspect_dialog(core::DimInspectCommand& io); ///< DIMINSPECT (1 OK, 0 cancelled)
    void open_table_style_dialog(); ///< TABLESTYLE
    void open_mleader_style_dialog(); ///< MLEADERSTYLE
    void open_sysvar_dialog();        ///< SYSVDLG (Express Tools, #77)
    void install_extended_tooltips(); ///< the ribbon tools' second-stage tooltips (#78)
    void open_mline_style_dialog();   ///< MLSTYLE
    void open_block_editor_dialog();  ///< BEDIT: Edit Block Definition
    // The user's own command aliases, a PGP file in the settings folder (ALIASEDIT, REINIT).
    static QString user_pgp_path();
    /// The modules in the user's folder: their commands, before the ribbon shows them.
    void load_modules();
    void add_module_commands(); ///< again when the command table was made anew
    QString load_user_aliases(); ///< reads the file again; says what it found
    void open_alias_editor();    ///< ALIASEDIT
    void open_cui_dialog();      ///< CUI: keyboard shortcuts of the user's own
    void apply_user_shortcuts(); ///< the saved ones made live (QSettings shortcuts/map)
    std::vector<QAction*> user_shortcut_actions_;
    int open_tolerance_dialog(std::vector<std::string>& cells); ///< TOLERANCE (1 OK, 0 cancelled)
    int open_field_dialog(std::string& code);                   ///< FIELD (1 OK, 0 cancelled)
    void open_data_link_manager();                              ///< DATALINK
    std::vector<core::DataLink> pending_data_links_; ///< the Data Link Manager's list as edited
    bool user_aliases_applied_ = false;
    std::string prepare_paste();
    bool paste_at(core::Vec2 at, bool original);
    QByteArray last_clipboard_token_;
    /// When a copy or cut was last sent to the engine and its export has not come back
    /// yet: a paste then takes the engine's own clip, not what the system clipboard still
    /// holds from before (zero: none in flight).
    std::chrono::steady_clock::time_point copy_sent_at_{};
    QImage pending_paste_image_;
    QString pending_paste_text_;

    // MATCHPROP Settings: modal category dialog (dark palette) opened via "S" at the
    // destination prompt; choices persist in QSettings for the session. read_match_filter
    // is what the running MATCHPROP command reads for each target (via the viewport).
    void open_matchprop_dialog();
    /// QSELECT (one condition) / FILTER (several conditions, all of which must hold).
    void open_quick_select_dialog(bool filter);
    /// PURGE: the unused table entries by category, checked off and purged.
    void open_purge_dialog();
    /// UNITS: the Drawing Units dialog (length, angle, insertion scale, direction).
    void open_units_dialog();
    /// QUICKCALC: the calculator palette (modeless; CAL's expressions, a number pad,
    /// scientific functions, unit conversion, paste to the command line).
    void open_quickcalc_dialog();
    /// DWGPROPS: General, Summary, Statistics and Custom.
    void open_dwgprops_dialog();
    [[nodiscard]] core::MatchPropFilter read_match_filter() const;
    void write_match_filter(const core::MatchPropFilter& f);

    // Layers (UI side: dialog + ribbon combo; issues commands, never the store).
    void open_layer_dialog();
    void set_selection_color();
    void sync_layer_combo();
    void sync_style_combos(); ///< Annotate's Text Style and Dimension Style combos
    void toggle_command_history(); ///< F2: the whole command history in a window, hidden command line or not
    void toggle_properties();      ///< PR: show/hide the Properties palette dock
    void sync_properties_panel();  ///< push the latest selection summary to the panel
    void set_dyn_enabled(bool on); ///< F12: enable/disable Dynamic Input (persisted)
    /// Per-frame cursor tick. The viewport's cursor signals arrive once per mouse event,
    /// and everything they used to drive directly -- the status-bar coordinate readout
    /// (a repaint), the DYN box's window move, its text refresh and two focus passes --
    /// cost ~4 ms per event on the UI thread. A real mouse reports faster than that, so
    /// the event queue backed up and the crosshair and rubber band trailed the pointer.
    /// The signals now only record the latest values and arm this single-shot timer;
    /// the work runs at most once per ~frame, on whatever the cursor is doing NOW.
    void arm_cursor_tick();
    void cursor_tick();
    void reposition_dyn(double local_px, double local_py); ///< anchor near the cursor
    void refocus_dyn();            ///< re-acquire DYN field focus after a viewport pick
    /// Pick the active DYN surface: during a tip-driven rubber-band (RECT/LINE/CIRCLE)
    /// the on-geometry tooltips take over and the cursor box hides; otherwise (keyword
    /// entry / idle / commands without tips) the box shows. One place to type per step.
    void update_dyn_surfaces();

    // Persistence (UI side: file dialogs + messages; never touches the store).
    void file_new();
    void file_open();
    void file_save();      // Save (Save As if untitled)
    void file_save_as();
    void file_import_dxf();
    void file_export_dxf();
    // Sandboxed builds (Flatpak) reach the user's files through the document portal, which
    // grants exactly the file picked in a dialog -- not its folder. These three keep the
    // file flows correct under that rule; outside a portal grant they change nothing.
    /// A chosen save path with `ext` (".musa", ".dxf", ...) appended when the name lacks it
    /// -- except for a portal grant, where only the name typed in the dialog is writable
    /// (any other name becomes a hidden temporary on the host): it is kept as typed.
    QString save_path_with_extension(QString path, const QString& ext);
    /// Opening through the portal: when the drawing loads xrefs or images kept beside it,
    /// offer to grant its folder and open it from there, where they resolve as usual.
    /// Returns the path to open ("" = the user cancelled).
    QString open_path_with_references(const QString& path, bool dxf);
    /// DXF export through the portal: embedded images go out as files beside the DXF,
    /// which a single-file grant cannot hold, so offer to grant the destination folder and
    /// export into it. Returns the path to write ("" = the user cancelled).
    QString export_path_with_images(const QString& path);
    // DWG via an external converter subprocess (LGPL-clean: never linked/bundled).
    // Import = convert DWG->DXF then the existing fail-safe DXF load; export =
    // existing DXF export then convert DXF->DWG. Conversion runs off the UI thread.
    void file_import_dwg();
    /// Convert and open a DWG. `log_beside` keeps what was skipped in a file next to it.
    void open_dwg(const QString& dwg, bool log_beside);
    /// Files dropped on the window, or handed over by Finder. True when the event was one.
    bool file_event(QEvent* event);
    void file_export_dwg();
    /// "DWG Converter Setup" dialog: shows the detected converter, lets the user
    /// Browse to one / auto-detect on PATH / open the download pages, and saves the
    /// io/dwg_converter_path setting. (No auto-download: a GPL/proprietary converter
    /// can't be fetched+installed for the user -- licensing/EULA/platform/security.)
    void configure_dwg_converter();
    /// Download ODA File Converter from the Open Design Alliance into Musa CAD's data
    /// directory (after the user accepts its terms), unpack it, and make it the DWG
    /// converter. Returns the installed program, or "" when declined or failed.
    QString download_dwg_converter();
    /// No-converter dead-end recovery: show the hint with a "Configure…" button.
    /// Returns true if the user chose to configure (caller should re-discover).
    bool offer_dwg_setup(const QString& title);

    // --- Plot / print (Phase 30) -------------------------------------------
    /// Open the PLOT dialog (PDF + printers). Wired to PLOT/PRINT + Ctrl+P + the ribbon.
    void show_about(); // Help -> About: logo + name + version + build stamp + LGPL
    /// OPTIONS (OP): the application settings -- the update check and the performance
    /// overlay. Persisted in QSettings.
    void open_options_dialog();
    /// Help -> Check for Updates: a check the user asked for, so it always answers
    /// (update found, up to date, or why it could not tell).
    void check_for_updates();
    /// The status-bar indicator for an update found by a check; hidden when there is none
    /// or the user skipped that version.
    void show_update_indicator(const UpdateChecker::Result& result);
    void on_update_check_finished(const UpdateChecker::Result& result);
    /// The quit guard: prompt to save every unsaved drawing and flush the saves. False
    /// when the user cancelled (closeEvent and the in-place update both stop there).
    bool save_all_before_quit();
    /// The performance overlay: frame rate + frame time in the viewport corner, and the
    /// frame rate + build stamp in the title bar. Off by default (a user setting).
    void set_performance_overlay(bool on);
    void open_plot_dialog();
    void open_plot_dialog_seeded(const PlotSpec& seed); // re-opens after a window pick
    /// What PLOT starts from on the sheet in front: a layout's paper 1:1, the whole sheet;
    /// in model space the last plot's settings, the paper turned to the drawing.
    [[nodiscard]] PlotSpec current_plot_seed();
    /// Sets `spec` to plot a layout's whole sheet, 1:1.
    static void sheet_of(const core::LayoutInfo& layout, PlotSpec& spec);
    void export_pdf(); ///< EXPORTPDF: the sheet in front to a PDF file
    void export_picture(PictureFormat format); ///< PNGOUT, JPGOUT, SVGOUT: asks for the area, size and file
    // Scripts (SCRIPT, script_host.cpp). The runner types an entry, waits for the engine, and
    // types the next.
    void init_scripts();
    void choose_script();
    bool continue_script(bool from_start); ///< RESUME, RSCRIPT
    void interrupt_script();               ///< Escape
    void script_said(const std::string& message);
    /// A script run with no window: stops the script at this line, saying `name` is a window.
    /// False when a window is there to open it.
    bool script_needs_window(const std::string& name);
    void pump_script();
    void finish_script();
    void sync_from_engine(); ///< the published state into the processor and the panels
    class ScriptControl;
    std::unique_ptr<OpenRequests> open_requests_;
    std::shared_ptr<ScriptControl> script_; ///< shared_ptr: the type is complete only in script_host.cpp
    bool script_waits_ = false; ///< something was submitted that the next entry may depend on
    std::shared_ptr<const core::FieldObject> field_object_; ///< the object picked for FIELD
    void open_spell_dialog(); ///< SPELL: Check Spelling
    void open_visibility_states(); ///< BVSTATE: Visibility States
    void open_transmit(); ///< ETRANSMIT: the drawing and every file it uses, in a folder or ZIP file
    void export_image() { export_picture(PictureFormat::Png); }
    void export_svg() { export_picture(PictureFormat::Svg); }
    /// Writes the page `spec` describes; false with a reason in `error`.
    bool write_picture(const QString& path, PictureFormat format, PlotSpec spec, double dpi, std::string& error);
    /// The part of the drawing a picture shows. False when there is nothing.
    [[nodiscard]] bool picture_area(const PlotSpec& spec, core::Vec2& amin, core::Vec2& amax);
    void publish();    ///< PUBLISH: the sheets chosen, to a PDF, a PDF each or a printer
    void smart_plot(); ///< SMARTPLOT: the same with the sheets found by their title block frames
    void open_plotters(); ///< PLOTTERMANAGER
    void open_modules();  ///< MODULES
    /// The Restart button in the header, while something waits for the next start: modules that
    /// were installed, updated or removed, or another language.
    void update_restart_pill();
    [[nodiscard]] bool modules_changed() const;
    void restart_program(); ///< asks to save, closes and starts again with the saved drawings
    void open_batch_plot(bool smart);
    [[nodiscard]] std::shared_ptr<PlotDrawing> plot_drawing(); ///< a copy of the drawing in front, to plot from
    void open_page_setup_manager(); ///< PAGESETUP
    /// The Plot window's Edit: that table's editor, or the Plot Style Manager.
    void edit_plot_style_of(PlotDialog* dialog, const QString& file);
    [[nodiscard]] bool pick_plot_color(QWidget* parent, core::Rgb& color);
    void import_page_setups(QWidget* parent, const QString& source = {});
    void show_navbar(bool on);      ///< NAVBAR
    // Workspaces (WORKSPACE, WSCURRENT, WSSAVE, the status bar's Workspace Switching): the
    // palettes, the ribbon and the Quick Access Toolbar as they were saved.
    QVariantMap capture_workspace() const;
    void apply_workspace(const QVariantMap& w);
    QStringList workspace_names() const; ///< the built-in one first
    bool workspace_op(const std::string& op, const QString& name, const QString& to);
    void open_save_workspace(); ///< WSSAVE: Save Workspace
    void init_workspaces(const QVariantMap& default_ribbon);
    // TOOLPALETTES (Ctrl+3): commands, hatches and the drawing's blocks a click away.
    void build_tool_palettes();
    void init_custom_tool_palettes(QTabWidget* tabs, bool persist);
    void show_tool_palettes(bool on);
    void refill_palette_blocks();
    QDockWidget* tool_palettes_dock_ = nullptr;
    QListWidget* palette_blocks_ = nullptr;
    QMenu* qat_menu_ = nullptr;   ///< Customize Quick Access Toolbar
    QStringList qat_default_shown_;
    QStringList qat_commands_;
    std::vector<QToolButton*> qat_command_buttons_;
    QAction* qat_more_commands_ = nullptr;
    bool qat_persist_ = false;
    void open_qat_customization();
    void set_qat_commands(const QStringList& commands);
    void restore_qat_commands();
    void save_qat_settings() const;
    QVariantMap default_workspace_;
    QVariantMap saved_workspaces_; ///< name -> workspace
    QString current_workspace_;
    bool workspace_harness_ = false; ///< under a developer hook: nothing read or kept
    int open_data_extraction_dialog(command::DataExtractionSettings& io); ///< DATAEXTRACTION (1 OK, 0 cancelled)
    int open_insert_table_dialog(command::InsertTableSettings& io); ///< TABLE (1 OK, 0 cancelled)
    int open_qleader_settings(command::QLeaderSettings& io);        ///< QLEADER Settings (1 OK, 0 cancelled)
    int open_select_color(bool& by_layer, core::Rgb& color);         ///< COLOR: Select Color (1 OK, 0 cancelled)
    int open_lineweight_settings(bool& by_layer, std::uint8_t& lw);  ///< LWEIGHT (1 OK, 0 cancelled)
    void open_linetype_manager();                                    ///< LINETYPE
    /// Resolve the plot area to a world rect and build the fine plot snapshot. Returns
    /// false (with a message) if there's nothing to plot.
    [[nodiscard]] bool prepare_plot(const PlotSpec& spec, core::Vec2& amin, core::Vec2& amax);
    /// Render the plot to its target (PDF file or printer) off the UI thread, fail-safe.
    void do_plot(const PlotSpec& spec);
    /// Render a raster preview of the plot (reuses paint_plot) into a small dialog.
    void plot_preview(const PlotSpec& spec);
    // Saved page setups (Phase 30 Part C): names for the dialog, save current, recall.
    [[nodiscard]] std::vector<std::string> page_setup_names();
    void save_page_setup(const PlotSpec& spec);
    [[nodiscard]] bool recall_page_setup(const std::string& name, PlotSpec& out);
    PlotSpec last_plot_spec_; // remembered between dialog opens
    bool plot_orientation_chosen_ = false; ///< a plot or page setup set it: PLOT keeps it
    /// Run `work` (a blocking converter call) on a worker thread behind a modal
    /// indeterminate progress dialog while the UI stays responsive. Returns work's
    /// result; fills `err`.
    bool run_with_progress(const QString& label, const std::function<bool(QString&)>& work,
                           QString& err);
    /// Pump the event loop behind a modal indeterminate progress dialog until `done`
    /// returns true or `timeout_ms` elapses. For async waits the geometry thread drives
    /// (a big DXF parse/index) so the window isn't a frozen blank during a slow load.
    bool pump_with_progress(const QString& label, const std::function<bool()>& done,
                            int timeout_ms);
    void save_to(const QString& path, bool dxf, core::io::DxfVersion version = core::io::DxfVersion::R2000); // testable: send SaveDocumentCommand
    void submit_save(const QString& path, bool dxf, core::io::DxfVersion version = core::io::DxfVersion::R2000); // every save goes to the engine through here
    /// Before saving document `id` over its own file: whether the file is still as it was
    /// opened or last saved. If another program changed it, asks to overwrite it, save under
    /// another name or cancel. Returns the path to save to ("" = cancelled).
    /// Asks what to do with a drawing somebody else has open; false: do not open it.
    bool confirm_open_elsewhere(const QString& path, bool& read_only);
    std::unique_ptr<core::io::DrawingLocks> drawing_locks_;
    QString confirm_unchanged_on_disk(std::uint64_t id, const QString& path);
    std::uint64_t saves_submitted_ = 0;
    [[nodiscard]] bool confirm_discard_if_dirty(); // returns true to proceed
    void update_title();

    std::unique_ptr<QtFontEngine> font_engine_; // before engine_: outlives the geometry thread
    std::unique_ptr<QtImageDecoder> image_decoder_; ///< injected into the engine
    std::unique_ptr<QtFontEngine> ui_font_engine_; // UI-thread font for the on-canvas command UI
    std::unique_ptr<core::GeometryEngine> engine_;
    std::unique_ptr<FanoutOutput> fanout_; // fans prompt/echo to the command line + DYN
    std::unique_ptr<command::CommandProcessor> processor_;
    std::vector<modules::ModuleInfo> modules_; ///< the ones in use; the ribbon keeps their names
    RibbonBar* ribbon_ = nullptr;
    ViewportWindow* viewport_ = nullptr;          // owned by the window-container widget
    QWidget* viewport_container_ = nullptr;       // createWindowContainer host (reliable mapToGlobal)
    CommandLineWidget* command_widget_ = nullptr; // owned by its dock
    QWidget* history_window_ = nullptr;           // F2's window; its text edit is its first child
    std::unique_ptr<command::CommandOutput> canvas_messages_sink_; // the answers to the canvas (Dynamic Input on)
    QDockWidget* command_dock_ = nullptr;         // bottom command-line dock (hidden in canvas-only DYN)
    DynInput* dyn_ = nullptr;                     // cursor-anchored Dynamic Input (F12)
    QAction* dyn_action_ = nullptr;
    QVariant harness_dyn_pref_;      ///< the saved dyn/enabled to put back after a harness run
    bool restore_dyn_pref_ = false;  ///< set when a developer hook drives this window
    PropertiesPanel* properties_panel_ = nullptr; // owned by its dock
    QDockWidget* properties_dock_ = nullptr;
    QLabel* coord_label_ = nullptr;
    QTimer* title_timer_ = nullptr;
    std::unique_ptr<core::io::RecoveryFolder> recovery_folder_; // this session's automatic saves
    int minutes_since_autosave_ = 0;
    std::vector<std::uint64_t> saving_on_quit_; // the drawings the user chose to save on quitting
    bool quit_confirmed_ = false; // closed by the user, with every change saved or discarded
    bool perf_overlay_ = false;                 // Options > Show performance overlay
    UpdateChecker* updater_ = nullptr;          // created on the first check
    bool update_check_manual_ = false;          // the check in flight was asked for
    UpdateChecker::Result pending_update_;      // what the ribbon indicator opens
    QToolButton* update_button_ = nullptr;      // update icon beside command search
    std::vector<QToolButton*> selection_required_buttons_;
    std::vector<std::pair<std::uint32_t, QAction*>> osnap_actions_; ///< OSNAP dropdown toggles
    std::uint64_t last_status_version_ = 0; // last engine status echoed to the command line
    // Last selection signature seen by the contextual-tab poll (count/kind+1/family+1); used
    // to skip work when the selection hasn't changed.
    int last_ctx_count_ = -1;
    int last_ctx_kind1_ = -1;
    int last_ctx_family1_ = -1;
    bool last_ctx_block_test_ = false;
    bool last_ctx_bedit_ = false; ///< BEDIT was open at the last contextual check
    QTabBar* file_tabs_ = nullptr;          // multi-document tab strip (mirrors the engine)
    QTabBar* layout_tabs_ = nullptr;        // Model + layouts (mirrors the engine's layout table)
    core::Vec2 last_cursor_world_{};        // latest cursor world pos (paste-at-cursor)
    QTimer* cursor_tick_ = nullptr;
    core::Vec2 tick_world_{};
    double tick_px_ = 0.0;
    double tick_py_ = 0.0;
    core::Vec2 tick_constrained_{};
    bool tick_world_pending_ = false;
    bool tick_screen_pending_ = false;
    bool tick_constrained_pending_ = false;
    QString coord_text_shown_;
    QComboBox* layer_combo_ = nullptr;      // ribbon current-layer control
    std::vector<core::Layer> layer_combo_shown_; // the layers the combo shows (names and state icons)
    QComboBox* text_style_combo_ = nullptr; // Annotate > Text: the current text style
    QComboBox* text_height_combo_ = nullptr; // Annotate > Text: TEXTSIZE
    QComboBox* mleader_style_combo_ = nullptr; // Annotate > Leaders: the current multileader style
    QComboBox* dim_style_combo_ = nullptr;  // Annotate > Dimensions: the current dimension style
    QComboBox* table_style_combo_ = nullptr; // Annotate > Tables: the current table style
    QComboBox* color_combo_ = nullptr;      // ribbon Properties panel: colour / linetype /
    QComboBox* linetype_combo_ = nullptr;   // lineweight of the selection, or the current
    QComboBox* lineweight_combo_ = nullptr; // entity properties when nothing is selected

    ViewportModes modes_;
    QAction* osnap_action_ = nullptr;
    QAction* grid_action_ = nullptr;
    QAction* ortho_action_ = nullptr;
    QAction* snap_action_ = nullptr;
    QAction* polar_action_ = nullptr;
    QAction* otrack_action_ = nullptr;
    QAction* selcycle_action_ = nullptr; ///< SC: SELECTIONCYCLING, in step with Ctrl+W and the command
    QAction* tpy_action_ = nullptr;      ///< TPY: TRANSPARENCYDISPLAY
    QToolButton* annotation_button_ = nullptr; ///< the status bar's Annotation Scale
    QAction* iso_action_ = nullptr;      ///< ISODRAFT: isometric drafting on or off
    void cycle_isoplane();               ///< F5 / Ctrl+E: Left, Top, Right
    QToolBar* navbar_ = nullptr;          ///< the navigation bar (NAVBAR): Pan and the Zoom tools
    QToolButton* navbar_toggle_ = nullptr; ///< View > Viewport Tools > Navigation Bar
    QToolButton* ucsicon_toggle_ = nullptr; ///< View > Viewport Tools > UCS Icon
    std::string current_page_setup_; ///< the Page Setup Manager's Set Current (empty: none)
    bool polar_restore_ = false; ///< listing_shot switched POLAR on for its picture
    bool tracking_restore_ = false; ///< ... and set its own polar increment
    command::TrackingSettings tracking_saved_{};
};

} // namespace musacad::ui
