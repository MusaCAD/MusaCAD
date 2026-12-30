// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// SCRIPT: runs a .scr file in the window, or for `musacad --script` in one that is never
// shown. The same runner and the same commands do both, so both give the same drawing.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <thread>
#include <utility>

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QProgressDialog>
#include <QTimer>

#include "musacad/command/command_processor.hpp"
#include "musacad/command/script.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/file_writer.hpp"
#include "musacad/core/io/transmit.hpp"
#include "musacad/core/layout.hpp"
#include "musacad/ui/batch_plot.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/ui/dyn_input.hpp"
#include "musacad/ui/image_export.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/plotters.hpp"
#include "musacad/ui/viewport_window.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {
QString with_extension(const QString& path, const QString& ext) {
    return QFileInfo(path).suffix().isEmpty() ? path + ext : path;
}
} // namespace

class MainWindow::ScriptControl final : public QObject, public command::ScriptHost, public command::CommandOutput {
public:
    explicit ScriptControl(MainWindow& w) : w_(w) {
        timer_.setInterval(1);
        connect(&timer_, &QTimer::timeout, this, [this] { w_.pump_script(); });
    }

    // --- CommandOutput: hears what the commands say.
    void append_line(const std::string& line) override { w_.script_said(line); }
    /// A system variable's prompt carries its value (`Enter new value for OSMODE <4263>:`): a
    /// script run without a window prints it, so the script can read the variable.
    void set_prompt(const std::string& prompt) override {
        if (headless_ && runner_.running() && prompt.starts_with("Enter new value for ")) {
            w_.script_said(prompt);
        }
    }

    // --- ScriptHost
    [[nodiscard]] bool scripted() const override { return runner_.running(); }
    [[nodiscard]] bool drawing_changed() const override { return w_.viewport_->dirty(); }
    [[nodiscard]] int changed_drawings() const override {
        int n = 0;
        for (const core::DocumentInfo& d : w_.viewport_->documents()) {
            n += d.dirty ? 1 : 0;
        }
        return n;
    }
    std::string script_path(const std::string& path) const override { return resolve(path).toStdString(); }
    std::string script_action(const std::string& action, const std::string& path) override;
    std::string start_script(const std::string& path) override;
    std::string delay_script(int milliseconds) override {
        delay_ms_ = milliseconds;
        delay_.start();
        return {};
    }
    std::string plot_to_file(const std::string& layout, const std::string& setup, const std::string& path) override;
    std::string plot_name_problem(const std::string& layout, const std::string& setup) override;
    std::string smart_plot_to_file(int kind, const std::string& names, const std::string& path) override;

    /// A path in a script starts at the script's folder.
    [[nodiscard]] QString resolve(const std::string& path) const {
        const QString p = QString::fromStdString(path);
        return QDir::isAbsolutePath(p) || folder_.isEmpty() ? p : QDir(folder_).filePath(p);
    }
    /// The drawing's own name with `ext`, beside it, for a file name left out.
    [[nodiscard]] QString beside_drawing(const QString& ext) const {
        const QString doc = w_.active_doc_path();
        return doc.isEmpty() ? QString() : QFileInfo(doc).dir().filePath(QFileInfo(doc).completeBaseName() + ext);
    }
    std::string write_plot(PlotSpec spec, const QString& path);

    /// Without a window, one that a command opens would wait for ever: it is closed, and the
    /// script stops.
    bool eventFilter(QObject* object, QEvent* event) override {
        if (headless_ && event->type() == QEvent::Show) {
            if (auto* dialog = qobject_cast<QDialog*>(object);
                dialog != nullptr && qobject_cast<QProgressDialog*>(dialog) == nullptr) {
                const auto* box = qobject_cast<QMessageBox*>(dialog);
                runner_.fail(box != nullptr ? box->text().toStdString()
                                            : "\"" + dialog->windowTitle().toStdString() +
                                                  "\" is a window, and there is none here. Use the command's "
                                                  "command-line form (often its name with a hyphen, as -LAYER).");
                QTimer::singleShot(0, dialog, &QDialog::reject);
            }
        }
        return false;
    }

