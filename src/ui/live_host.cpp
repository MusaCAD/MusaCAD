// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The connection for other programs, as the open window sees it: the Backend the live Service
// works on. Everything here runs on the UI thread, the only one that sends commands to the
// engine. A change goes to the engine as one ModuleEditCommand, the way a module's does: one
// undo step, all of it or none.

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <thread>

#include <QApplication>
#include <QLabel>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>

#include "../capi/mc_doc.hpp"
#include "musacad.h"
#include "musacad/command/command_processor.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/live/server.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/translate.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

class MainWindow::LiveControl final : public live::Backend {
public:
    explicit LiveControl(MainWindow& w, bool can_change)
        : w_(w), server_(*this, can_change) {
        connect_name_timer();
    }

    // --- the Backend
    [[nodiscard]] std::string mode() const override { return "live"; }

    [[nodiscard]] std::vector<live::DrawingRef> drawings() override {
        std::vector<live::DrawingRef> out;
        const std::uint64_t active = w_.viewport_->active_document_id();
        for (const core::DocumentInfo& d : w_.viewport_->documents()) {
            out.push_back({std::to_string(d.id), d.name, d.path, d.dirty, d.id == active});
        }
        return out;
    }

    [[nodiscard]] live::DocPtr read(const std::string&) override { return read_copy(); }

    [[nodiscard]] live::DocPtr working_copy(const std::string&) override {
        live::DocPtr d = live::copy_doc(*read_copy()); // changed below, so not the one reads share
        before_ = live::all_objects(*d);
        return d;
    }

    std::vector<std::uint64_t> commit(const std::string&, mc_doc& work, const live::Changes& changes) override {
        // What the engine would refuse, said before anything is sent, with the reason.
        if (!changes.locked_layer.empty()) {
            throw live::rpc_error(live::code::kRefused, QStringLiteral("An object is on a locked layer (%1). Nothing was changed.")
                                                            .arg(QString::fromStdString(changes.locked_layer)));
        }
        const std::uint64_t group = w_.processor_->new_group();
        for (const auto& [name, color] : changes.layers) {
            core::LayerEditCommand add;
            add.op = core::LayerEditCommand::Op::New;
            add.names = name;
            add.group = group;
            w_.engine_->submit(core::Command{add});
            core::LayerEditCommand paint;
            paint.op = core::LayerEditCommand::Op::Color;
            paint.names = name;
            paint.color = core::Rgb{static_cast<std::uint8_t>(color >> 16), static_cast<std::uint8_t>(color >> 8), static_cast<std::uint8_t>(color)};
            paint.group = group;
            w_.engine_->submit(core::Command{paint});
        }
        std::vector<std::string> signatures;
        if (!changes.created.empty() || !changes.erased.empty() || changes.blocks) {
            live::keep_only_created(work, changes);
            core::ModuleEditCommand edit;
            edit.document = w_.viewport_->active_document_id();
            edit.group = group;
            for (const std::uint64_t id : changes.erased) {
                edit.erase.push_back(mc_handle_of(id));
            }
            if (!changes.created.empty() || changes.blocks) {
                core::PasteDocumentCommand paste;
                paste.native_text = live::fragment_text(work);
                paste.at = {};
                paste.base = core::Vec2{};
                paste.group = group;
                paste.place = true;
                paste.keep_layer_zero = true;
                edit.place.push_back(std::move(paste));
                for (const std::uint64_t id : changes.created) {
                    signatures.push_back(live::object_signature(work, id));
                }
            }
            w_.engine_->submit(core::Command{std::move(edit)});
        }
        // What the drawing is now: the engine answers in order, so this is after the change.
        live::DocPtr after = read_copy();
        const std::set<std::uint64_t> was(before_.begin(), before_.end());
        std::vector<std::uint64_t> fresh;
        for (const std::uint64_t id : live::all_objects(*after)) {
            if (was.count(id) == 0) {
                fresh.push_back(id);
            }
        }
        for (const std::uint64_t id : changes.erased) {
            if (mc_type_of(after.get(), id) != MC_NONE) {
                throw live::rpc_error(live::code::kRefused, QStringLiteral("The drawing refused the change (it may have changed in the meantime). Nothing was changed."));
            }
        }
        if (fresh.size() != changes.created.size()) {
            throw live::rpc_error(live::code::kRefused, QStringLiteral("The drawing did not take the new objects. Nothing was changed."));
        }
        // Each new object, found again in the drawing by what it is.
        std::multimap<std::string, std::uint64_t> by_signature;
        for (const std::uint64_t id : fresh) {
            by_signature.emplace(live::object_signature(*after, id), id);
        }
        std::vector<std::uint64_t> now;
        for (const std::string& s : signatures) {
            const auto it = by_signature.find(s);
            if (it == by_signature.end()) {
                now.push_back(0);
            } else {
                now.push_back(it->second);
                by_signature.erase(it);
            }
        }
        return now;
    }

