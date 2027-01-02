// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include <algorithm>
#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <thread>
#include <string>
#include <vector>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QStringList>
#include <QTimer>

#if defined(Q_OS_LINUX)
#include <unistd.h> // execv: a restart
#endif

#include "musacad/core/crash_report.hpp"
#include "musacad/core/io/drawing_kind.hpp"

#include "musacad/app/cli.hpp"
#include "musacad/app/plot_cli.hpp"
#include "musacad/app/wiki_data.hpp"
#include "musacad/app/win_console.hpp"
#include "musacad/app/win_gpu.hpp"
#include "musacad/app/win_path.hpp"
#include "musacad/modules/install.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/open_requests.hpp"
#include "musacad/ui/theme.hpp"
#include "musacad/ui/translate.hpp"

namespace {
QtMessageHandler g_previous_message_handler = nullptr;

/// Qt's warnings go into the crash report's recent activity as well as where they went.
void note_qt_message(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (type != QtDebugMsg && type != QtInfoMsg) {
        const char* kind = type == QtWarningMsg ? "Qt warning: " : type == QtCriticalMsg ? "Qt critical: " : "Qt fatal: ";
        musacad::core::crash::note(kind + message.toStdString());
    }
    if (g_previous_message_handler != nullptr) {
        g_previous_message_handler(type, context, message);
    }
}

/// Numbers in the C library back to the '.' form (#96). On Unix QCoreApplication sets the C
/// locale to the user's, so printf("%g"), std::to_string and strtod write and read "51,19" in
/// es_CO or de_DE -- and a picked point "51,19,44,51" is four numbers, not two. Qt's own
/// number formatting (QLocale) does not depend on it. Qt's documentation asks for exactly this
/// right after the application object is made.
void keep_c_numbers() { std::setlocale(LC_NUMERIC, "C"); }

/// Rebuild an argv for Qt from the arguments the CLI parser did not claim.
std::vector<char*> qt_argv(const std::vector<std::string>& args) {
    std::vector<char*> v;
    v.reserve(args.size());
    for (const std::string& a : args) {
        v.push_back(const_cast<char*>(a.c_str()));
    }
    return v;
}
/// What to start once this run has ended, when a restart was asked for.
struct Restart {
    QString program; ///< empty: no restart
    QStringList arguments;
};
Restart g_restart;

/// Starts the program again. The window, its threads and the drawing locks are gone by now.
int start_again(int rc) {
    qputenv("MUSACAD_RESTARTED", "1"); // it opens its drawings itself, whatever else runs
#if defined(Q_OS_LINUX)
    // The process carries on as the new one: a Flatpak sandbox and an AppImage's files go when
    // the process they were made for ends.
    std::vector<QByteArray> args{QFile::encodeName(g_restart.program)};
    for (const QString& a : g_restart.arguments) {
        args.push_back(QFile::encodeName(a));
    }
    std::vector<char*> argv;
    for (QByteArray& a : args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);
    std::fflush(nullptr);
    ::execv(argv.front(), argv.data());
    std::perror("musacad: it could not start again");
#else
    if (!QProcess::startDetached(g_restart.program, g_restart.arguments)) {
        std::fputs("musacad: it could not start again\n", stderr);
    }
#endif
    return rc;
}

int run(int argc, char* argv[]) {
    using namespace musacad::app;
    // Windows: a windowed program started from a console has no stdout/stderr; attach to
    // the parent's console first so the CLI modes below can print. No-op elsewhere.
    attach_parent_console();
    if (const std::optional<int> rc = run_path_option(argc, argv)) {
        return *rc;
    }
    // The command line is parsed BEFORE any Qt object exists, so --help/--version/
    // --check need no display, no windowing system and no GL context.
    const CliOptions opts = parse_cli(argc, argv);
    if (!opts.error.empty()) {
        std::fprintf(stderr, "musacad: %s\n", opts.error.c_str());
        std::fprintf(stderr, "Try 'musacad --help'.\n");
        return kExitUsage;
    }
    switch (opts.mode) {
    case CliOptions::Mode::Help:
        std::fputs(help_text().c_str(), stdout);
        return kExitOk;
    case CliOptions::Mode::Version:
        std::printf("%s\n", version_text().c_str());
        return kExitOk;
    case CliOptions::Mode::Check: {
        std::string out;
        std::string err;
        const int rc = check_drawing(opts, out, err);
        std::fputs(out.c_str(), stdout);
        if (!err.empty()) {
            std::fprintf(stderr, "musacad: %s", err.c_str());
        }
        return rc;
    }
    case CliOptions::Mode::Convert: {
        std::string message;
        const int rc = convert_drawing(opts, message);
        std::fprintf(rc == kExitOk ? stdout : stderr, "%s%s\n", rc == kExitOk ? "" : "musacad: ", message.c_str());
        return rc;
    }
    case CliOptions::Mode::Module: {
        QCoreApplication core_app(argc, argv);
        QCoreApplication::setOrganizationName(QStringLiteral("Musa-CAD"));
        QCoreApplication::setApplicationName(QStringLiteral("musa_cad"));
        std::string message;
        const bool good = musacad::modules::module_command_line(opts.module_action, opts.module_argument, message);
        std::fprintf(good ? stdout : stderr, "%s%s", good ? "" : "musacad: ", message.c_str());
        return good ? kExitOk : kExitOutput;
    }
    case CliOptions::Mode::Plot: {
        // Headless plotting is the QPainter/QPdfWriter route -- no GL context, no widgets,
        // no renderer. A QGuiApplication is enough, and the offscreen platform plugin means
        // it needs no DISPLAY/WAYLAND_DISPLAY.
        //
        // Force offscreen unless the user asked for a platform ON THE COMMAND LINE. An
        // INHERITED QT_QPA_PLATFORM must not win here: a desktop session exports e.g.
        // "wayland;xcb", and a batch plot launched from cron/CI/ssh with that in its
        // environment would abort with "no Qt platform plugin could be initialized" --
        // exactly the unattended use this option exists for.
        const bool explicit_platform =
            std::find(opts.qt_args.begin(), opts.qt_args.end(), "-platform") != opts.qt_args.end();
        if (!explicit_platform) {
#ifdef Q_OS_WIN
            // Windows: offscreen first, the desktop platform as the fallback. The installer
            // ships both plugins; should qoffscreen ever be missing from a deployment, a
            // windowed program with no console reports "no Qt platform plugin" as a modal
            // message box, and a script running --plot would hang on it. The fallback plots
            // through the windows platform instead.
            qputenv("QT_QPA_PLATFORM", "offscreen;windows");
#else
            qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
        }
        std::vector<char*> pargv = qt_argv(opts.qt_args);
        int pargc = static_cast<int>(pargv.size());
        QGuiApplication gui(pargc, pargv.data());
        keep_c_numbers();
        std::string error;
        const int rc = run_plot(opts, error);
        if (rc != kExitOk) {
            std::fprintf(stderr, "musacad: %s\n", error.c_str());
        }
        return rc;
    }
    case CliOptions::Mode::Script:
    case CliOptions::Mode::DumpWikiData: {
        // --script runs in the same window for the same reasons: every run starts from the
        // same settings, whoever runs it.
        // The window is built -- never shown -- to read the ribbon and the shortcuts off it:
        // on the offscreen platform (no display needed, as for --plot), with settings of its
        // own in a scratch directory, so nothing a user customised (a shortcut, an alias, the
        // Quick Access Toolbar) reaches the documentation and nothing is written to theirs.
        const bool explicit_platform =
            std::find(opts.qt_args.begin(), opts.qt_args.end(), "-platform") != opts.qt_args.end();
        if (!explicit_platform) {
#ifdef Q_OS_WIN
            qputenv("QT_QPA_PLATFORM", "offscreen;windows");
#else
            qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
        }
        // No developer hook (MUSACAD_*) is set: those run the window with Dynamic Input off for
        // repeatable tests, and the documentation must show what a fresh install starts with.
        // The scratch settings are what keep the user's own settings out.
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir settings_dir;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_dir.path());
        std::vector<char*> dargv = qt_argv(opts.qt_args);
        int dargc = static_cast<int>(dargv.size());
        QApplication app(dargc, dargv.data());
        keep_c_numbers();
        QCoreApplication::setOrganizationName(QStringLiteral("Musa-CAD"));
        QCoreApplication::setApplicationName(QStringLiteral("musa_cad"));
        std::string error;
        int rc = kExitOk;
        if (opts.mode == CliOptions::Mode::Script) {
            musacad::ui::MainWindow window;
            rc = window.run_script_headless(QString::fromStdString(opts.script), QString::fromStdString(opts.input),
                                            opts.input_is_dxf, error);
            std::fflush(stdout);
        } else {
            rc = run_dump_wiki_data(opts, error);
        }
        if (rc != kExitOk) {
            std::fprintf(stderr, "musacad: %s\n", error.c_str());
        }
        return rc;
    }
    case CliOptions::Mode::Gui:
        break;
    }