    MainWindow& w_;
    command::ScriptRunner runner_;
    QTimer timer_;
    QString folder_;
    QElapsedTimer delay_;
    int delay_ms_ = 0;
    std::uint64_t sync_sent_ = 0;
    std::uint64_t errors_seen_ = 0;
    /// Commands typed for another program (the local connection): what they said, and who is told
    /// when they are done.
    bool live_run_ = false;
    std::vector<std::string> live_said_;
    std::function<void(bool, const std::string&, int, const std::vector<std::string>&, const std::string&)> live_done_;
    bool busy_ = false;     ///< a step is under way (it may run an event loop of its own)
    bool headless_ = false; ///< no window: messages go to stdout
    bool quit_ = false;     ///< QUIT ended the script
};

bool MainWindow::script_needs_window(const std::string& name) {
    if (script_ == nullptr || !script_->headless_ || !script_->runner_.running()) {
        return false;
    }
    script_->runner_.fail(name + " is a window, and there is none here.");
    return true;
}

void MainWindow::init_scripts() {
    script_ = std::make_shared<ScriptControl>(*this);
    fanout_->add(script_.get());
    viewport_->set_script_host(script_.get());
}

std::string MainWindow::ScriptControl::start_script(const std::string& path) {
    QString file = with_extension(resolve(path), QStringLiteral(".scr"));
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        return "the script " + file.toStdString() + " cannot be read.";
    }
    const QByteArray text = f.readAll();
    if (text.contains('\0')) {
        return file.toStdString() + " is not a plain text file (save it as UTF-8).";
    }
    const QFileInfo info(file);
    folder_ = info.absolutePath();
    delay_ms_ = 0;
    quit_ = false;
    errors_seen_ = w_.viewport_->file_errors();
    runner_.start(info.fileName().toStdString(), text.toStdString());
    w_.script_waits_ = true; // whatever was going on before is finished first
    timer_.start();
    return {};
}