    void run_commands(const std::string& text, std::function<void(live::CommandReply)> done) override {
        auto finished = std::make_shared<bool>(false);
        auto timeout = std::make_shared<QTimer>();
        timeout->setSingleShot(true);
        const std::string problem = w_.run_commands_text(
            text, [done, finished, timeout](bool ok, const std::string& error, int line, const std::vector<std::string>& said, const std::string& waiting) {
                *finished = true;
                timeout->stop();
                live::CommandReply r;
                r.ok = ok;
                r.error = error;
                r.line = line;
                r.output = said;
                r.waiting = waiting;
                done(std::move(r));
            });
        if (!problem.empty()) {
            throw live::rpc_error(live::code::kBusy, QString::fromStdString(problem));
        }
        QObject::connect(timeout.get(), &QTimer::timeout, timeout.get(), [this, finished] {
            if (!*finished) {
                w_.stop_commands_text();
            }
        });
        timeout->start(10 * 60 * 1000);
    }

    void cancel_command() override { w_.stop_commands_text(); }

    void undo(int steps, bool redo) override {
        for (int i = 0; i < steps; ++i) {
            if (redo) {
                w_.processor_->redo();
            } else {
                w_.processor_->undo();
            }
        }
        wait_for_engine();
    }

    [[nodiscard]] std::vector<std::uint64_t> selection() override {
        w_.engine_->consume_snapshot();
        std::vector<std::uint64_t> ids;
        for (const core::EntityHandle h : w_.engine_->snapshot().selection) {
            ids.push_back(mc_entity_of(h));
        }
        return ids;
    }

    void select(const std::vector<std::uint64_t>& ids) override {
        w_.engine_->submit(core::ClearSelectionCommand{});
        for (const std::uint64_t id : ids) {
            const core::EntityHandle h = mc_handle_of(id);
            if (!h.is_null()) {
                w_.engine_->submit(core::SelectHandleCommand{h, true, false});
            }
        }
    }

    void zoom(const std::string& mode, const double* window) override {
        if (mode == "extents") {
            w_.viewport_->zoom_extents();
            return;
        }
        // The command does what the person would do; it ends by itself.
        char text[200];
        std::snprintf(text, sizeof text, "ZOOM\nW\n%.12g,%.12g\n%.12g,%.12g\n", window[0], window[1], window[2], window[3]);
        const std::string problem = w_.run_commands_text(text, [](bool, const std::string&, int, const std::vector<std::string>&, const std::string&) {});
        if (!problem.empty()) {
            throw live::rpc_error(live::code::kBusy, QString::fromStdString(problem));
        }
    }

    void open(const std::string& path) override {
        w_.open_drawing(QString::fromStdString(path));
        wait_for_engine();
    }

    void activate(const std::string& drawing) override {
        bool ok = false;
        const std::uint64_t id = QString::fromStdString(drawing).toULongLong(&ok);
        const auto all = w_.viewport_->documents();
        if (!ok || std::none_of(all.begin(), all.end(), [&](const core::DocumentInfo& d) { return d.id == id; })) {
            throw live::rpc_error(live::code::kNotFound, QStringLiteral("There is no such drawing."));
        }
        w_.engine_->submit(core::SwitchDocumentCommand{id});
        wait_for_engine();
    }

    void save(const std::string&, const std::string& path, const std::string& dxf_version) override {
        QString target = QString::fromStdString(path);
        if (target.isEmpty()) {
            target = w_.active_doc_path();
        }
        if (target.isEmpty()) {
            throw live::rpc_error(live::code::kParams, QStringLiteral("The drawing has no file yet: give a \"path\"."));
        }
        const bool dxf = target.endsWith(QStringLiteral(".dxf"), Qt::CaseInsensitive);
        if (!dxf && !target.endsWith(QStringLiteral(".musa"), Qt::CaseInsensitive)) {
            throw live::rpc_error(live::code::kParams, QStringLiteral("A drawing is saved as .musa or .dxf."));
        }
        const std::uint64_t errors = w_.viewport_->file_errors();
        w_.save_to(target, dxf, core::io::dxf_version_named(dxf_version).value_or(core::io::DxfVersion::R2000));
        wait_for_engine();
        if (w_.viewport_->file_errors() != errors) {
            throw live::rpc_error(live::code::kRefused, QStringLiteral("The drawing was not saved: %1").arg(QString::fromStdString(w_.viewport_->last_status())));
        }
    }

    [[nodiscard]] bool busy() override { return QApplication::activeModalWidget() != nullptr; }