    // Windows: the dedicated GPU of a two-GPU laptop, not the integrated one.
    prefer_high_performance_gpu();

    // Only the options Qt understands reach QApplication; ours are already consumed.
    std::vector<char*> qargv = qt_argv(opts.qt_args);
    int qargc = static_cast<int>(qargv.size());
    QApplication app(qargc, qargv.data());
    keep_c_numbers();
    QCoreApplication::setOrganizationName(QStringLiteral("Musa-CAD"));
    QCoreApplication::setApplicationName(QStringLiteral("musa_cad"));
    // The installed desktop entry (org.musacad.MusaCAD.desktop): on Wayland this is the
    // window's app id, which is how the shell finds the entry's name and icon for it.
    QGuiApplication::setDesktopFileName(QStringLiteral("org.musacad.MusaCAD"));

    // The headless capture and self-test harnesses all set one of these variables. They get a
    // window and drawings of their own, whatever else runs.
    const bool harness =
        qEnvironmentVariableIsSet("MUSACAD_DUMP_UI") || qEnvironmentVariableIsSet("MUSACAD_SELFTEST") ||
        qEnvironmentVariableIsSet("MUSACAD_PLOT_TEST") ||
        qEnvironmentVariableIsSet("MUSACAD_GUI_PLOT_TEST") ||
        qEnvironmentVariableIsSet("MUSACAD_DYN_SHOT") || qEnvironmentVariableIsSet("MUSACAD_OFFSET_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_MULTIDOC_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_TEXT_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_MATCHPROP_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_LTSCALE_SHOT") || qEnvironmentVariableIsSet("MUSACAD_MLT_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_HATCH_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_RIBBON_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_LISTING_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_CMDCTL_SHOT") ||
        qEnvironmentVariableIsSet("MUSACAD_STRETCH_SHOT") || qEnvironmentVariableIsSet("MUSACAD_SMOKE");