std::string MainWindow::ScriptControl::script_action(const std::string& action, const std::string& given) {
    core::GeometryEngine& engine = *w_.engine_;
    if (live_run_ && (action == "QUIT" || action == "CLOSE" || action.starts_with("CLOSEALL"))) {
        // These would throw away the person's unsaved work without asking, as a script may.
        return action + " is not available to a program that is connected: it could lose changes that are not saved.";
    }
    w_.script_waits_ = true;
    const QString path = given.empty() ? QString() : resolve(given);
    if (action == "NEW") {
        engine.submit(core::CreateDocumentCommand{});
        return {};
    }
    if (action == "CLOSE") {
        engine.submit(core::CloseDocumentCommand{w_.viewport_->active_document_id()});
        return {};
    }
    if (action == "CLOSEALL" || action == "CLOSEALL KEEP") {
        // "KEEP": the answer was No, so only the drawings without changes are closed.
        for (const core::DocumentInfo& d : w_.viewport_->documents()) {
            if (action == "CLOSEALL" || !d.dirty) {
                engine.submit(core::CloseDocumentCommand{d.id});
            }
        }
        return {};
    }
    if (action == "QUIT") {
        quit_ = true;
        runner_.stop();
        return {};
    }
    if (action == "OPEN" || action == "IMPORT") {
        if (action == "OPEN" && path.endsWith(QStringLiteral(".dwg"), Qt::CaseInsensitive)) {
            w_.open_dwg(path, false);
            return {};
        }
        const bool dxf = action == "IMPORT" || path.endsWith(QStringLiteral(".dxf"), Qt::CaseInsensitive);
        w_.open_from(with_extension(path, dxf ? QStringLiteral(".dxf") : QStringLiteral(".musa")), dxf);
        return {};
    }
    if (action == "QSAVE") {
        const QString doc = w_.active_doc_path();
        if (doc.isEmpty()) {
            return "the drawing has no name yet; use SAVEAS.";
        }
        for (const core::DocumentInfo& d : w_.viewport_->documents()) {
            if (d.id == w_.viewport_->active_document_id() && d.disk_stamp != 0) {
                const std::uint64_t now = core::io::file_stamp(d.path);
                if (now != 0 && now != d.disk_stamp) {
                    return d.path + " was changed by another program after it was opened.";
                }
            }
        }
        w_.save_to(doc, false);
        return {};
    }
    if (action == "SAVEAS") {
        if (path.endsWith(QStringLiteral(".dwg"), Qt::CaseInsensitive)) {
            return "SAVEAS writes a .musa or a .dxf file, not a .dwg.";
        }
        if (path.endsWith(QStringLiteral(".dxf"), Qt::CaseInsensitive)) {
            w_.save_to(path, true);
            return {};
        }
        w_.save_to(with_extension(path, QStringLiteral(".musa")), false);
        return {};
    }
    const auto target = [&](const QString& ext) { return path.isEmpty() ? beside_drawing(ext) : with_extension(path, ext); };
    if (action == "EXPORT" || action.starts_with("EXPORT ")) {
        const QString file = target(QStringLiteral(".dxf"));
        if (file.isEmpty()) {
            return "a file name is required: the drawing has none yet.";
        }
        const std::size_t space = action.find(' ');
        const auto version = space == std::string::npos ? core::io::DxfVersion::R2000
                                                        : core::io::dxf_version_named(action.substr(space + 1));
        w_.save_to(file, true, version.value_or(core::io::DxfVersion::R2000));
        return {};
    }
    if (action == "ETRANSMIT") {
        const QString doc = w_.active_doc_path();
        if (doc.isEmpty() || drawing_changed()) {
            return "save the drawing first: ETRANSMIT packs the saved file.";
        }
        const core::io::IoResult r = core::io::transmit(
            doc.toStdString(), (path.isEmpty() ? beside_drawing(QStringLiteral(".zip")) : path).toStdString(), {});
        if (!r.ok) {
            return r.message;
        }
        w_.command_widget_->append_line(r.message);
        return {};
    }
    // The pictures of the drawing: its sheet, or in model space all of it, 200 mm wide.
    const QString ext = action == "PNGOUT"   ? QStringLiteral(".png")
                        : action == "JPGOUT" ? QStringLiteral(".jpg")
                        : action == "SVGOUT" ? QStringLiteral(".svg")
                                             : QStringLiteral(".pdf");
    w_.engine_->consume_snapshot();
    if (action == "EXPORTPDF" || w_.engine_->snapshot().active_space != 0) {
        return write_plot(PlotSpec{}, target(ext));
    }
    PlotSpec spec;
    core::Vec2 amin;
    core::Vec2 amax;
    if (!w_.picture_area(spec, amin, amax)) {
        return "there is nothing to export.";
    }
    spec.area = PlotSpec::Area::Window;
    spec.win_min = amin;
    spec.win_max = amax;
    fit_page_to_area(spec, amin, amax, 200.0);
    return write_plot(spec, target(ext));
}

std::string MainWindow::ScriptControl::write_plot(PlotSpec spec, const QString& path) {
    if (path.isEmpty()) {
        return "a file name is required: the drawing has none yet.";
    }
    w_.engine_->consume_snapshot();
    const core::RenderSnapshot& live = w_.engine_->snapshot();
    if (live.active_space != 0) { // a layout plots its sheet, 1:1
        for (const core::LayoutInfo& l : live.layouts) {
            if (l.id == live.active_space) {
                w_.sheet_of(l, spec);
            }
        }
    } else if (!live.has_bounds) {
        return "there is nothing to plot.";
    }
    core::Vec2 amin;
    core::Vec2 amax;
    if (!w_.prepare_plot(spec, amin, amax)) {
        return "there is nothing to plot.";
    }
    std::string error;
    PictureFormat format{};
    const core::RenderSnapshot& snap = w_.engine_->plot_snapshot();
    const std::string file = path.toStdString();
    const bool ok = picture_format_of(file, format)
                        ? write_plot_picture(file, format, snap, spec, amin, amax, 300.0, error)
                        : write_plot_pdf(file, snap, spec, amin, amax, error);
    if (ok) {
        w_.processor_->echo("Plotted to " + file + ".");
    }
    return ok ? std::string() : error;
}