    // --- the window's side
    live::Server& server() { return server_; }

private:
    /// The drawing in front to read: the copy of the last read while nothing has been sent to the
    /// engine since, so listing a large drawing page by page copies it once. Not to be changed.
    live::DocPtr read_copy() {
        const std::uint64_t sent = w_.engine_->submitted_count();
        if (cache_ != nullptr && sent == cache_sent_) {
            return cache_;
        }
        live::DocPtr d = copy_of_drawing();
        // The copy is the drawing as of this request. It is kept only when this request alone
        // was sent meanwhile (the copy's own); else something may have come between.
        cache_ = w_.engine_->submitted_count() == sent + 1 ? d : nullptr;
        cache_sent_ = sent + 1;
        cache_taken_ = std::chrono::steady_clock::now();
        return d;
    }

    /// A copy of the drawing in front, as the engine has it after everything sent so far.
    live::DocPtr copy_of_drawing() {
        std::uint64_t document = 0;
        const std::shared_ptr<const core::GeometryStore> copy = w_.viewport_->drawing_copy(document);
        if (copy == nullptr) {
            throw live::rpc_error(live::code::kNoDrawing, QStringLiteral("The drawing could not be read."));
        }
        live::DocPtr d = live::new_doc();
        d->store = *copy;
        return d;
    }

    /// Everything sent so far has been done by the engine.
    void wait_for_engine() {
        std::uint64_t unused = 0;
        (void)w_.viewport_->drawing_copy(unused);
    }

    void connect_name_timer() {
        auto* timer = new QTimer(&server_);
        QObject::connect(timer, &QTimer::timeout, &server_, [this] {
            // A copy of a large drawing is not kept for long once the programs stop asking.
            if (cache_ != nullptr && std::chrono::steady_clock::now() - cache_taken_ > std::chrono::seconds(10)) {
                cache_.reset();
            }
            for (const live::DrawingRef& d : drawings()) {
                if (d.active) {
                    server_.set_drawing_name(QString::fromStdString(d.name));
                }
            }
        });
        timer->start(2000);
    }

    MainWindow& w_;
    live::Server server_;
    std::vector<std::uint64_t> before_; ///< the drawing's objects when the change began
    live::DocPtr cache_;                ///< what the last read saw
    std::uint64_t cache_sent_ = 0;      ///< the engine's count of commands then
    std::chrono::steady_clock::time_point cache_taken_;
};

namespace {
/// What the Options and MUSACAD_LIVE say: nothing, or reading, or reading and changing.
enum class LiveMode { Off, Read, Change };

LiveMode live_mode() {
    const QString env = qEnvironmentVariable("MUSACAD_LIVE").toLower();
    if (env == QLatin1String("0") || env == QLatin1String("off")) {
        return LiveMode::Off;
    }
    if (env == QLatin1String("read")) {
        return LiveMode::Read;
    }
    if (env == QLatin1String("1") || env == QLatin1String("on") || env == QLatin1String("full")) {
        return LiveMode::Change;
    }
    const QSettings s;
    if (!s.value(QStringLiteral("live/enabled"), false).toBool()) {
        return LiveMode::Off;
    }
    return s.value(QStringLiteral("live/allow_changes"), true).toBool() ? LiveMode::Change : LiveMode::Read;
}
} // namespace

void MainWindow::start_live() {
    const LiveMode mode = live_mode();
    if (mode == LiveMode::Off) {
        live_.reset();
        if (live_label_ != nullptr) {
            live_label_->hide();
        }
        return;
    }
    if (live_ == nullptr) {
        live_ = std::make_shared<LiveControl>(*this, mode == LiveMode::Change);
        QString error;
        if (!live_->server().start(error)) {
            command_widget_->append_line(Text::tr("The connection for other programs is off: %1").arg(error).toStdString());
            live_.reset();
            return;
        }
        connect(&live_->server(), &live::Server::clients_changed, this, [this](int n) {
            if (live_label_ != nullptr) {
                live_label_->setToolTip(Text::tr("Other programs on this computer can use the open drawings. Connected now: %1").arg(n));
            }
        });
    }
    live_->server().set_can_change(mode == LiveMode::Change);
    if (live_label_ == nullptr) {
        live_label_ = new QLabel(Text::tr("Live"), this);
        live_label_->setObjectName(QStringLiteral("LiveLabel"));
        live_label_->setStyleSheet(QStringLiteral("color:#e0a030; padding:0 6px;"));
        statusBar()->addPermanentWidget(live_label_);
    }
    live_label_->setToolTip(Text::tr("Other programs on this computer can use the open drawings. Connected now: %1").arg(live_->server().clients()));
    live_label_->show();
}

} // namespace musacad::ui