    // The harnesses run in English unless they ask for a language.
    if (const QString asked = qEnvironmentVariable("MUSACAD_LANGUAGE"); !asked.isEmpty()) {
        musacad::ui::load_language(asked);
    } else if (!harness) {
        musacad::ui::load_language(musacad::ui::chosen_language());
    }

    QStringList drawings;
    if (!opts.input.empty()) {
        drawings << QFileInfo(QString::fromStdString(opts.input)).absoluteFilePath();
    }
    for (const std::string& more : opts.more_inputs) {
        drawings << QFileInfo(QString::fromStdString(more)).absoluteFilePath();
    }
    static constexpr auto needs_converter = [](const QString& path) {
        return musacad::core::io::drawing_kind(path.toStdString()) == musacad::core::io::DrawingKind::Dwg;
    };
    if (!drawings.isEmpty() && !harness && !qEnvironmentVariableIsSet("MUSACAD_SOFTWARE_GL") &&
        !qEnvironmentVariableIsSet("MUSACAD_RESTARTED")) {
        if (musacad::ui::OpenRequests::hand_over(drawings)) {
            return kExitOk; // the Musa CAD already running opens them
        }
    }

    // Branding: window / taskbar icon from the embedded logo (Qt renders the SVG at every
    // size the desktop asks for). The .desktop entry + .ico cover launcher/Windows icons.
    app.setWindowIcon(QIcon(QStringLiteral(":/branding/musacad_logo.svg")));