std::string MainWindow::ScriptControl::plot_name_problem(const std::string& layout, const std::string& setup) {
    w_.engine_->consume_snapshot();
    if (!layout.empty()) {
        const auto same = [](const std::string& a, const std::string& b) {
            return QString::fromStdString(a).compare(QString::fromStdString(b), Qt::CaseInsensitive) == 0;
        };
        const std::vector<core::LayoutInfo>& layouts = w_.engine_->snapshot().layouts;
        const bool found = same(layout, "Model") ||
                           std::any_of(layouts.begin(), layouts.end(), [&](const core::LayoutInfo& l) { return same(layout, l.name); });
        if (!found) {
            return "there is no layout named " + layout + ".";
        }
    }
    if (!setup.empty()) {
        const std::vector<core::PageSetup>& setups = w_.engine_->snapshot().page_setups;
        if (std::none_of(setups.begin(), setups.end(), [&](const core::PageSetup& ps) { return ps.name == setup; })) {
            return "there is no page setup named " + setup + ".";
        }
    }
    return {};
}

std::string MainWindow::ScriptControl::plot_to_file(const std::string& layout, const std::string& setup,
                                                    const std::string& path) {
    w_.engine_->consume_snapshot();
    const std::uint8_t back = w_.engine_->snapshot().active_space;
    std::uint8_t space = back;
    if (!layout.empty()) {
        const auto same = [](const std::string& a, const std::string& b) {
            return QString::fromStdString(a).compare(QString::fromStdString(b), Qt::CaseInsensitive) == 0;
        };
        bool found = same(layout, "Model");
        space = 0;
        for (const core::LayoutInfo& l : w_.engine_->snapshot().layouts) {
            if (!found && same(layout, l.name)) {
                space = l.id;
                found = true;
            }
        }
        if (!found) {
            return "there is no layout named " + layout + ".";
        }
    }
    PlotSpec spec;
    if (!setup.empty()) {
        if (!w_.recall_page_setup(setup, spec)) {
            return "there is no page setup named " + setup + ".";
        }
        if (spec.area == PlotSpec::Area::Display) {
            spec.area = PlotSpec::Area::Extents; // what the window shows is not the drawing's
        }
    }
    const auto go_to = [this](std::uint8_t s) {
        w_.engine_->submit(core::SetActiveSpaceCommand{s, {}});
        return w_.pump_with_progress(Text::tr("Plotting…"), [this, s] {
            w_.engine_->consume_snapshot();
            return w_.engine_->snapshot().active_space == s;
        }, 60'000);
    };
    if (space != back && !go_to(space)) {
        return "the layout did not open.";
    }
    QString file = path.empty() ? beside_drawing(QStringLiteral(".pdf")) : with_extension(resolve(path), QStringLiteral(".pdf"));
    if (space == 0 && setup.empty()) {
        // The sheet turned to the drawing.
        w_.engine_->consume_snapshot();
        const core::RenderSnapshot& live = w_.engine_->snapshot();
        if (live.has_bounds && live.bounds_max.y - live.bounds_min.y > live.bounds_max.x - live.bounds_min.x) {
            std::swap(spec.paper_w_mm, spec.paper_h_mm);
            spec.landscape = false;
        }
    }
    std::string error = write_plot(spec, file);
    if (space != back) {
        (void)go_to(back);
        w_.script_waits_ = true;
    }
    return error;
}

std::string MainWindow::ScriptControl::smart_plot_to_file(int kind, const std::string& names, const std::string& path) {
    const bool named_folder = path.ends_with('/') || path.ends_with('\\');
    QString to = path.empty() ? beside_drawing(QStringLiteral(".pdf")) : resolve(path);
    if (to.isEmpty()) {
        return "a file name is required: the drawing has none yet.";
    }
    PlotJob job;
    if (named_folder || QFileInfo(to).isDir()) {
        job.to = PlotJob::To::PdfEach;
        if (!QDir().mkpath(to)) {
            return "the folder could not be made.";
        }
    } else {
        to = with_extension(to, QStringLiteral(".pdf"));
    }
    job.path = to.toStdString();
    const std::shared_ptr<PlotDrawing> drawing = w_.plot_drawing();
    if (drawing == nullptr) {
        return "the drawing is busy.";
    }
    FrameOptions options;
    options.search.by = static_cast<core::PlotFrameSearch::By>(kind);
    options.search.names = names;
    options.papers = papers_of("PDF");
    const std::vector<PlotSheet> sheets = frame_sheets(drawing, PlotSpec{}, options);
    if (sheets.empty()) {
        return "no sheets were found.";
    }
    QString error;
    int done = 0;
    (void)w_.run_with_progress(Text::tr("Publishing…"), [&](QString&) {
        done = plot_sheets(sheets, job, {}, error);
        return error.isEmpty();
    }, error);
    if (!error.isEmpty()) {
        return error.toStdString();
    }
    w_.processor_->echo("Plotted " + std::to_string(done) + (done == 1 ? " sheet to " : " sheets to ") + job.path + ".");
    return {};
}

std::string MainWindow::run_commands_text(
    const std::string& text, std::function<void(bool, const std::string&, int, const std::vector<std::string>&, const std::string&)> done) {
    ScriptControl& sc = *script_;
    if (sc.runner_.running() || sc.timer_.isActive() || sc.live_run_) {
        return "A script, or commands from another program, are running.";
    }
    if (processor_->has_active_command()) {
        return "A command is waiting for an answer in Musa CAD. Finish it or cancel it first.";
    }
    sc.live_run_ = true;
    sc.live_done_ = std::move(done);
    sc.live_said_.clear();
    sc.folder_.clear();
    sc.delay_ms_ = 0;
    sc.quit_ = false;
    sc.errors_seen_ = viewport_->file_errors();
    sc.runner_.start("the connection", text);
    script_waits_ = true; // whatever was going on before is finished first
    sc.timer_.start();
    return {};
}

void MainWindow::stop_commands_text() {
    if (script_ != nullptr && script_->runner_.running()) {
        script_->runner_.pause();
    }
    processor_->cancel();
}

void MainWindow::choose_script() {
    const QString path = QFileDialog::getOpenFileName(this, Text::tr("Select Script File"), QString(),
                                                      Text::tr("Scripts (*.scr);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    if (const std::string error = script_->start_script(path.toStdString()); !error.empty()) {
        command_widget_->append_line("SCRIPT: " + error);
    }
}

bool MainWindow::continue_script(bool from_start) {
    const bool ok = from_start ? script_->runner_.restart() : script_->runner_.resume();
    if (!ok) {
        processor_->echo(from_start ? "No script has been run yet." : "No script is stopped.");
        return true;
    }
    script_->errors_seen_ = viewport_->file_errors();
    script_waits_ = true;
    script_->timer_.start();
    return true;
}

void MainWindow::interrupt_script() {
    if (script_ != nullptr && script_->runner_.running()) {
        script_->runner_.pause();
        command_widget_->append_line("Script stopped after line " + std::to_string(script_->runner_.line()) +
                                     ". RESUME goes on with it.");
    }
}

void MainWindow::script_said(const std::string& message) {
    if (script_ == nullptr) {
        return;
    }
    if (script_->live_run_) {
        script_->live_said_.push_back(message);
    }
    if (script_->headless_) {
        std::printf("%s\n", message.c_str());
    }
    script_->runner_.note(message);
}

void MainWindow::finish_script() {
    ScriptControl& sc = *script_;
    sc.timer_.stop();
    if (sc.runner_.state() == command::ScriptRunner::State::Failed) {
        processor_->cancel();
        if (!sc.headless_ && !sc.live_run_) {
            command_widget_->append_line("Script stopped: " + sc.runner_.error() + " RESUME goes on with the next entry.");
        }
    }
    if (sc.live_run_) {
        using State = command::ScriptRunner::State;
        const State state = sc.runner_.state();
        const bool ok = state == State::Idle;
        const std::string error = state == State::Failed ? sc.runner_.error() : ok ? std::string() : std::string("The commands were stopped.");
        const std::string waiting = ok && processor_->has_active_command() ? processor_->current_prompt() : std::string();
        auto done = std::move(sc.live_done_);
        std::vector<std::string> said = std::move(sc.live_said_);
        sc.live_done_ = nullptr;
        sc.live_said_.clear();
        sc.live_run_ = false;
        if (done) {
            done(ok, error, sc.runner_.line(), said, waiting);
        }
        return;
    }
    if (sc.quit_ && !sc.headless_) {
        // The script has said whether the changes in front may go; other tabs still ask.
        engine_->submit(core::CloseDocumentCommand{viewport_->active_document_id()});
        const std::uint64_t id = viewport_->active_document_id();
        pump_with_progress(Text::tr("Closing…"), [this, id] {
            for (const core::DocumentInfo& d : viewport_->documents()) {
                if (d.id == id) {
                    return false;
                }
            }
            return true;
        }, 10'000);
        close();
    }
}

void MainWindow::pump_script() {
    ScriptControl& sc = *script_;
    if (sc.busy_ || QApplication::activeModalWidget() != nullptr) {
        return; // a step is still under way, or a window waits for its answer
    }
    if (sc.delay_ms_ > 0) {
        if (sc.runner_.running() && sc.delay_.elapsed() < sc.delay_ms_) {
            return;
        }
        sc.delay_ms_ = 0;
    }
    if (sc.headless_) {
        viewport_->take_snapshot_without_rendering();
    }
    if (sc.sync_sent_ != 0) {
        if (viewport_->sync_id() < sc.sync_sent_) {
            return; // the engine is still at it
        }
        sc.sync_sent_ = 0;
        sync_from_engine();
        if (const std::uint64_t n = viewport_->file_errors(); n != sc.errors_seen_) {
            sc.errors_seen_ = n;
            if (sc.runner_.running()) {
                sc.runner_.fail(viewport_->last_status());
            }
        }
    }
    if (sc.headless_) {
        // Without a window a pick has no pixels to be near by: it finds what a pickbox would
        // with the whole drawing in view. Construction lines and rays have no size, so a drawing
        // of only those still picks what passes through the point, allowing for rounding.
        core::Vec2 lo;
        core::Vec2 hi;
        const double size = viewport_->content_bounds(lo, hi) ? core::length(hi - lo) : 0.0;
        processor_->set_pick_radius(std::max(size * 0.003, 1e-6));
    }
    sc.busy_ = true;
    QElapsedTimer slice;
    slice.start();
    while (sc.runner_.running() && !script_waits_ && sc.delay_ms_ == 0 && slice.elapsed() < 10) {
        const bool was_active = processor_->has_active_command();
        (void)sc.runner_.step(*processor_);
        if (was_active && !processor_->has_active_command()) {
            // Each command of a script asks for its own objects, as in AutoCAD; the last
            // one's are there as Previous.
            engine_->submit(core::ClearSelectionCommand{true});
            script_waits_ = true;
        }
    }
    sc.busy_ = false;
    if (script_waits_) {
        script_waits_ = false;
        static std::uint64_t next_sync = 0;
        sc.sync_sent_ = ++next_sync;
        engine_->submit(core::SyncCommand{sc.sync_sent_});
        return; // the end of the script waits for the engine too
    }
    if (!sc.runner_.running() && sc.sync_sent_ == 0) {
        finish_script();
    }
}

int MainWindow::run_script_headless(const QString& script, const QString& drawing, bool dxf, std::string& error) {
    ScriptControl& sc = *script_;
    title_timer_->stop(); // the pump takes over
    const auto settle = [&] {
        while (sc.timer_.isActive()) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            pump_script();
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    };
    const QString file = QFileInfo(script).absoluteFilePath();
    if (!drawing.isEmpty()) {
        open_from(QFileInfo(drawing).absoluteFilePath(), dxf);
        engine_->submit(core::SyncCommand{~std::uint64_t{0} >> 1});
        while (viewport_->sync_id() != ~std::uint64_t{0} >> 1) {
            viewport_->take_snapshot_without_rendering();
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        engine_->submit(core::SyncCommand{0});
        while (viewport_->sync_id() != 0) {
            viewport_->take_snapshot_without_rendering();
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        sync_from_engine();
        if (viewport_->file_errors() != 0) {
            error = drawing.toStdString() + ": " + viewport_->last_status();
            return 2;
        }
    }
    sc.headless_ = true;
    qApp->installEventFilter(&sc);
    if (error = sc.start_script(file.toStdString()); !error.empty()) {
        return 5;
    }
    settle();
    if (sc.runner_.state() == command::ScriptRunner::State::Failed) {
        error = sc.runner_.error();
        return 5;
    }
    if (processor_->has_active_command()) {
        error = sc.runner_.name() + ": the script ended in the middle of a command (\"" + processor_->current_prompt() + "\").";
        return 5;
    }
    return 0;
}

} // namespace musacad::ui