    // Centralized, swappable styling: Fusion + dark palette + QSS, so the whole
    // UI -- including dialogs, message boxes and the file picker -- is consistent.
    musacad::ui::apply_dark_theme(app);

    // A crash from here on leaves a report; the ones earlier runs left are offered below.
    const QString crash_dir = musacad::ui::MainWindow::crash_report_dir();
    QStringList crash_reports;
    for (const musacad::core::crash::PendingReport& r : musacad::core::crash::take_pending(crash_dir.toStdString())) {
        crash_reports << QString::fromStdString(r.path);
    }
    musacad::core::crash::install(crash_dir.toStdString(), musacad::ui::MainWindow::crash_report_about());
    g_previous_message_handler = qInstallMessageHandler(&note_qt_message);

    musacad::ui::MainWindow window;
    {
        QStringList launch;
        for (int i = 1; i < argc; ++i) {
            launch << QString::fromLocal8Bit(argv[i]);
        }
        window.set_launch_arguments(launch); // a restart on the software renderer opens the same (#98)
    }
    // Launch maximized (full screen) like every desktop CAD -- EXCEPT under the harnesses, which
    // set their own window geometry (a fixed width per shot kind) and would be broken by a
    // maximized window swallowing the resize().
    if (harness) {
        window.show();
    } else {
        window.showMaximized();
        window.start_update_checks();
        window.start_autosave();
        window.start_drawing_locks();
        window.start_open_requests();
        QTimer::singleShot(600, &window, [&window, crash_reports, drawings] {
            window.offer_recovered_drawings();
            window.offer_crash_reports(crash_reports);
            window.start_terminal_command();
            for (const QString& path : drawings) {
                if (needs_converter(path)) {
                    window.open_drawing(path); // may ask for the converter: after the questions above
                }
            }
        });
    }

    // `musacad drawing.musa` -- a file argument rides the EXISTING OpenDocumentCommand
    // (the same geometry-thread path File ▸ Open uses). Submitting before exec() is safe:
    // the command sits on the MPSC queue until the geometry worker picks it up.
    for (const QString& path : drawings) {
        if (!needs_converter(path)) {
            window.open_drawing(path);
        }
    }

    // Headless structural check: dump the ribbon/frame widget tree and confirm
    // ribbon buttons fire existing commands, then quit.
    if (qEnvironmentVariableIsSet("MUSACAD_DUMP_UI")) {
        // MUSACAD_SCREENSHOT_DELAY_MS lets a capture wait for a drawing to load and settle.
        bool delay_ok = false;
        int delay_ms = qEnvironmentVariable("MUSACAD_SCREENSHOT_DELAY_MS").toInt(&delay_ok);
        if (!delay_ok || delay_ms < 0) {
            delay_ms = 600;
        }
        QTimer::singleShot(delay_ms, &window, [&window, &app] {
            window.dump_ui();
            if (const QString path = qEnvironmentVariable("MUSACAD_SCREENSHOT"); !path.isEmpty()) {
                window.grab().save(path);
                // The GL viewport as rendered (a window grab of a GL surface is black under
                // some compositors): <path>.viewport.png, written by the render thread.
                window.request_viewport_capture((path + ".viewport.png").toStdString());
            }
            QTimer::singleShot(400, &app, [&app] { app.quit(); });
        });
    }

    // Real-window self-test for the Delete-key route (Phase 9).
    if (qEnvironmentVariableIsSet("MUSACAD_SELFTEST")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("updates")) {
                app.exit(window.selftest_updates() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("language")) {
                app.exit(window.selftest_language() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("dyn")) {
                app.exit(window.selftest_dyn() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("terminal")) {
                app.exit(window.selftest_terminal_command() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("open")) {
                app.exit(window.selftest_open_files() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("blocks")) {
                app.exit(window.selftest_block_editor() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("drafting")) {
                app.exit(window.selftest_drafting() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("input")) {
                app.exit(window.selftest_input() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("workspaceribbon")) {
                app.exit(window.selftest_workspace_ribbon() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("ribbonorder")) {
                app.exit(window.selftest_ribbon_order() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("toolpalettes")) {
                app.exit(window.selftest_tool_palettes() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("qat")) {
                app.exit(window.selftest_qat() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("pagesetups")) {
                app.exit(window.selftest_page_setups() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("publish")) {
                app.exit(window.selftest_batch_plot() ? 0 : 1);
                return;
            }
            if (qEnvironmentVariable("MUSACAD_SELFTEST") == QLatin1String("modules")) {
                app.exit(window.selftest_modules() ? 0 : 1);
                return;
            }
            const bool ok_modules = window.selftest_modules();
            const bool ok_batch_plot = window.selftest_batch_plot();
            const bool ok_tool_palettes = window.selftest_tool_palettes();
            const bool ok_workspace_ribbon = window.selftest_workspace_ribbon();
            const bool ok_ribbon_order = window.selftest_ribbon_order();
            const bool ok_qat = window.selftest_qat();
            const bool ok_page_setups = window.selftest_page_setups();
            const bool ok_input = window.selftest_input();
            const bool ok_drafting = window.selftest_drafting();
            const bool ok_delete = window.selftest_delete();
            const bool ok_modify = window.selftest_modify();
            const bool ok_dialog = window.selftest_dialog();
            const bool ok_persist = window.selftest_persist();
            const bool ok_theme = window.selftest_theme();
            const bool ok_layers = window.selftest_layers();
            const bool ok_annotation = window.selftest_annotation();
            const bool ok_grips = window.selftest_grips();
            const bool ok_mtext = window.selftest_mtext();
            const bool ok_props = window.selftest_properties();
            const bool ok_linetype = window.selftest_linetype();
            const bool ok_dimprops = window.selftest_dim_properties();
            const bool ok_dyn = window.selftest_dyn();
            const bool ok_updates = window.selftest_updates();
            const bool ok_pdlg = window.selftest_param_dialogs();
            const bool ok_dwg = window.selftest_dwg();
            const bool ok_cmds = window.selftest_commands();
            const bool ok_open = window.selftest_open_files();
            const bool ok_language = window.selftest_language();
            const bool ok_vports = window.selftest_vports();
            const bool ok_band = window.selftest_scale_band();
            const bool ok_blocks = window.selftest_block_editor();
            const bool ok = ok_delete && ok_modify && ok_dialog && ok_persist && ok_theme &&
                            ok_layers && ok_annotation && ok_grips && ok_mtext && ok_props &&
                            ok_linetype && ok_dimprops && ok_dyn && ok_pdlg && ok_dwg &&
                            ok_cmds && ok_open && ok_language && ok_vports && ok_band && ok_updates && ok_drafting && ok_blocks && ok_input && ok_page_setups && ok_qat && ok_ribbon_order && ok_workspace_ribbon && ok_tool_palettes && ok_batch_plot && ok_modules;
            std::printf("[selftest] overall: %s\n", ok ? "PASS" : "FAIL");
            app.exit(ok ? 0 : 1);
        });
    }

    // Headless plot diagnosis: MUSACAD_PLOT_TEST="in.musa|out.pdf|area" (area 0/1/2 =
    // Display/Extents/Window) loads the file and plots it through the real app path, quits.
    if (qEnvironmentVariableIsSet("MUSACAD_PLOT_TEST")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a = qEnvironmentVariable("MUSACAD_PLOT_TEST").split(QLatin1Char('|'));
            const QString in = a.value(0);
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("plot_test.pdf")));
            const int area = a.value(2, QStringLiteral("1")).toInt();
            const bool ok = window.selftest_plot_file(in, out, area);
            app.exit(ok ? 0 : 1);
        });
    }

    // Headless REAL-GUI-path plot repro: MUSACAD_GUI_PLOT_TEST="in.musa|out.pdf" loads the
    // file and plots the DIALOG's initial spec (exactly as Ctrl+P), logging provenance.
    if (qEnvironmentVariableIsSet("MUSACAD_GUI_PLOT_TEST")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a =
                qEnvironmentVariable("MUSACAD_GUI_PLOT_TEST").split(QLatin1Char('|'));
            const bool ok = window.selftest_gui_plot_file(
                a.value(0), a.value(1, QDir::temp().filePath(QStringLiteral("gui_plot.pdf"))));
            app.exit(ok ? 0 : 1);
        });
    }

    // Real-mouse STRETCH capture: MUSACAD_STRETCH_SHOT="out_dir". Drives the whole gesture
    // through synthetic mouse events and grabs a PNG at each stage (crossing drag, selected,
    // live preview, committed).
    if (qEnvironmentVariableIsSet("MUSACAD_STRETCH_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QString out = qEnvironmentVariable("MUSACAD_STRETCH_SHOT");
            app.exit(window.stretch_shot(out.toStdString()) ? 0 : 1);
        });
    }

    // Real-window DYN capture: MUSACAD_DYN_SHOT="kind|out.png". kinds 0 REC / 1 LINE /
    // 2 CIRCLE drive a rubber-band (on-geometry value fields); 3 idle command entry;
    // 4 FILLET / 5 CHAMFER sub-prompts; 6 F12-OFF (classic bottom bar) / 7 F12-ON
    // (canvas-only). Prints the diagnostic + grabs the app region for eyes-on review.
    if (qEnvironmentVariableIsSet("MUSACAD_DYN_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a = qEnvironmentVariable("MUSACAD_DYN_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("dyn_shot.png")));
            const bool ok = window.dyn_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // OFFSET-polyline-fix + JOIN capture: MUSACAD_OFFSET_SHOT="kind|out.png" (kind 0
    // rectangle offset, 1 filleted-rectangle offset, 2 open-polyline offset, 3 over-large
    // failure message, 4 JOIN four lines -> closed polyline -> uniform offset).
    if (qEnvironmentVariableIsSet("MUSACAD_OFFSET_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a = qEnvironmentVariable("MUSACAD_OFFSET_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("offset_shot.png")));
            const bool ok = window.offset_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // Multi-document capture: MUSACAD_MULTIDOC_SHOT="kind|out.png" (kind 0 two tabs,
    // 1 per-tab view preserved, 2 close-dirty prompt, 3 open makes a new tab, 4 undo per tab).
    if (qEnvironmentVariableIsSet("MUSACAD_MULTIDOC_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a =
                qEnvironmentVariable("MUSACAD_MULTIDOC_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("multidoc_shot.png")));
            const bool ok = window.multidoc_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // Text-quality capture: MUSACAD_TEXT_SHOT="kind|out.png" builds a representative
    // title block (kind 0), saves it to "<out>.musa" for the plot-unchanged proof, and
    // grabs the app region for the before/after stroke-text comparison.
    if (qEnvironmentVariableIsSet("MUSACAD_TEXT_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a = qEnvironmentVariable("MUSACAD_TEXT_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("text_shot.png")));
            const bool ok = window.text_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // MATCHPROP / MA capture: MUSACAD_MATCHPROP_SHOT="kind|out.png" (kind 0 cross-kind
    // universal, 1 text family, 2 dim family, 3 Settings dialog, 4 skips inapplicable).
    if (qEnvironmentVariableIsSet("MUSACAD_MATCHPROP_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a =
                qEnvironmentVariable("MUSACAD_MATCHPROP_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("matchprop_shot.png")));
            const bool ok = window.matchprop_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // LTSCALE / CELTSCALE capture: MUSACAD_LTSCALE_SHOT="kind|out.png" (kind 0 LTSCALE 1.0,
    // 1 LTSCALE 0.5, 2 per-entity CELTSCALE, 3 the 22-unit-line case). Saves "<out>.musa".
    if (qEnvironmentVariableIsSet("MUSACAD_LTSCALE_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a =
                qEnvironmentVariable("MUSACAD_LTSCALE_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("ltscale_shot.png")));
            const bool ok = window.ltscale_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // MLeader text-family + text control codes capture: MUSACAD_MLT_SHOT="kind|out.png"
    // (0 MLeader PR Text section + Color row, 1 MA TEXT->MLeader, 2 MA MLeader->MLeader,
    // 3 TEXT %%c/%%p codes, 4 MTEXT \U+ escape, 5 TEXT overline).
    if (qEnvironmentVariableIsSet("MUSACAD_MLT_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a = qEnvironmentVariable("MUSACAD_MLT_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("mlt_shot.png")));
            const bool ok = window.mleader_text_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // HATCH capture: MUSACAD_HATCH_SHOT="kind|out.png" (kind 0 SOLID from a closed polyline).
    if (qEnvironmentVariableIsSet("MUSACAD_HATCH_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a = qEnvironmentVariable("MUSACAD_HATCH_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("hatch_shot.png")));
            const bool ok = window.hatch_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // RIBBON capture (Phase A): MUSACAD_RIBBON_SHOT="kind|out.png" (kind 0 the ribbon with real
    // SVG icons; 1 a forced LINE-button tooltip). Prints the winId for an `import` capture.
    if (qEnvironmentVariableIsSet("MUSACAD_RIBBON_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a = qEnvironmentVariable("MUSACAD_RIBBON_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("ribbon_shot.png")));
            const bool ok = window.ribbon_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // Listing screenshots: MUSACAD_LISTING_SHOT="kind|drawings_dir|out.png|1000x700" (see
    // tools/screenshots/capture.sh). Composed from the window's own widgets and GL frame.
    if (qEnvironmentVariableIsSet("MUSACAD_LISTING_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a = qEnvironmentVariable("MUSACAD_LISTING_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QStringList size = a.value(3, QStringLiteral("1000x700")).split(QLatin1Char('x'));
            const bool ok = window.listing_shot(kind, a.value(1).toStdString(),
                                                a.value(2, QStringLiteral("listing.png")).toStdString(),
                                                {size.value(0).toInt(), size.value(1).toInt()});
            app.exit(ok ? 0 : 1);
        });
    }

    // DYN COMMAND CONTROL capture: MUSACAD_CMDCTL_SHOT="kind|out.png" (kind 0 Esc cancels a
    // LINE mid-rubber-band, 1 Enter ends a LINE, 2 Enter two-step commit-then-end, 3 a ribbon
    // click cancels the active command and starts the new one). Drives the keys through the
    // app-wide event filter and prints PASS/FAIL plus the winId for an `import` capture.
    if (qEnvironmentVariableIsSet("MUSACAD_CMDCTL_SHOT")) {
        QTimer::singleShot(900, &window, [&window, &app] {
            const QStringList a =
                qEnvironmentVariable("MUSACAD_CMDCTL_SHOT").split(QLatin1Char('|'));
            const int kind = a.value(0, QStringLiteral("0")).toInt();
            const QString out = a.value(1, QDir::temp().filePath(QStringLiteral("cmdctl_shot.png")));
            const bool ok = window.cmdctl_shot(kind, out.toStdString());
            app.exit(ok ? 0 : 1);
        });
    }

    // Headless / CI smoke path: launch, render a few frames, quit. Lets the ASan
    // dev build verify a clean, leak-free startup/shutdown.
    if (qEnvironmentVariableIsSet("MUSACAD_SMOKE")) {
        QTimer::singleShot(1500, &app, &QApplication::quit);
    }

    const int rc = app.exec();
    if (const std::optional<QStringList>& again = window.restart_with(); again.has_value()) {
        g_restart.program = QCoreApplication::applicationFilePath();
        for (std::size_t i = 1; i < opts.qt_args.size(); ++i) {
            g_restart.arguments << QString::fromStdString(opts.qt_args[i]);
        }
        g_restart.arguments += *again;
    }
    // Closing ends the program (#111): the drawings are saved by now, so should tearing the
    // window and its threads down ever hang, the process still goes after a while instead of
    // staying in the background.
    std::thread([rc] {
        std::this_thread::sleep_for(std::chrono::seconds(15));
        std::fputs("musacad: shutting down took too long; exiting\n", stderr);
        std::fflush(stderr);
        std::_Exit(rc);
    }).detach();
    return rc;
}
} // namespace

int main(int argc, char* argv[]) {
    const int rc = run(argc, argv);
    return g_restart.program.isEmpty() ? rc : start_again(rc);
}
