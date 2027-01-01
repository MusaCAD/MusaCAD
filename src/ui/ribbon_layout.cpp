// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// The ribbon's contents: the tabs, panels and tools, laid out the way AutoCAD's Drafting &
// Annotation workspace lays them out -- Home (Draw, Modify, Annotation, Layers, Block,
// Properties, Groups, Utilities, Clipboard), Insert, Annotate, Parametric, View, Manage and
// Output -- with the same tool groupings, drop-downs and slide-outs, over Musa CAD's own
// commands. Every button is its typed command (icon and tooltip from the command registry),
// a method entry such as "Circle > 2-Point" is a macro that feeds the command its option,
// and a tool Musa CAD does not have yet is a disabled placeholder in AutoCAD's place, so
// the layout reads the same while the gaps are tracked as issues. The application menu on
// the Musa mark carries the file operations, as AutoCAD's does.
#include "musacad/ui/main_window.hpp"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QColorDialog>
#include <QComboBox>
#include <QCompleter>
#include <QDockWidget>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPen>
#include <QWidgetAction>
#include <QStringList>
#include <QTimer>
#include <QHBoxLayout>
#include <QLayout>
#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "musacad/command/command_processor.hpp"
#include "musacad/command/command_registry.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/properties.hpp"
#include "musacad/core/properties_palette.hpp"
#include "musacad/ui/command_icons.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/ui/properties_panel.hpp"
#include "musacad/ui/ribbon_bar.hpp"
#include "musacad/ui/translate.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

namespace {

/// The standard colour list of the Properties panel's colour control (AutoCAD's ACI 1..7).
struct NamedColor {
    const char* name;
    core::Rgb rgb;
};
constexpr NamedColor kColors[] = {
    {"Red", {255, 0, 0}},      {"Yellow", {255, 255, 0}}, {"Green", {0, 255, 0}},
    {"Cyan", {0, 255, 255}},   {"Blue", {0, 0, 255}},     {"Magenta", {255, 0, 255}},
    {"White", {255, 255, 255}},
};
/// The lineweights offered (hundredths of a millimetre), as in the Layer Properties dialog.
constexpr int kLineweights[] = {0, 5, 9, 13, 15, 18, 20, 25, 30, 35, 40, 50, 53, 60, 70, 80, 90, 100, 106, 120, 140, 158, 200, 211};

QIcon swatch_icon(core::Rgb c) {
    QPixmap px(16, 16);
    px.fill(QColor(c.r, c.g, c.b));
    return QIcon(px);
}

/// A block's picture for the Insert gallery: its segments fitted into a square, in `ink`.
QIcon block_picture(const std::vector<core::Vec2>& pairs, const QColor& ink, int size) {
    QPixmap px(size, size);
    px.fill(Qt::transparent);
    if (pairs.size() >= 2) {
        core::Vec2 lo = pairs.front();
        core::Vec2 hi = pairs.front();
        for (const core::Vec2& p : pairs) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        const double span = std::max({hi.x - lo.x, hi.y - lo.y, 1e-9});
        const double k = (size - 6) / span;
        const double ox = (size - (hi.x - lo.x) * k) * 0.5;
        const double oy = (size - (hi.y - lo.y) * k) * 0.5;
        const auto at = [&](core::Vec2 p) { return QPointF(ox + (p.x - lo.x) * k, size - oy - (p.y - lo.y) * k); };
        QPainter g(&px);
        g.setRenderHint(QPainter::Antialiasing);
        g.setPen(QPen(ink, 1.0));
        for (std::size_t i = 0; i + 1 < pairs.size(); i += 2) {
            g.drawLine(at(pairs[i]), at(pairs[i + 1]));
        }
    }
    return QIcon(px);
}

} // namespace

void MainWindow::build_ribbon() {
    ribbon_ = new RibbonBar(this);

    // ------------------------------------------------------------------ the application menu
    // The Musa mark with "File" and an arrow is the application button (AutoCAD's "A"): the word
    // people look for, and a sign that there is a menu behind it. Alt+F opens it. It holds the file
    // operations that AutoCAD keeps there too: New, Open, Save, Save As, Import, Export,
    // Plot, the DWG converter setup, Options, Check for Updates, About and Exit.
    if (QPushButton* app_btn = ribbon_->app_button()) {
        app_btn->setIcon(QIcon(QStringLiteral(":/branding/musacad_logo.svg")));
        app_btn->setIconSize(QSize(20, 20));
        app_btn->setShortcut(QKeySequence(Qt::ALT | Qt::Key_F));
        app_btn->setToolTip(Text::tr("New, Open, Save, Import, Export, Plot and Options (Alt+F)"));
        const auto file_action = [this](QMenu* m, const QString& icon, const QString& text,
                                        void (MainWindow::*slot)(), const QKeySequence& shortcut = {}) {
            // The keys are shown only: the Quick Access Toolbar's actions have them, and two
            // actions with the same keys would leave neither working.
            QAction* a = m->addAction(ribbon_icon(icon),
                                      shortcut.isEmpty() ? text : text + QLatin1Char('\t') + shortcut.toString(QKeySequence::NativeText));
            connect(a, &QAction::triggered, this, slot);
            return a;
        };
        auto* app_menu = new QMenu(app_btn);
        app_btn->setMenu(app_menu);
        {
            QMenu& menu = *app_menu;
            file_action(&menu, QStringLiteral("assets/ribbon/new.svg"), Text::tr("New"), &MainWindow::file_new,
                        QKeySequence::New);
            file_action(&menu, QStringLiteral("assets/ribbon/open.svg"), Text::tr("Open…"), &MainWindow::file_open,
                        QKeySequence::Open);
            file_action(&menu, QStringLiteral("assets/ribbon/save.svg"), Text::tr("Save"), &MainWindow::file_save,
                        QKeySequence::Save);
            file_action(&menu, QStringLiteral("assets/ribbon/saveas.svg"), Text::tr("Save As…"),
                        &MainWindow::file_save_as, QKeySequence(QStringLiteral("Ctrl+Shift+S")));
            menu.addSeparator();
            QMenu* imp = menu.addMenu(ribbon_icon(QStringLiteral("assets/ribbon/import.svg")), Text::tr("Import"));
            file_action(imp, QStringLiteral("assets/ribbon/file-dxf.svg"), QStringLiteral("DXF…"), &MainWindow::file_import_dxf);
            file_action(imp, QStringLiteral("assets/ribbon/file-dwg.svg"), QStringLiteral("DWG…"), &MainWindow::file_import_dwg);
            QMenu* exp = menu.addMenu(ribbon_icon(QStringLiteral("assets/ribbon/export.svg")), Text::tr("Export"));
            file_action(exp, QStringLiteral("assets/ribbon/file-dxf.svg"), QStringLiteral("DXF…"), &MainWindow::file_export_dxf);
            file_action(exp, QStringLiteral("assets/ribbon/file-dwg.svg"), QStringLiteral("DWG…"), &MainWindow::file_export_dwg);
            file_action(exp, QStringLiteral("assets/ribbon/file-pdf.svg"), Text::tr("PDF (Plot)…"), &MainWindow::open_plot_dialog);
            file_action(exp, QStringLiteral("assets/ribbon/image.svg"), Text::tr("Image…"), &MainWindow::export_image);
            file_action(exp, QStringLiteral("assets/ribbon/file-svg.svg"), Text::tr("SVG…"), &MainWindow::export_svg);
            file_action(&menu, QStringLiteral("assets/ribbon/plot.svg"), Text::tr("Plot…"), &MainWindow::open_plot_dialog,
                        QKeySequence::Print);
            menu.addSeparator();
            file_action(&menu, QStringLiteral("assets/ribbon/convert.svg"), Text::tr("DWG Setup…"),
                        &MainWindow::configure_dwg_converter);
            file_action(&menu, QStringLiteral("assets/ribbon/settings.svg"), Text::tr("Options…"),
                        &MainWindow::open_options_dialog);
            menu.addSeparator();
            file_action(&menu, QStringLiteral("assets/ribbon/refresh.svg"), Text::tr("Check for Updates…"),
                        &MainWindow::check_for_updates);
            file_action(&menu, QStringLiteral("assets/ribbon/bug.svg"), Text::tr("Save Bug Report…"),
                        &MainWindow::save_bug_report);
            file_action(&menu, QStringLiteral("assets/ribbon/info.svg"), Text::tr("About Musa CAD…"),
                        &MainWindow::show_about);
            menu.addSeparator();
            connect(menu.addAction(Text::tr("Exit")), &QAction::triggered, this, &MainWindow::close);
        }
    }

    // ------------------------------------------------------------------ the Quick Access Toolbar
    std::vector<std::pair<QString, QToolButton*>> qat_items; // for its drop-down
    const auto qat = [&](const QString& icon, const QString& tip, const QKeySequence& shortcut,
                         void (MainWindow::*slot)()) {
        auto* a = new QAction(ribbon_icon(icon), shown(tip), this);
        a->setProperty("englishName", tip);
        if (!shortcut.isEmpty()) {
            a->setShortcut(shortcut);
            a->setShortcutContext(Qt::ApplicationShortcut);
            addAction(a); // the shortcut works app-wide
        }
        connect(a, &QAction::triggered, this, slot);
        qat_items.emplace_back(tip, ribbon_->add_qat_action(a));
        return a;
    };
    qat(QStringLiteral("assets/ribbon/new.svg"), QStringLiteral("New"), QKeySequence::New, &MainWindow::file_new);
    qat(QStringLiteral("assets/ribbon/open.svg"), QStringLiteral("Open"), QKeySequence::Open, &MainWindow::file_open);
    qat(QStringLiteral("assets/ribbon/save.svg"), QStringLiteral("Save"), QKeySequence::Save, &MainWindow::file_save);
    qat(QStringLiteral("assets/ribbon/saveas.svg"), QStringLiteral("Save As"), QKeySequence(QStringLiteral("Ctrl+Shift+S")),
        &MainWindow::file_save_as);
    auto* qat_undo = new QAction(ribbon_icon(QStringLiteral("assets/ribbon/undo.svg")), Text::tr("Undo"), this);
    qat_undo->setShortcut(QKeySequence::Undo);
    qat_undo->setShortcutContext(Qt::ApplicationShortcut);
    connect(qat_undo, &QAction::triggered, this, [this] { processor_->undo(); });
    qat_items.emplace_back(QStringLiteral("Undo"), ribbon_->add_qat_action(qat_undo));
    auto* qat_redo = new QAction(ribbon_icon(QStringLiteral("assets/ribbon/redo.svg")), Text::tr("Redo"), this);
    // Ctrl+Y as in AutoCAD, on every platform, then the platform's own Redo keys
    // (Ctrl+Shift+Z on KDE and GNOME, where QKeySequence::Redo has no Ctrl+Y).
    QList<QKeySequence> redo_keys{QKeySequence(Qt::CTRL | Qt::Key_Y)};
    for (const QKeySequence& k : QKeySequence::keyBindings(QKeySequence::Redo)) {
        if (!redo_keys.contains(k)) {
            redo_keys.push_back(k);
        }
    }
    qat_redo->setShortcuts(redo_keys);
    qat_redo->setShortcutContext(Qt::ApplicationShortcut);
    connect(qat_redo, &QAction::triggered, this, [this] { processor_->redo(); });
    qat_items.emplace_back(QStringLiteral("Redo"), ribbon_->add_qat_action(qat_redo));
    qat(QStringLiteral("assets/ribbon/plot.svg"), QStringLiteral("Plot"), QKeySequence::Print, &MainWindow::open_plot_dialog);
    // AutoCAD's Customize Quick Access Toolbar drop-down: tick the tools shown -- the ones
    // above, and commands it can add -- and Show Below the Ribbon. Kept in the settings
    // (except under the self-test and dump harnesses, which run with the defaults).
    {
        const struct Extra {
            const char* name;
            const char* alias;
            const char* icon;
        } kExtras[] = {{"Plot Preview", "PREVIEW", "assets/ribbon/preview.svg"},
                       {"Batch Plot", "PUBLISH", "assets/ribbon/batch-plot.svg"},
                       {"Match Properties", "MA", "assets/ribbon/matchprop.svg"},
                       {"Layer", "LA", "assets/ribbon/layer-props.svg"},
                       {"Properties", "PR", "assets/ribbon/properties.svg"},
                       {"Data Extraction", "DX", "assets/ribbon/table.svg"}};
        std::vector<QString> defaults;
        for (const auto& [name, btn] : qat_items) {
            defaults.push_back(name);
            qat_default_shown_ << name;
        }
        for (const Extra& e : kExtras) {
            auto* a = new QAction(ribbon_icon(QString::fromLatin1(e.icon)), shown(e.name), this);
            const std::string alias = e.alias;
            connect(a, &QAction::triggered, this, [this, alias] {
                command_widget_->focus_input();
                processor_->start_command(alias);
            });
            QToolButton* b = ribbon_->add_qat_action(a);
            b->setVisible(false);
            qat_items.emplace_back(QString::fromLatin1(e.name), b);
        }
        const bool harness = qEnvironmentVariableIsSet("MUSACAD_SELFTEST") || qEnvironmentVariableIsSet("MUSACAD_DUMP_UI") ||
                             qEnvironmentVariableIsSet("MUSACAD_SMOKE");
        QSettings settings;
        QStringList shown;
        for (const QString& d : defaults) {
            shown << d;
        }
        if (!harness && settings.contains(QStringLiteral("qat/shown"))) {
            shown = settings.value(QStringLiteral("qat/shown")).toStringList();
        }
        auto* menu = new QMenu(this);
        menu->setTitle(Text::tr("Customize Quick Access Toolbar"));
        for (const auto& [name, btn] : qat_items) {
            QAction* tick = menu->addAction(name);
            set_name(tick, name);
            tick->setCheckable(true);
            tick->setChecked(shown.contains(name));
            btn->setVisible(tick->isChecked());
            QToolButton* button = btn;
            connect(tick, &QAction::toggled, this, [this, button, menu, harness](bool on) {
                button->setVisible(on);
                if (!harness) {
                    QStringList now;
                    for (QAction* a : menu->actions()) {
                        if (a->isCheckable() && a->isChecked() && a->data().toString() != QStringLiteral("below")) {
                            now << english_name(a);
                        }
                    }
                    QSettings().setValue(QStringLiteral("qat/shown"), now);
                }
            });
        }
        menu->addSeparator();
        qat_more_commands_ = menu->addAction(Text::tr("More Commands..."));
        qat_more_commands_->setObjectName(QStringLiteral("QatMoreCommands"));
        connect(qat_more_commands_, &QAction::triggered, this, &MainWindow::open_qat_customization);
        menu->addSeparator();
        QAction* below = menu->addAction(Text::tr("Show Below the Ribbon"));
        below->setCheckable(true);
        below->setData(QStringLiteral("below"));
        below->setChecked(!harness && settings.value(QStringLiteral("qat/below"), false).toBool());
        ribbon_->set_qat_below(below->isChecked());
        connect(below, &QAction::toggled, this, [this, harness](bool on) {
            ribbon_->set_qat_below(on);
            if (!harness) {
                QSettings().setValue(QStringLiteral("qat/below"), on);
            }
        });
        ribbon_->set_qat_menu(menu);
        qat_menu_ = menu;
        if (!harness) restore_qat_commands();
        qat_persist_ = !harness;
    }

    // Multi-document and clipboard shortcuts (app-wide).
    const auto add_app_shortcut = [this](const QKeySequence& seq, const QString& what, auto slot) {
        auto* act = new QAction(shown(what), this); // named, so the key's purpose is on record (CUI, the docs)
        act->setShortcut(seq);
        act->setShortcutContext(Qt::ApplicationShortcut);
        connect(act, &QAction::triggered, this, slot);
        addAction(act);
    };
    // As AutoCAD has them: Ctrl+C / Ctrl+X ask for objects when none are selected, Ctrl+V
    // asks where, the pasted objects following the cursor.
    const auto clip_copy = [this] { processor_->start_command("COPYCLIP"); };
    const auto clip_cut = [this] { processor_->start_command("CUTCLIP"); };
    const auto clip_paste = [this] { processor_->start_command("PASTECLIP"); };
    add_app_shortcut(QKeySequence::Copy, QStringLiteral("Copy to the clipboard"), clip_copy);
    add_app_shortcut(QKeySequence::Cut, QStringLiteral("Cut to the clipboard"), clip_cut);
    add_app_shortcut(QKeySequence::Paste, QStringLiteral("Paste from the clipboard"), clip_paste);
    add_app_shortcut(QKeySequence(QStringLiteral("Ctrl+Tab")), QStringLiteral("Next drawing tab"), [this] { cycle_document(1); });
    add_app_shortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Tab")), QStringLiteral("Previous drawing tab"), [this] { cycle_document(-1); });
    add_app_shortcut(QKeySequence(QStringLiteral("Ctrl+F4")), QStringLiteral("Close the drawing"), [this] {
        if (viewport_ != nullptr) {
            close_document_tab(viewport_->active_document_id());
        }
    });

    // ------------------------------------------------------------------ helpers
    // A rich tooltip from a registry entry: <b>NAME (ALIAS)</b><br>description.
    const auto cmd_tooltip = [](const command::CommandInfo& info) -> QString {
        QString head = QString::fromStdString(info.name);
        const QString alias = QString::fromStdString(info.primary_alias);
        if (!alias.isEmpty() && alias.compare(head, Qt::CaseInsensitive) != 0) {
            head += QStringLiteral(" (") + alias + QLatin1Char(')');
        }
        QString tip = QStringLiteral("<b>") + head.toHtmlEscaped() + QStringLiteral("</b>");
        if (!info.description.empty()) {
            tip += QStringLiteral("<br>") + shown(info.description).toHtmlEscaped();
        }
        return tip;
    };
    // The icon of a command: the registry's, else a named asset.
    const auto icon_of = [&](const char* alias, const char* fallback = "") -> QIcon {
        const command::CommandInfo* info = processor_->registry().find(alias);
        QString path = info != nullptr ? QString::fromStdString(info->icon) : QString();
        if (path.isEmpty() && fallback[0] != '\0') {
            path = QStringLiteral("assets/ribbon/") + QString::fromUtf8(fallback) + QStringLiteral(".svg");
        }
        return ribbon_icon(path);
    };
    const auto asset = [](const char* name) {
        return ribbon_icon(QStringLiteral("assets/ribbon/") + QString::fromUtf8(name) + QStringLiteral(".svg"));
    };
    // Binds a button to a typed command: object name, tooltip and the click.
    // "musacadCommand" (and "musacadMacro" for a macro's input) names the command a control
    // starts; `musacad --dump-wiki-data` reads them to say where each command is on the ribbon.
    const auto tag = [](QObject* o, const char* alias, const std::vector<std::string>& tokens = {}) {
        o->setProperty("musacadCommand", QString::fromUtf8(alias));
        if (!tokens.empty()) {
            QStringList t;
            for (const std::string& k : tokens) {
                t << QString::fromStdString(k);
            }
            o->setProperty("musacadMacro", t);
        }
    };
    const auto bind = [&](QToolButton* b, const char* alias) {
        b->setObjectName(QStringLiteral("ribbon.cmd.%1").arg(QString::fromUtf8(alias)));
        tag(b, alias);
        if (const command::CommandInfo* info = processor_->registry().find(alias); info != nullptr) {
            b->setToolTip(cmd_tooltip(*info));
        }
        connect(b, &QToolButton::clicked, this, [this, alias] {
            command_widget_->focus_input();
            processor_->start_command(alias);
        });
        return b;
    };
    // A large button (icon over its label) running a command.
    const auto large = [&](RibbonPanel* panel, const QString& label, const char* alias, const char* fallback = "",
                           RibbonTier tier = RibbonTier::Primary) {
        return bind(panel->add_button(icon_of(alias, fallback), label, tier), alias);
    };
    // A small button (icon beside its label) in a column, running a command.
    const auto small = [&](RibbonPanel* panel, QWidget* col, const QString& label, const char* alias,
                           const char* fallback = "") {
        return bind(panel->add_small(col, icon_of(alias, fallback), label), alias);
    };
    // A menu entry running a command.
    const auto action = [&](const char* alias, const QString& text, const char* fallback = "") -> QAction* {
        auto* a = new QAction(icon_of(alias, fallback), shown(text), this);
        tag(a, alias);
        if (const command::CommandInfo* info = processor_->registry().find(alias); info != nullptr) {
            a->setToolTip(cmd_tooltip(*info));
        }
        connect(a, &QAction::triggered, this, [this, alias] {
            command_widget_->focus_input();
            processor_->start_command(alias);
        });
        return a;
    };
    // A menu entry running a command with a macro (AutoCAD's ribbon macros: the option
    // tokens are fed in, "\\" waiting for the user's next input).
    const auto macro = [&](const QString& text, const char* alias, std::vector<std::string> tokens,
                           const char* icon_name = "") -> QAction* {
        auto* a = new QAction(icon_name[0] != '\0' ? asset(icon_name) : icon_of(alias), shown(text), this);
        a->setObjectName(QStringLiteral("ribbon.macro.") + text.toLower().replace(QLatin1Char(' '), QLatin1Char('_')));
        tag(a, alias, tokens);
        if (const command::CommandInfo* info = processor_->registry().find(alias); info != nullptr) {
            a->setToolTip(QStringLiteral("<b>%1</b><br>%2").arg(shown(text).toHtmlEscaped(),
                                                                 shown(info->description).toHtmlEscaped()));
        }
        connect(a, &QAction::triggered, this, [this, alias, tokens] {
            command_widget_->focus_input();
            processor_->start_macro(alias, tokens);
        });
        return a;
    };
    // A large split button: the main area runs `primary`, the arrow opens `menu`.
    const auto large_split = [&](RibbonPanel* panel, const QString& label, const char* primary, QMenu* menu,
                                 const char* fallback = "", RibbonTier tier = RibbonTier::Primary) {
        return bind(panel->add_dropdown(icon_of(primary, fallback), label, menu, /*split=*/true, tier), primary);
    };
    const auto small_split = [&](RibbonPanel* panel, QWidget* col, const QString& label, const char* primary,
                                 QMenu* menu, const char* fallback = "") {
        return bind(panel->add_small_dropdown(col, icon_of(primary, fallback), label, menu, /*split=*/true), primary);
    };
    // A menu of command entries.
    const auto menu_of = [&](std::initializer_list<QAction*> actions) {
        auto* m = new QMenu(this);
        for (QAction* a : actions) {
            m->addAction(a);
        }
        return m;
    };
    // Insert's drop-down, as AutoCAD's: the drawing's blocks in a gallery of pictures -- a pick
    // inserts that block, at the point asked next -- then the Insert window and a drawing file.
    const auto block_gallery = [&]() {
        auto* m = new QMenu(this);
        auto* list = new QListWidget(m);
        list->setObjectName(QStringLiteral("ribbon.block_gallery"));
        list->setViewMode(QListView::IconMode);
        list->setFlow(QListView::LeftToRight);
        list->setWrapping(true);
        list->setResizeMode(QListView::Adjust);
        list->setMovement(QListView::Static);
        list->setIconSize(QSize(64, 64));
        list->setGridSize(QSize(96, 92));
        list->setUniformItemSizes(true);
        list->setFixedSize(96 * 4 + 24, 92 * 3 + 8);
        auto* holder = new QWidgetAction(m);
        holder->setDefaultWidget(list);
        m->addAction(holder);
        m->addSeparator();
        m->addAction(action("I", QStringLiteral("More Options...")));
        m->addAction(macro(QStringLiteral("From Drawing..."), "-INSERT", {"~"}, "insert-drawing"));
        connect(m, &QMenu::aboutToShow, this, [this, list] {
            list->clear();
            const std::vector<std::string> names = viewport_->block_names();
            const auto previews = viewport_->block_previews();
            const QColor ink = palette().color(QPalette::Text);
            for (std::size_t i = 0; i < names.size(); ++i) {
                if (names[i].empty() || names[i].front() == '*') {
                    continue; // anonymous blocks are not offered
                }
                static const std::vector<core::Vec2> kNone;
                const std::vector<core::Vec2>& pairs = previews && i < previews->size() ? (*previews)[i] : kNone;
                auto* item = new QListWidgetItem(block_picture(pairs, ink, 64), QString::fromStdString(names[i]), list);
                item->setToolTip(QString::fromStdString(names[i]));
            }
            if (list->count() == 0) {
                auto* none = new QListWidgetItem(Text::tr("No blocks in this drawing"), list);
                none->setFlags(Qt::NoItemFlags);
            }
        });
        connect(list, &QListWidget::itemClicked, this, [this, m](QListWidgetItem* item) {
            if ((item->flags() & Qt::ItemIsEnabled) == 0) {
                return;
            }
            const std::string name = item->text().toStdString();
            m->close();
            command_widget_->focus_input();
            processor_->start_macro("-INSERT", {name});
        });
        return m;
    };

    // ================================================================== Home
    const int home = ribbon_->add_tab(QStringLiteral("Home"));

    // --- Draw: Line, Polyline, Circle, Arc large; Rectangle / Ellipse / Hatch stacked;
    // the slide-out holds the rest of the draw commands.
    RibbonPanel* draw = ribbon_->add_panel(home, QStringLiteral("Draw"), 100);
    draw->set_representative_icon(asset("line"));
    large(draw, QStringLiteral("Line"), "L");
    large(draw, QStringLiteral("Polyline"), "PL");
    large_split(draw, QStringLiteral("Circle"), "C",
                menu_of({macro(QStringLiteral("Center, Radius"), "C", {}),
                         macro(QStringLiteral("Center, Diameter"), "C", {"\\", "D"}),
                         macro(QStringLiteral("2-Point"), "C", {"2P"}),
                         macro(QStringLiteral("3-Point"), "C", {"3P"}),
                         macro(QStringLiteral("Tan, Tan, Radius"), "C", {"T"}),
                         macro(QStringLiteral("Tan, Tan, Tan"), "C", {"TTT"})}));
    large_split(draw, QStringLiteral("Arc"), "A",
                menu_of({macro(QStringLiteral("3-Point"), "A", {}),
                         macro(QStringLiteral("Start, Center, End"), "A", {"\\", "C"}),
                         macro(QStringLiteral("Start, Center, Angle"), "A", {"\\", "C", "\\", "A"}),
                         macro(QStringLiteral("Start, Center, Length"), "A", {"\\", "C", "\\", "L"}),
                         macro(QStringLiteral("Start, End, Angle"), "A", {"\\", "E", "\\", "A"}),
                         macro(QStringLiteral("Start, End, Direction"), "A", {"\\", "E", "\\", "D"}),
                         macro(QStringLiteral("Start, End, Radius"), "A", {"\\", "E", "\\", "R"}),
                         macro(QStringLiteral("Center, Start, End"), "A", {"C"}),
                         macro(QStringLiteral("Center, Start, Angle"), "A", {"C", "\\", "\\", "A"}),
                         macro(QStringLiteral("Center, Start, Length"), "A", {"C", "\\", "\\", "L"}),
                         macro(QStringLiteral("Continue"), "A", {""})}));
    {
        QWidget* col = draw->add_column(/*icon_only=*/true);
        small_split(draw, col, QStringLiteral("Rectangle"), "REC",
                    menu_of({action("REC", QStringLiteral("Rectangle")), action("POL", QStringLiteral("Polygon"))}));
        small_split(draw, col, QStringLiteral("Ellipse"), "EL",
                    menu_of({macro(QStringLiteral("Center"), "EL", {"C"}),
                             macro(QStringLiteral("Axis, End"), "EL", {}),
                             macro(QStringLiteral("Elliptical Arc"), "EL", {"A"})}));
        small_split(draw, col, QStringLiteral("Hatch"), "H",
                    menu_of({action("H", QStringLiteral("Hatch")),
                             action("GRADIENT", QStringLiteral("Gradient"), "gradient")}));
    }
    {
        QWidget* out = draw->expander();
        QWidget* c1 = draw->add_column_to(out);
        small(draw, c1, QStringLiteral("Revision Cloud"), "REVCLOUD");
        small(draw, c1, QStringLiteral("Wipeout"), "WIPEOUT", "wipeout");
        small(draw, c1, QStringLiteral("Donut"), "DO");
        QWidget* c2 = draw->add_column_to(out);
        bind(draw->add_small_dropdown(c2, icon_of("SPL"), QStringLiteral("Spline"),
                                      menu_of({macro(QStringLiteral("Spline Fit"), "SPL", {"M", "F"}),
                                               macro(QStringLiteral("Spline CV"), "SPL", {"M", "CV"})}),
                                      true),
             "SPL");
        bind(draw->add_small_dropdown(c2, icon_of("PO"), QStringLiteral("Point"),
                                      menu_of({macro(QStringLiteral("Multiple Points"), "MULTIPLE", {"POINT"}, "PO"),
                                               action("DIV", QStringLiteral("Divide")),
                                               action("ME", QStringLiteral("Measure"))}),
                                      true),
             "PO");
        small(draw, c2, QStringLiteral("Polygon"), "POL");
        QWidget* c3 = draw->add_column_to(out);
        small(draw, c3, QStringLiteral("Construction Line"), "XL");
        small(draw, c3, QStringLiteral("Ray"), "RAY");
        bind(draw->add_small_dropdown(c3, asset("region"), QStringLiteral("Region"),
                                      menu_of({action("REGION", QStringLiteral("Region"), "region"),
                                               action("UNION", QStringLiteral("Union"), "region"),
                                               action("SUBTRACT", QStringLiteral("Subtract"), "region"),
                                               action("INTERSECT", QStringLiteral("Intersect"), "region")}),
                                      true),
             "REGION");
    }

    // --- Modify: AutoCAD's three columns of three, then the icon-only Erase / Explode /
    // Offset column; the slide-out holds Lengthen, Edit Polyline, Break, Join, Align...
    RibbonPanel* modify = ribbon_->add_panel(home, QStringLiteral("Modify"), 95);
    modify->set_representative_icon(asset("move"));
    QToolButton* move_btn = nullptr;
    QToolButton* copy_btn = nullptr;
    QToolButton* rotate_btn = nullptr;
    QToolButton* mirror_btn = nullptr;
    QToolButton* scale_btn = nullptr;
    QToolButton* array_btn = nullptr;
    {
        QWidget* c1 = modify->add_column();
        move_btn = small(modify, c1, QStringLiteral("Move"), "M");
        copy_btn = small(modify, c1, QStringLiteral("Copy"), "CO");
        small(modify, c1, QStringLiteral("Stretch"), "S");
        QWidget* c2 = modify->add_column();
        rotate_btn = small(modify, c2, QStringLiteral("Rotate"), "RO");
        mirror_btn = small(modify, c2, QStringLiteral("Mirror"), "MI");
        scale_btn = small(modify, c2, QStringLiteral("Scale"), "SC");
        QWidget* c3 = modify->add_column(/*icon_only=*/true);
        small_split(modify, c3, QStringLiteral("Trim"), "TR",
                    menu_of({action("TR", QStringLiteral("Trim")), action("EX", QStringLiteral("Extend"))}));
        small_split(modify, c3, QStringLiteral("Fillet"), "F",
                    menu_of({action("F", QStringLiteral("Fillet")), action("CHA", QStringLiteral("Chamfer"))}));
        // ARRAY opens the parametric dialog (typing "AR" still runs the command line); the
        // arrow offers the three kinds.
        auto* array_menu = menu_of({action("ARRAYRECT", QStringLiteral("Rectangular Array")),
                                    action("ARRAYPATH", QStringLiteral("Path Array")),
                                    action("ARRAYPOLAR", QStringLiteral("Polar Array")),
                                    action("ARRAYEDIT", QStringLiteral("Edit Array"))});
        array_btn = modify->add_small_dropdown(c3, icon_of("AR"), QStringLiteral("Array"), array_menu, true);
        array_btn->setObjectName(QStringLiteral("ribbon.cmd.array"));
        if (const command::CommandInfo* info = processor_->registry().find("AR"); info != nullptr) {
            array_btn->setToolTip(cmd_tooltip(*info));
        }
        connect(array_btn, &QToolButton::clicked, this, [this] { open_array_dialog(); });
        QWidget* c4 = modify->add_column(/*icon_only=*/true);
        small(modify, c4, QStringLiteral("Erase"), "ERASE");
        small(modify, c4, QStringLiteral("Explode"), "X");
        small(modify, c4, QStringLiteral("Offset"), "O");
        // Rotate / Scale by a typed value with a live ghost, from their arrows (issue #32).
        rotate_btn->setMenu(menu_of({}));
        rotate_btn->menu()->addAction(Text::tr("Rotate by value…"), this, [this] { open_rotate_dialog(); });
        rotate_btn->setPopupMode(QToolButton::MenuButtonPopup);
        scale_btn->setMenu(menu_of({}));
        scale_btn->menu()->addAction(Text::tr("Scale by value…"), this, [this] { open_scale_dialog(); });
        scale_btn->setPopupMode(QToolButton::MenuButtonPopup);
    }
    {
        QWidget* out = modify->expander();
        QWidget* c1 = modify->add_column_to(out);
        small(modify, c1, QStringLiteral("Lengthen"), "LEN");
        small(modify, c1, QStringLiteral("Edit Polyline"), "PE");
        small(modify, c1, QStringLiteral("Break"), "BR");
        QWidget* c2 = modify->add_column_to(out);
        small(modify, c2, QStringLiteral("Break at Point"), "BREAKATPOINT");
        small(modify, c2, QStringLiteral("Join"), "J");
        small(modify, c2, QStringLiteral("Align"), "AL");
        QWidget* c3 = modify->add_column_to(out);
        small(modify, c3, QStringLiteral("Match Properties"), "MA");
        small(modify, c3, QStringLiteral("Blend Curves"), "BLEND", "blend");
        small(modify, c3, QStringLiteral("Delete Duplicate Objects"), "OVERKILL", "overkill");
        // AutoCAD's Draw Order drop-down: the objects selected (or then selected) to the front,
        // the back, above or under others; the text, dimensions or leaders to the front.
        QWidget* c4 = modify->add_column_to(out);
        small_split(modify, c4, QStringLiteral("Draw Order"), "DRAWORDER",
                    menu_of({macro(QStringLiteral("Bring to Front"), "DRAWORDER", {"FRONT"}),
                             macro(QStringLiteral("Send to Back"), "DRAWORDER", {"BACK"}),
                             macro(QStringLiteral("Bring Above Objects"), "DRAWORDER", {"ABOVE"}),
                             macro(QStringLiteral("Send Under Objects"), "DRAWORDER", {"UNDER"}),
                             macro(QStringLiteral("Bring Text to Front"), "TEXTTOFRONT", {"T"}),
                             macro(QStringLiteral("Bring Dimensions to Front"), "TEXTTOFRONT", {"D"}),
                             macro(QStringLiteral("Bring Leaders to Front"), "TEXTTOFRONT", {"L"}),
                             macro(QStringLiteral("Bring All Annotations to Front"), "TEXTTOFRONT", {"A"}),
                             action("HATCHTOBACK", QStringLiteral("Send Hatches to Back"))}));
    }
    // Move / Copy / Mirror / Rotate / Scale / Array ask "Select objects:" when nothing is
    // selected (issue #46), so they stay enabled, as AutoCAD's do.
    (void)move_btn;
    (void)copy_btn;
    (void)mirror_btn;
    (void)rotate_btn;
    (void)scale_btn;
    (void)array_btn;
    selection_required_buttons_.clear();

    // --- Annotation: Text and Dimension large; Linear / Leader / Table stacked; the
    // styles behind the launcher and in the slide-out.
    RibbonPanel* annot = ribbon_->add_panel(home, QStringLiteral("Annotation"), 60);
    annot->set_representative_icon(asset("text"));
    large_split(annot, QStringLiteral("Text"), "MT",
                menu_of({action("MT", QStringLiteral("Multiline Text")), action("DT", QStringLiteral("Single Line"))}));
    large(annot, QStringLiteral("Dimension"), "DIM");
    {
        QWidget* col = annot->add_column(/*icon_only=*/true);
        small_split(annot, col, QStringLiteral("Linear"), "DLI",
                    menu_of({action("DLI", QStringLiteral("Linear")), action("DAL", QStringLiteral("Aligned")),
                             action("DAN", QStringLiteral("Angular")), action("DAR", QStringLiteral("Arc Length")),
                             action("DRA", QStringLiteral("Radius")), action("DDI", QStringLiteral("Diameter")),
                             action("DJO", QStringLiteral("Jogged")), action("DOR", QStringLiteral("Ordinate"))}));
        small_split(annot, col, QStringLiteral("Leader"), "LE",
                    menu_of({action("LE", QStringLiteral("Quick Leader")), action("LEADER", QStringLiteral("Leader"))}));
        small(annot, col, QStringLiteral("Table"), "TB");
    }
    {
        QWidget* out = annot->expander();
        QWidget* c1 = annot->add_column_to(out);
        QToolButton* dimstyle_btn = annot->add_small(c1, asset("dim-style"), QStringLiteral("Dimension Style"));
        dimstyle_btn->setObjectName(QStringLiteral("ribbon.dimstyle"));
        dimstyle_btn->setToolTip(Text::tr("Create and edit dimension styles."));
        tag(dimstyle_btn, "D"); // opens what DIMSTYLE opens
        connect(dimstyle_btn, &QToolButton::clicked, this, [this] { open_dimstyle_dialog(); });
        small(annot, c1, QStringLiteral("Text Style"), "ST", "text-style");
        small(annot, c1, QStringLiteral("Edit Text"), "ED", "text");
        QWidget* c2 = annot->add_column_to(out);
        small(annot, c2, QStringLiteral("Continue"), "DCO");
        small(annot, c2, QStringLiteral("Baseline"), "DBA");
        small(annot, c2, QStringLiteral("Tolerance"), "TOL");
    }
    annot->set_dialog_launcher(QStringLiteral("Dimension Style"), [this] { open_dimstyle_dialog(); });

    // --- Layers: Layer Properties large, the current-layer control, and the layer tools
    // (Off, Isolate, Freeze, Make Current; the slide-out holds the rest).
    RibbonPanel* layers = ribbon_->add_panel(home, QStringLiteral("Layers"), 55);
    layers->set_representative_icon(asset("layers"));
    QToolButton* layer_btn = layers->add_button(asset("layer-props"), QStringLiteral("Layer\nProperties"));
    layer_btn->setObjectName(QStringLiteral("ribbon.layer_manager"));
    tag(layer_btn, "LA"); // opens what LAYER opens
    layer_btn->setToolTip(Text::tr("Open the Layer Properties manager."));
    connect(layer_btn, &QToolButton::clicked, this, [this] { open_layer_dialog(); });
    {
        QWidget* col = layers->add_column(/*icon_only=*/true);
        layer_combo_ = new QComboBox(col);
        layer_combo_->setObjectName(QStringLiteral("CurrentLayerCombo"));
        layer_combo_->setMinimumWidth(190);
        layer_combo_->setIconSize(QSize(64, 16));
        layer_combo_->setToolTip(Text::tr("Current layer. In the list, click a layer's bulb, sun or padlock to turn "
                                                "it off, freeze it or lock it there and then."));
        layer_combo_->view()->viewport()->installEventFilter(this);
        connect(layer_combo_, &QComboBox::activated, this, [this](int index) {
            if (index >= 0) {
                engine_->submit(core::SetCurrentLayerCommand{static_cast<std::uint16_t>(index)});
            }
        });
        col->layout()->addWidget(layer_combo_);
        auto* row = new QWidget(col);
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(0, 0, 0, 0);
        rl->setSpacing(1);
        col->layout()->addWidget(row);
        QWidget* c2 = layers->add_column_to(row, /*icon_only=*/true);
        small(layers, c2, QStringLiteral("Off"), "LAYOFF", "layer-off");
        small(layers, c2, QStringLiteral("Isolate"), "LAYISO", "layer-iso");
        QWidget* c3 = layers->add_column_to(row, /*icon_only=*/true);
        small(layers, c3, QStringLiteral("Freeze"), "LAYFRZ", "layer-freeze");
        small(layers, c3, QStringLiteral("Make Current"), "LAYMCUR", "layer-current");
    }
    {
        QWidget* out = layers->expander();
        QWidget* c1 = layers->add_column_to(out);
        small(layers, c1, QStringLiteral("Turn All Layers On"), "LAYON");
        small(layers, c1, QStringLiteral("Thaw All Layers"), "LAYTHW");
        small(layers, c1, QStringLiteral("Unisolate"), "LAYUNISO");
        QWidget* c2 = layers->add_column_to(out);
        small(layers, c2, QStringLiteral("Lock"), "LAYLCK");
        small(layers, c2, QStringLiteral("Unlock"), "LAYULK");
        small(layers, c2, QStringLiteral("Change to Current Layer"), "LAYCUR");
        QWidget* c3 = layers->add_column_to(out);
        small(layers, c3, QStringLiteral("Previous"), "LAYERP");
        small(layers, c3, QStringLiteral("Layer States"), "LAYERSTATE");
    }

    // --- Block: Insert large; Create / Edit / Define Attributes stacked.
    RibbonPanel* block = ribbon_->add_panel(home, QStringLiteral("Block"), 45);
    block->set_representative_icon(asset("insert"));
    large_split(block, QStringLiteral("Insert"), "I", block_gallery());
    {
        QWidget* col = block->add_column(/*icon_only=*/true);
        small_split(block, col, QStringLiteral("Create"), "B",
                    menu_of({action("B", QStringLiteral("Create Block")), action("W", QStringLiteral("Write Block"))}));
        small(block, col, QStringLiteral("Edit"), "REFEDIT");
        small_split(block, col, QStringLiteral("Edit Attributes"), "EATTEDIT",
                    menu_of({action("EATTEDIT", QStringLiteral("Single")), action("ATTEDIT", QStringLiteral("Command line")),
                             action("BATTMAN", QStringLiteral("Block Attribute Manager"))}));
    }

    // --- Properties: Match Properties large; the colour / linetype / lineweight controls
    // (the selection's, or the current entity properties when nothing is selected).
    RibbonPanel* props = ribbon_->add_panel(home, QStringLiteral("Properties"), 40);
    props->set_representative_icon(asset("color-swatch"));
    large(props, QStringLiteral("Match\nProperties"), "MA", "matchprop");
    {
        QWidget* col = props->add_column(/*icon_only=*/true);
        color_combo_ = new QComboBox(col);
        color_combo_->setObjectName(QStringLiteral("ribbon.color"));
        color_combo_->setToolTip(Text::tr("Object colour: the selection's, or what new objects get (ByLayer or an override)."));
        color_combo_->addItem(asset("color-swatch"), QStringLiteral("ByLayer"));
        for (const NamedColor& c : kColors) {
            color_combo_->addItem(swatch_icon(c.rgb), QString::fromUtf8(c.name));
        }
        color_combo_->addItem(QStringLiteral("Select Colour…"));
        color_combo_->setMinimumWidth(130);
        col->layout()->addWidget(color_combo_);
        linetype_combo_ = new QComboBox(col);
        linetype_combo_->setObjectName(QStringLiteral("ribbon.linetype"));
        linetype_combo_->setToolTip(Text::tr("Linetype: the selection's, or what new objects get."));
        linetype_combo_->addItems({QStringLiteral("ByLayer"), QStringLiteral("Continuous"), QStringLiteral("Dashed"),
                                   QStringLiteral("Center"), QStringLiteral("Hidden")});
        col->layout()->addWidget(linetype_combo_);
        lineweight_combo_ = new QComboBox(col);
        lineweight_combo_->setObjectName(QStringLiteral("ribbon.lineweight"));
        lineweight_combo_->setToolTip(Text::tr("Lineweight: the selection's, or what new objects get."));
        lineweight_combo_->addItem(QStringLiteral("ByLayer"));
        for (const int lw : kLineweights) {
            lineweight_combo_->addItem(QStringLiteral("%1 mm").arg(lw / 100.0, 0, 'f', 2), lw);
        }
        col->layout()->addWidget(lineweight_combo_);
        connect(color_combo_, &QComboBox::activated, this, [this](int index) { apply_property_combo(core::PropertyId::Color, index); });
        connect(linetype_combo_, &QComboBox::activated, this,
                [this](int index) { apply_property_combo(core::PropertyId::Linetype, index); });
        connect(lineweight_combo_, &QComboBox::activated, this,
                [this](int index) { apply_property_combo(core::PropertyId::Lineweight, index); });
    }
    {
        QWidget* out = props->expander();
        QWidget* c1 = props->add_column_to(out);
        small(props, c1, QStringLiteral("Linetype Scale"), "LTS");
        small(props, c1, QStringLiteral("List"), "LI");
        QToolButton* lwt_btn = props->add_small(c1, asset("lwt"), QStringLiteral("Lineweight Display"));
        lwt_btn->setObjectName(QStringLiteral("ribbon.lwt"));
        tag(lwt_btn, "LWDISPLAY");
        lwt_btn->setToolTip(Text::tr("Toggle display of lineweights (LWDISPLAY)."));
        lwt_btn->setCheckable(true);
        lwt_btn->setChecked(true); // LWDISPLAY defaults on
        connect(lwt_btn, &QToolButton::toggled, this,
                [this](bool on) { engine_->submit(core::SetLineweightDisplayCommand{on}); });
    }
    props->set_dialog_launcher(QStringLiteral("Properties palette"), [this] {
        command_widget_->focus_input();
        processor_->start_command("PR");
    });

    // --- Groups: Group large; Ungroup / Group Selection stacked.
    RibbonPanel* groups = ribbon_->add_panel(home, QStringLiteral("Groups"), 30);
    groups->set_representative_icon(asset("group"));
    large(groups, QStringLiteral("Group"), "G");
    {
        QWidget* col = groups->add_column(/*icon_only=*/true);
        small(groups, col, QStringLiteral("Ungroup"), "UNGROUP");
        small(groups, col, QStringLiteral("Group Edit"), "GROUPEDIT");
        QToolButton* pick = groups->add_small(col, asset("group-select"), QStringLiteral("Group Selection On/Off"));
        pick->setObjectName(QStringLiteral("ribbon.pickstyle"));
        pick->setToolTip(Text::tr("Whether picking one member selects its whole group (PICKSTYLE)."));
        pick->setCheckable(true);
        pick->setChecked(true);
        tag(pick, "PICKSTYLE");
        connect(pick, &QToolButton::toggled, this, [this](bool on) {
            processor_->start_macro("PICKSTYLE", {on ? "1" : "0"});
        });
    }

    // --- Utilities: Measure large; Quick Select / Quick Calculator / ID Point stacked.
    RibbonPanel* util = ribbon_->add_panel(home, QStringLiteral("Utilities"), 25);
    util->set_representative_icon(asset("measure"));
    large_split(util, QStringLiteral("Measure"), "DI",
                menu_of({action("DI", QStringLiteral("Distance")), action("AA", QStringLiteral("Area")),
                         action("ID", QStringLiteral("ID Point")), action("LI", QStringLiteral("List"))}),
                "distance");
    {
        QWidget* col = util->add_column(/*icon_only=*/true);
        small(util, col, QStringLiteral("Quick Select"), "QSELECT", "quick-select");
        small(util, col, QStringLiteral("Quick Calculator"), "QUICKCALC", "calculator");
        small(util, col, QStringLiteral("ID Point"), "ID");
    }

    // --- Clipboard: Paste large; Cut / Copy Clip / Copy with Base Point stacked.
    RibbonPanel* clip = ribbon_->add_panel(home, QStringLiteral("Clipboard"), 20);
    clip->set_representative_icon(asset("paste"));
    {
        QToolButton* paste = clip->add_button(asset("paste"), QStringLiteral("Paste"));
        paste->setObjectName(QStringLiteral("ribbon.paste"));
        tag(paste, "PASTECLIP");
        paste->setToolTip(Text::tr("<b>PASTECLIP (Ctrl+V)</b><br>Paste what the clipboard holds at a point: "
                                         "objects from any Musa CAD window, an image, or text."));
        connect(paste, &QToolButton::clicked, this, clip_paste);
        QWidget* col = clip->add_column(/*icon_only=*/true);
        QToolButton* cut = clip->add_small(col, asset("cut"), QStringLiteral("Cut"));
        cut->setObjectName(QStringLiteral("ribbon.cut"));
        tag(cut, "CUTCLIP");
        cut->setToolTip(Text::tr("<b>CUT (Ctrl+X)</b><br>Move the selection to the clipboard."));
        connect(cut, &QToolButton::clicked, this, clip_cut);
        QToolButton* copyc = clip->add_small(col, asset("copyclip"), QStringLiteral("Copy Clip"));
        copyc->setObjectName(QStringLiteral("ribbon.copyclip"));
        tag(copyc, "COPYCLIP");
        copyc->setToolTip(Text::tr("<b>COPYCLIP (Ctrl+C)</b><br>Copy the selection to the clipboard, as "
                                         "objects for Musa CAD and a picture for other programs."));
        connect(copyc, &QToolButton::clicked, this, clip_copy);
        QToolButton* copyb = clip->add_small(col, asset("copybase"), QStringLiteral("Copy with Base Point"));
        copyb->setObjectName(QStringLiteral("ribbon.copybase"));
        copyb->setToolTip(Text::tr("<b>COPYBASE</b><br>Copy with a base point: the point a paste puts on "
                                         "the insertion point."));
        tag(copyb, "COPYBASE");
        connect(copyb, &QToolButton::clicked, this, [this] { processor_->start_command("COPYBASE"); });
        selection_required_buttons_.push_back(cut);
        selection_required_buttons_.push_back(copyc);
        cut->setEnabled(false);
        copyc->setEnabled(false);
    }

    // ================================================================== Insert
    const int insert = ribbon_->add_tab(QStringLiteral("Insert"));
    RibbonPanel* iblock = ribbon_->add_panel(insert, QStringLiteral("Block"), 60);
    iblock->set_representative_icon(asset("insert"));
    large_split(iblock, QStringLiteral("Insert"), "I", block_gallery());
    {
        QWidget* col = iblock->add_column();
        small_split(iblock, col, QStringLiteral("Create"), "B",
                    menu_of({action("B", QStringLiteral("Create Block")), action("W", QStringLiteral("Write Block"))}));
        small(iblock, col, QStringLiteral("Edit"), "REFEDIT");
        small(iblock, col, QStringLiteral("Explode"), "X");
        // A drawing file inserted as a block (INSERT's ~), at its base point (BASE).
        QWidget* col2 = iblock->add_column();
        QToolButton* fd = iblock->add_small(col2, asset("insert-drawing"), QStringLiteral("From Drawing"));
        fd->setObjectName(QStringLiteral("ribbon.insert_drawing"));
        fd->setToolTip(Text::tr("<b>INSERT ~</b><br>Insert a drawing file as a block, at its base point."));
        tag(fd, "-INSERT", {"~"});
        connect(fd, &QToolButton::clicked, this, [this] {
            command_widget_->focus_input();
            processor_->start_macro("-INSERT", {"~"});
        });
        small(iblock, col2, QStringLiteral("Set Base Point"), "BASE");
    }
    RibbonPanel* blockdef = ribbon_->add_panel(insert, QStringLiteral("Block Definition"), 55);
    blockdef->set_representative_icon(asset("attdef"));
    large(blockdef, QStringLiteral("Define\nAttributes"), "ATT");
    {
        QWidget* col = blockdef->add_column();
        small_split(blockdef, col, QStringLiteral("Edit Attribute"), "EATTEDIT",
                    menu_of({action("EATTEDIT", QStringLiteral("Single")), action("ATTEDIT", QStringLiteral("Command line")),
                             action("ATTDISP", QStringLiteral("Attribute Display"))}));
        small(blockdef, col, QStringLiteral("Manage Attributes"), "BATTMAN");
        small(blockdef, col, QStringLiteral("Synchronize"), "ATTSYNC");
        QWidget* col2 = blockdef->add_column();
        small(blockdef, col2, QStringLiteral("Block Editor"), "BE");
        small(blockdef, col2, QStringLiteral("Edit Reference"), "REFEDIT");
    }
    RibbonPanel* reference = ribbon_->add_panel(insert, QStringLiteral("Reference"), 50);
    reference->set_representative_icon(asset("xref"));
    large_split(reference, QStringLiteral("Attach"), "XR",
                menu_of({macro(QStringLiteral("Attach Xref"), "XR", {"A"}), macro(QStringLiteral("Overlay Xref"), "XR", {"O"}), action("IAT", QStringLiteral("Attach Image"), "image")}));
    {
        QWidget* col = reference->add_column();
        bind(reference->add_small_dropdown(col, asset("imageclip"), QStringLiteral("Clip"),
                                           menu_of({action("XC", QStringLiteral("Clip Block or Xref"), "imageclip"),
                                                    action("ICL", QStringLiteral("Clip Image"), "imageclip")}),
                                           false),
             "ICL");
        bind(reference->add_small_dropdown(col, asset("imageframe"), QStringLiteral("Frames"),
                                           menu_of({macro(QStringLiteral("Hide frames"), "IMAGEFRAME", {"0"}, "imageframe"),
                                                    macro(QStringLiteral("Show and plot frames"), "IMAGEFRAME", {"1"}, "imageframe"),
                                                    macro(QStringLiteral("Show frames, do not plot"), "IMAGEFRAME", {"2"}, "imageframe")}),
                                           false),
             "IMAGEFRAME");
        bind(reference->add_small_dropdown(col, asset("xref"), QStringLiteral("External References"),
                                           menu_of({macro(QStringLiteral("List"), "XR", {"?"}), macro(QStringLiteral("Reload"), "XR", {"R"}),
                                                    macro(QStringLiteral("Unload"), "XR", {"U"}), macro(QStringLiteral("Bind"), "XR", {"B"}),
                                                    macro(QStringLiteral("Change Path"), "XR", {"P"}), macro(QStringLiteral("Detach"), "XR", {"D"})}),
                                           false),
             "XR");
    }
    RibbonPanel* compare = ribbon_->add_panel(insert, QStringLiteral("Compare"), 25);
    compare->set_representative_icon(asset("compare"));
    large_split(compare, QStringLiteral("Compare"), "COMPARE",
                menu_of({action("COMPARE", QStringLiteral("Compare Drawings"), "compare"),
                         action("COMPARENEXT", QStringLiteral("Next Change"), "compare"),
                         action("COMPAREPREV", QStringLiteral("Previous Change"), "compare")}));
    RibbonPanel* import_p = ribbon_->add_panel(insert, QStringLiteral("Import"), 30);
    import_p->set_representative_icon(asset("import"));
    {
        auto* m = new QMenu(this);
        connect(m->addAction(ribbon_icon(QStringLiteral("assets/ribbon/file-dxf.svg")), QStringLiteral("DXF…")), &QAction::triggered,
                this, &MainWindow::file_import_dxf);
        connect(m->addAction(ribbon_icon(QStringLiteral("assets/ribbon/file-dwg.svg")), QStringLiteral("DWG…")), &QAction::triggered,
                this, &MainWindow::file_import_dwg);
        QToolButton* b = import_p->add_dropdown(asset("import"), QStringLiteral("Import"), m, /*split=*/false, RibbonTier::Primary);
        b->setObjectName(QStringLiteral("ribbon.import"));
        b->setToolTip(Text::tr("Import geometry from a DXF or DWG file."));
    }
    RibbonPanel* data = ribbon_->add_panel(insert, QStringLiteral("Data"), 20);
    data->set_representative_icon(asset("field"));
    large(data, QStringLiteral("Field"), "FIELD", "field");
    {
        QWidget* col = data->add_column();
        small(data, col, QStringLiteral("Table"), "TB");
        small(data, col, QStringLiteral("Update Fields"), "UPDATEFIELD");
        small(data, col, QStringLiteral("Data Link"), "DATALINK", "table");
        QWidget* col2 = data->add_column();
        small(data, col2, QStringLiteral("Extract Data"), "DX");
        // AutoCAD's Linking & Extraction: every linked table read again from its file, or
        // the tables picked written back to theirs.
        QToolButton* down = data->add_small(col2, asset("data-download"), QStringLiteral("Download from Source"));
        down->setToolTip(Text::tr("<b>DATALINKUPDATE</b><br>Read every linked table again from its file."));
        tag(down, "DATALINKUPDATE", {"U", "K"});
        connect(down, &QToolButton::clicked, this, [this] { processor_->start_macro("DATALINKUPDATE", {"U", "K"}); });
        QToolButton* up = data->add_small(col2, asset("data-upload"), QStringLiteral("Upload to Source"));
        up->setToolTip(Text::tr("<b>DATALINKUPDATE</b><br>Write the tables you pick back to their files."));
        tag(up, "DATALINKUPDATE", {"W"});
        connect(up, &QToolButton::clicked, this, [this] {
            command_widget_->focus_input();
            processor_->start_macro("DATALINKUPDATE", {"W"});
        });
    }

    // ================================================================== Annotate
    const int annotate = ribbon_->add_tab(QStringLiteral("Annotate"));
    RibbonPanel* text = ribbon_->add_panel(annotate, QStringLiteral("Text"), 60);
    text->set_representative_icon(asset("text"));
    large_split(text, QStringLiteral("Multiline\nText"), "MT",
                menu_of({action("MT", QStringLiteral("Multiline Text")), action("DT", QStringLiteral("Single Line"))}));
    {
        // The Text Style combo over Edit Text and Find Text; the panel's launcher opens the
        // Text Style window.
        QWidget* col = text->add_column();
        text_style_combo_ = new QComboBox(col);
        text_style_combo_->setObjectName(QStringLiteral("ribbon.text_style"));
        text_style_combo_->setToolTip(Text::tr("Text Style: the style new text takes."));
        text_style_combo_->setMinimumWidth(130);
        connect(text_style_combo_, &QComboBox::activated, this, [this](int index) {
            if (index >= 0) {
                engine_->submit(core::SetCurrentTextStyleCommand{text_style_combo_->itemText(index).toStdString()});
            }
        });
        col->layout()->addWidget(text_style_combo_);
        // The text height new text takes (TEXTSIZE), typed or picked.
        text_height_combo_ = new QComboBox(col);
        text_height_combo_->setObjectName(QStringLiteral("ribbon.text_height"));
        text_height_combo_->setEditable(true);
        text_height_combo_->setInsertPolicy(QComboBox::NoInsert);
        text_height_combo_->setToolTip(Text::tr("Text Height: the height new text takes (TEXTSIZE)."));
        text_height_combo_->addItems({QStringLiteral("1.8"), QStringLiteral("2.5"), QStringLiteral("3.5"), QStringLiteral("5"),
                                      QStringLiteral("7"), QStringLiteral("10")});
        text_height_combo_->setEditText(QString::number(processor_->text_size()));
        connect(text_height_combo_, &QComboBox::textActivated, this, [this](const QString& s) {
            bool ok = false;
            const double h = s.trimmed().toDouble(&ok);
            if (ok && h > 0.0) {
                processor_->set_text_size(h);
            }
            text_height_combo_->setEditText(QString::number(processor_->text_size()));
        });
        col->layout()->addWidget(text_height_combo_);
        small(text, col, QStringLiteral("Find Text"), "FIND", "find");
        QWidget* col2 = text->add_column();
        small(text, col2, QStringLiteral("Edit Text"), "ED", "text");
        small(text, col2, QStringLiteral("Check Spelling"), "SPELL", "spell");
    }
    text->set_dialog_launcher(QStringLiteral("Text Style"), [this] { open_text_style_dialog(); });
    RibbonPanel* dims = ribbon_->add_panel(annotate, QStringLiteral("Dimensions"), 55);
    dims->set_representative_icon(asset("dim"));
    large(dims, QStringLiteral("Dimension"), "DIM");
    {
        // The Dimension Style combo over the dimension types and Continue.
        QWidget* col = dims->add_column();
        dim_style_combo_ = new QComboBox(col);
        dim_style_combo_->setObjectName(QStringLiteral("ribbon.dim_style"));
        dim_style_combo_->setToolTip(Text::tr("Dimension Style: the style new dimensions take."));
        dim_style_combo_->setMinimumWidth(130);
        connect(dim_style_combo_, &QComboBox::activated, this, [this](int index) {
            if (index >= 0) {
                engine_->submit(core::SetCurrentDimStyleCommand{dim_style_combo_->itemText(index).toStdString(), false});
            }
        });
        col->layout()->addWidget(dim_style_combo_);
        small_split(dims, col, QStringLiteral("Linear"), "DLI",
                    menu_of({action("DLI", QStringLiteral("Linear")), action("DAL", QStringLiteral("Aligned")),
                             action("DAN", QStringLiteral("Angular")), action("DAR", QStringLiteral("Arc Length")),
                             action("DRA", QStringLiteral("Radius")), action("DDI", QStringLiteral("Diameter")),
                             action("DJO", QStringLiteral("Jogged")), action("DOR", QStringLiteral("Ordinate"))}));
        small_split(dims, col, QStringLiteral("Continue"), "DCO",
                    menu_of({action("DCO", QStringLiteral("Continue")), action("DBA", QStringLiteral("Baseline"))}));
    }
    {
        QWidget* out = dims->expander();
        QWidget* c1 = dims->add_column_to(out);
        small(dims, c1, QStringLiteral("Tolerance"), "TOL");
        small(dims, c1, QStringLiteral("Datum"), "DIMDATUM", "datum");
        small(dims, c1, QStringLiteral("Center Mark"), "CM", "centermark");
        QWidget* c2 = dims->add_column_to(out);
        QToolButton* ds = dims->add_small(c2, asset("dim-style"), QStringLiteral("Dimension Style"));
        ds->setObjectName(QStringLiteral("ribbon.dimstyle2"));
        tag(ds, "D");
        ds->setToolTip(Text::tr("Create and edit dimension styles."));
        connect(ds, &QToolButton::clicked, this, [this] { open_dimstyle_dialog(); });
        small(dims, c2, QStringLiteral("Jog Line"), "DJL");
        QWidget* c3 = dims->add_column_to(out);
        small(dims, c3, QStringLiteral("Inspect"), "DIMINSPECT");
        small(dims, c3, QStringLiteral("Break"), "DIMBREAK");
    }
    dims->set_dialog_launcher(QStringLiteral("Dimension Style"), [this] { open_dimstyle_dialog(); });
    RibbonPanel* leaders = ribbon_->add_panel(annotate, QStringLiteral("Leaders"), 40);
    leaders->set_representative_icon(asset("leader"));
    large_split(leaders, QStringLiteral("Multileader"), "MLEADER",
                menu_of({action("MLEADER", QStringLiteral("Multileader")), action("LE", QStringLiteral("Quick Leader")),
                         action("LEADER", QStringLiteral("Leader"))}));
    {
        // The Multileader Style combo: the style new multileaders take.
        QWidget* col = leaders->add_column();
        mleader_style_combo_ = new QComboBox(col);
        mleader_style_combo_->setObjectName(QStringLiteral("ribbon.mleader_style"));
        mleader_style_combo_->setToolTip(Text::tr("Multileader Style: the style new multileaders take."));
        mleader_style_combo_->setMinimumWidth(130);
        connect(mleader_style_combo_, &QComboBox::activated, this, [this](int index) {
            if (index >= 0) {
                engine_->submit(core::MLeaderStyleCommand{core::MLeaderStyleCommand::Op::SetCurrent,
                                                          mleader_style_combo_->itemText(index).toStdString(), {}});
            }
        });
        col->layout()->addWidget(mleader_style_combo_);
        small(leaders, col, QStringLiteral("Align"), "MLEADERALIGN");
        QWidget* edit = leaders->add_column(); // MLEADEREDIT's two halves, as AutoCAD's panel has them
        small(leaders, edit, QStringLiteral("Add Leader"), "AIMLEADEREDITADD");
        small(leaders, edit, QStringLiteral("Remove Leader"), "AIMLEADEREDITREMOVE");
        small(leaders, edit, QStringLiteral("Collect"), "MLEADERCOLLECT");
    }
    leaders->set_dialog_launcher(QStringLiteral("Multileader Style"), [this] { open_mleader_style_dialog(); });
    RibbonPanel* tables = ribbon_->add_panel(annotate, QStringLiteral("Tables"), 30);
    tables->set_representative_icon(asset("table"));
    large(tables, QStringLiteral("Table"), "TB");
    {
        // The Table Style combo; the panel's launcher opens the Table Style window.
        QWidget* col = tables->add_column();
        table_style_combo_ = new QComboBox(col);
        table_style_combo_->setObjectName(QStringLiteral("ribbon.table_style"));
        table_style_combo_->setToolTip(Text::tr("Table Style: the style new tables take."));
        table_style_combo_->setMinimumWidth(120);
        connect(table_style_combo_, &QComboBox::activated, this, [this](int index) {
            if (index >= 0) {
                engine_->submit(core::TableStyleCommand{core::TableStyleCommand::Op::SetCurrent,
                                                        table_style_combo_->itemText(index).toStdString(), {}});
            }
        });
        col->layout()->addWidget(table_style_combo_);
        small(tables, col, QStringLiteral("Table Style"), "TS");
    }
    tables->set_dialog_launcher(QStringLiteral("Table Style"), [this] { open_table_style_dialog(); });
    RibbonPanel* markup = ribbon_->add_panel(annotate, QStringLiteral("Markup"), 20);
    markup->set_representative_icon(asset("revcloud"));
    large(markup, QStringLiteral("Revision\nCloud"), "REVCLOUD");
    large(markup, QStringLiteral("Wipeout"), "WIPEOUT", "wipeout", RibbonTier::Secondary);

    // ================================================================== Parametric
    const int parametric = ribbon_->add_tab(QStringLiteral("Parametric"));
    RibbonPanel* geometric = ribbon_->add_panel(parametric, QStringLiteral("Geometric"), 50);
    geometric->set_representative_icon(asset("c-coincident"));
    large(geometric, QStringLiteral("Auto\nConstrain"), "AUTOCONSTRAIN");
    {
        const char* names[12][3] = {{"Coincident", "GCCOINCIDENT", "c-coincident"},
                                    {"Collinear", "GCCOLLINEAR", "c-collinear"},
                                    {"Concentric", "GCCONCENTRIC", "c-concentric"},
                                    {"Fix", "GCFIX", "c-fix"},
                                    {"Parallel", "GCPARALLEL", "c-parallel"},
                                    {"Perpendicular", "GCPERPENDICULAR", "c-perpendicular"},
                                    {"Horizontal", "GCHORIZONTAL", "c-horizontal"},
                                    {"Vertical", "GCVERTICAL", "c-vertical"},
                                    {"Tangent", "GCTANGENT", "c-tangent"},
                                    {"Smooth", "GCSMOOTH", "c-smooth"},
                                    {"Symmetric", "GCSYMMETRIC", "c-symmetric"},
                                    {"Equal", "GCEQUAL", "c-equal"}};
        QWidget* col = nullptr;
        for (int i = 0; i < 12; ++i) {
            if (i % 3 == 0) {
                col = geometric->add_column();
            }
            small(geometric, col, QString::fromUtf8(names[i][0]), names[i][1], names[i][2]);
        }
    }
    {
        auto* marks = new QMenu(this);
        for (const auto& [label, key] : {std::pair{"Show All", "S"}, std::pair{"Hide All", "H"}}) {
            QAction* a = marks->addAction(shown(QString::fromUtf8(label)));
            tag(a, "CONSTRAINTBAR", {key});
            connect(a, &QAction::triggered, this, [this, key = QString::fromUtf8(key)] {
                command_widget_->focus_input();
                processor_->start_macro("CONSTRAINTBAR", {key.toStdString()});
            });
        }
        geometric->add_small_dropdown(geometric->add_column(), asset("constraint-marks"), QStringLiteral("Marks"), marks, /*split=*/false);
    }
    RibbonPanel* dimensional = ribbon_->add_panel(parametric, QStringLiteral("Dimensional"), 40);
    dimensional->set_representative_icon(asset("dc-linear"));
    {
        QWidget* c1 = dimensional->add_column();
        small(dimensional, c1, QStringLiteral("Linear"), "DCLINEAR");
        small(dimensional, c1, QStringLiteral("Aligned"), "DCALIGNED");
        small(dimensional, c1, QStringLiteral("Angular"), "DCANGULAR");
        QWidget* c2 = dimensional->add_column();
        small(dimensional, c2, QStringLiteral("Radius"), "DCRADIUS");
        small(dimensional, c2, QStringLiteral("Diameter"), "DCDIAMETER");
    }
    RibbonPanel* pmanage = ribbon_->add_panel(parametric, QStringLiteral("Manage"), 30);
    pmanage->set_representative_icon(asset("parameters"));
    large(pmanage, QStringLiteral("Delete\nConstraints"), "DELCONSTRAINT", "delconstraint");
    large(pmanage, QStringLiteral("Parameters\nManager"), "PARAMETERS", "parameters");

    // ================================================================== View
    const int view = ribbon_->add_tab(QStringLiteral("View"));
    RibbonPanel* nav = ribbon_->add_panel(view, QStringLiteral("Navigate 2D"), 60);
    nav->set_representative_icon(asset("zoom"));
    {
        auto* zoom_menu = new QMenu(this);
        QAction* ze = zoom_menu->addAction(asset("zoom-extents"), QStringLiteral("Zoom Extents"));
        tag(ze, "Z", {"E"});
        connect(ze, &QAction::triggered, this, [this] { processor_->start_macro("Z", {"E"}); });
        zoom_menu->addAction(macro(QStringLiteral("Zoom Window"), "Z", {"W"}, "zoom-window"));
        zoom_menu->addAction(macro(QStringLiteral("Zoom Object"), "Z", {"O"}, "zoom-object"));
        zoom_menu->addAction(macro(QStringLiteral("Zoom Previous"), "Z", {"P"}, "zoom-previous"));
        zoom_menu->addSeparator();
        zoom_menu->addAction(macro(QStringLiteral("Zoom All"), "Z", {"A"}));
        zoom_menu->addAction(macro(QStringLiteral("Zoom In"), "Z", {"2x"}, "zoom-in"));
        zoom_menu->addAction(macro(QStringLiteral("Zoom Out"), "Z", {"0.5x"}, "zoom-out"));
        zoom_menu->addAction(macro(QStringLiteral("Zoom Scale"), "Z", {"S"}));
        QToolButton* zoom = nav->add_dropdown(asset("zoom"), QStringLiteral("Zoom"), zoom_menu, /*split=*/true, RibbonTier::Primary);
        zoom->setObjectName(QStringLiteral("ribbon.cmd.Z"));
        tag(zoom, "Z");
        zoom->setToolTip(Text::tr("<b>ZOOM (Z)</b><br>Zoom in or out to change the view magnification."));
        connect(zoom, &QToolButton::clicked, this, [this] { processor_->start_macro("Z", {"E"}); });
        QWidget* col = nav->add_column();
        QToolButton* zext = nav->add_small(col, asset("zoom-extents"), QStringLiteral("Zoom Extents"));
        zext->setObjectName(QStringLiteral("ribbon.zoom_extents"));
        tag(zext, "Z", {"E"});
        zext->setToolTip(Text::tr("Zoom to show the full drawing extents."));
        connect(zext, &QToolButton::clicked, this, [this] { processor_->start_macro("Z", {"E"}); });
        small(nav, col, QStringLiteral("Pan"), "P", "pan");
    }
    // --- Viewport Tools: the navigation bar shown or hidden (the UCS icon and the ViewCube
    // are not there yet).
    RibbonPanel* vtools = ribbon_->add_panel(view, QStringLiteral("Viewport Tools"), 30);
    vtools->set_representative_icon(asset("nav-bar"));
    {
        // The bar itself: Pan and the Zoom tools, at the drawing's right edge.
        navbar_ = new QToolBar(Text::tr("Navigation Bar"), this);
        navbar_->setObjectName(QStringLiteral("NavigationBar"));
        navbar_->setOrientation(Qt::Vertical);
        navbar_->setMovable(false);
        navbar_->setIconSize(QSize(20, 20));
        const auto nav_action = [&](const char* icon, const QString& tip, auto fn) {
            QAction* a = navbar_->addAction(asset(icon), tip);
            a->setToolTip(tip);
            connect(a, &QAction::triggered, this, fn);
        };
        nav_action("pan", QStringLiteral("Pan"), [this] {
            command_widget_->focus_input();
            processor_->start_command("P");
        });
        nav_action("zoom-extents", QStringLiteral("Zoom Extents"), [this] { processor_->start_macro("Z", {"E"}); });
        nav_action("zoom-window", QStringLiteral("Zoom Window"), [this] {
            command_widget_->focus_input();
            processor_->start_macro("Z", {"W"});
        });
        nav_action("zoom-object", QStringLiteral("Zoom Object"), [this] { processor_->start_macro("Z", {"O"}); });
        nav_action("zoom-previous", QStringLiteral("Zoom Previous"), [this] { processor_->start_macro("Z", {"P"}); });
        nav_action("zoom-in", QStringLiteral("Zoom In"), [this] { processor_->start_macro("Z", {"2x"}); });
        nav_action("zoom-out", QStringLiteral("Zoom Out"), [this] { processor_->start_macro("Z", {"0.5x"}); });
        addToolBar(Qt::RightToolBarArea, navbar_);
        navbar_->setVisible(false);
        navbar_toggle_ = vtools->add_button(asset("nav-bar"), QStringLiteral("Navigation\nBar"), RibbonTier::Primary);
        navbar_toggle_->setObjectName(QStringLiteral("ribbon.navbar"));
        tag(navbar_toggle_, "NAVBAR");
        navbar_toggle_->setCheckable(true);
        navbar_toggle_->setToolTip(Text::tr("<b>NAVBAR</b><br>Show or hide the navigation bar: Pan and the Zoom tools at "
                                                  "the drawing's right edge."));
        connect(navbar_toggle_, &QToolButton::toggled, this, [this](bool on) { show_navbar(on); });
        ucsicon_toggle_ = vtools->add_button(asset("ucs-icon"), QStringLiteral("UCS\nIcon"), RibbonTier::Secondary);
        ucsicon_toggle_->setObjectName(QStringLiteral("ribbon.ucsicon"));
        tag(ucsicon_toggle_, "UCSICON");
        ucsicon_toggle_->setCheckable(true);
        ucsicon_toggle_->setChecked(true);
        ucsicon_toggle_->setToolTip(Text::tr("<b>UCSICON</b><br>Show or hide the UCS icon."));
        connect(ucsicon_toggle_, &QToolButton::toggled, this, [this](bool on) {
            const int v = viewport_->selection_setting("UCSICON");
            viewport_->set_selection_setting("UCSICON", on ? (v | 1) : (v & ~1));
        });
        vtools->add_placeholder(asset("view-cube"), QStringLiteral("View\nCube"), RibbonTier::Secondary);
    }

    RibbonPanel* coordinates = ribbon_->add_panel(view, QStringLiteral("Coordinates"), 48);
    coordinates->set_representative_icon(asset("ucs"));
    large(coordinates, QStringLiteral("UCS"), "UCS", "ucs");
    {
        QWidget* col = coordinates->add_column();
        const auto option = [&](const QString& label, const char* key, const char* icon, const QString& tip) {
            QToolButton* b = coordinates->add_small(col, asset(icon), label);
            tag(b, "UCS");
            b->setToolTip(tip);
            connect(b, &QToolButton::clicked, this, [this, key] {
                command_widget_->focus_input();
                processor_->start_macro("UCS", {key});
            });
        };
        option(QStringLiteral("World"), "W", "ucs-world", Text::tr("<b>UCS World</b><br>Back to the drawing's own coordinate system."));
        option(QStringLiteral("Object"), "OB", "ucs-object", Text::tr("<b>UCS Object</b><br>Along a line, polyline, text or block."));
        option(QStringLiteral("Named"), "NA", "ucs-named", Text::tr("<b>UCS Named</b><br>Save, restore, list or delete coordinate systems."));
    }

    RibbonPanel* named = ribbon_->add_panel(view, QStringLiteral("Named Views"), 50);
    named->set_representative_icon(asset("view"));
    large_split(named, QStringLiteral("Named\nViews"), "V",
                menu_of({macro(QStringLiteral("Save View"), "-V", {"S"}, "view"), macro(QStringLiteral("Restore View"), "-V", {"R"}, "view"),
                         macro(QStringLiteral("Delete View"), "-V", {"D"}, "view"), macro(QStringLiteral("List Views"), "-V", {"?"}, "view")}));
    {
        QWidget* col = named->add_column();
        bind(named->add_small(col, asset("view-new"), QStringLiteral("New View")), "NEWVIEW");
        bind(named->add_small(col, asset("view-manager"), QStringLiteral("View Manager")), "V");
    }
    RibbonPanel* mvp = ribbon_->add_panel(view, QStringLiteral("Model Viewports"), 45);
    mvp->set_representative_icon(asset("vports"));
    {
        auto* vp_menu = new QMenu(this);
        const auto vp_action = [&](const char* kind, const QString& label) {
            QAction* a = vp_menu->addAction(label);
            a->setObjectName(QStringLiteral("vports.%1").arg(QString::fromUtf8(kind)));
            connect(a, &QAction::triggered, this, [this, kind] { apply_vport_configuration(kind); });
        };
        vp_action("single", QStringLiteral("Single"));
        vp_action("2v", QStringLiteral("Two: Vertical"));
        vp_action("2h", QStringLiteral("Two: Horizontal"));
        vp_action("3r", QStringLiteral("Three: Right"));
        vp_action("3l", QStringLiteral("Three: Left"));
        vp_action("3a", QStringLiteral("Three: Above"));
        vp_action("3b", QStringLiteral("Three: Below"));
        vp_action("3v", QStringLiteral("Three: Vertical"));
        vp_action("3h", QStringLiteral("Three: Horizontal"));
        vp_action("4", QStringLiteral("Four: Equal"));
        QToolButton* vp_btn = mvp->add_dropdown(asset("vports"), QStringLiteral("Viewport\nConfiguration"), vp_menu,
                                                /*split=*/false, RibbonTier::Primary);
        vp_btn->setObjectName(QStringLiteral("ribbon.vports"));
        vp_btn->setToolTip(Text::tr("Split the model window into tiled viewports, each with its own "
                                          "view (VPORTS). Click a viewport to make it current."));
        QWidget* col = mvp->add_column();
        small(mvp, col, QStringLiteral("Named"), "VPORTS");
        bind(mvp->add_small(col, asset("vports-join"), QStringLiteral("Join")), "VPORTS");
    }
    RibbonPanel* palettes = ribbon_->add_panel(view, QStringLiteral("Palettes"), 40);
    palettes->set_representative_icon(asset("properties"));
    {
        QToolButton* pp = palettes->add_button(asset("properties"), QStringLiteral("Properties"));
        pp->setObjectName(QStringLiteral("ribbon.cmd.PR"));
        tag(pp, "PR");
        pp->setToolTip(Text::tr("<b>PROPERTIES (PR)</b><br>Show or hide the Properties palette."));
        connect(pp, &QToolButton::clicked, this, [this] {
            command_widget_->focus_input();
            processor_->start_command("PR");
        });
        QToolButton* lp = palettes->add_button(asset("layer-props"), QStringLiteral("Layer\nProperties"));
        lp->setObjectName(QStringLiteral("ribbon.layer_manager2"));
        tag(lp, "LA");
        lp->setToolTip(Text::tr("Open the Layer Properties manager."));
        connect(lp, &QToolButton::clicked, this, [this] { open_layer_dialog(); });
        QToolButton* tp = palettes->add_button(asset("tool-palettes"), QStringLiteral("Tool\nPalettes"), RibbonTier::Secondary);
        tp->setObjectName(QStringLiteral("ribbon.tool_palettes"));
        tag(tp, "TOOLPALETTES");
        tp->setToolTip(Text::tr("<b>TOOLPALETTES (Ctrl+3)</b><br>Show or hide the Tool Palettes."));
        connect(tp, &QToolButton::clicked, this,
                [this] { show_tool_palettes(tool_palettes_dock_ != nullptr && !tool_palettes_dock_->isVisible()); });
    }

    // --- Interface: the drawing tabs, the Model/layout tabs and the status bar, shown or not.
    RibbonPanel* iface = ribbon_->add_panel(view, QStringLiteral("Interface"), 35);
    iface->set_representative_icon(asset("file-tabs"));
    {
        const auto toggle = [&](QWidget* col, const QString& label, const char* icon, const char* name, const QString& tip,
                                std::function<QWidget*()> target) {
            QToolButton* b = iface->add_small(col, asset(icon), label);
            b->setObjectName(QString::fromLatin1(name));
            b->setCheckable(true);
            b->setChecked(true);
            b->setToolTip(tip);
            connect(b, &QToolButton::toggled, this, [target](bool on) {
                if (QWidget* w = target(); w != nullptr) {
                    w->setVisible(on);
                }
            });
        };
        QWidget* col = iface->add_column();
        toggle(col, QStringLiteral("File Tabs"), "file-tabs", "ribbon.file_tabs", Text::tr("Show or hide the drawing tabs."),
               [this]() -> QWidget* { return file_tabs_ != nullptr ? file_tabs_->parentWidget() : nullptr; });
        toggle(col, QStringLiteral("Layout Tabs"), "layout-tabs", "ribbon.layout_tabs", Text::tr("Show or hide the Model and layout tabs."),
               [this]() -> QWidget* { return layout_tabs_; });
        toggle(col, QStringLiteral("Status Bar"), "status-bar", "ribbon.status_bar", Text::tr("Show or hide the status bar."),
               [this]() -> QWidget* { return statusBar(); });
    }

    // ================================================================== Manage
    const int manage = ribbon_->add_tab(QStringLiteral("Manage"));
    RibbonPanel* cleanup = ribbon_->add_panel(manage, QStringLiteral("Cleanup"), 50);
    cleanup->set_representative_icon(asset("purge"));
    large(cleanup, QStringLiteral("Purge"), "PU");
    large(cleanup, QStringLiteral("Audit"), "AUDIT", "audit");
    RibbonPanel* customize = ribbon_->add_panel(manage, QStringLiteral("Customization"), 40);
    customize->set_representative_icon(asset("keyboard"));
    large(customize, QStringLiteral("User\nInterface"), "CUI");
    {
        QToolButton* tp = customize->add_button(asset("tool-palettes"), QStringLiteral("Tool\nPalettes"), RibbonTier::Secondary);
        tag(tp, "TOOLPALETTES");
        tp->setToolTip(Text::tr("<b>TOOLPALETTES (Ctrl+3)</b><br>Show or hide the Tool Palettes."));
        connect(tp, &QToolButton::clicked, this,
                [this] { show_tool_palettes(tool_palettes_dock_ != nullptr && !tool_palettes_dock_->isVisible()); });
    }
    {
        QWidget* col = customize->add_column();
        small(customize, col, QStringLiteral("Edit Aliases"), "ALIASEDIT");
    }
    RibbonPanel* applications = ribbon_->add_panel(manage, QStringLiteral("Applications"), 30);
    applications->set_representative_icon(asset("modules"));
    large(applications, QStringLiteral("Modules"), "MODULES");
    large(applications, QStringLiteral("Run\nScript"), "SCRIPT", "script");

    // ================================================================== Output
    const int output = ribbon_->add_tab(QStringLiteral("Output"));
    RibbonPanel* plot = ribbon_->add_panel(output, QStringLiteral("Plot"), 50);
    plot->set_representative_icon(asset("plot"));
    {
        QToolButton* p = plot->add_button(asset("plot"), QStringLiteral("Plot"));
        p->setObjectName(QStringLiteral("ribbon.plot"));
        tag(p, "PLOT"); // opens what PLOT opens
        p->setToolTip(Text::tr("<b>PLOT (Ctrl+P)</b><br>Plot or print the drawing to paper or PDF."));
        connect(p, &QToolButton::clicked, this, &MainWindow::open_plot_dialog);
        QWidget* col = plot->add_column();
        small(plot, col, QStringLiteral("Batch Plot"), "PUBLISH");
        small(plot, col, QStringLiteral("Preview"), "PREVIEW", "preview");
        small(plot, col, QStringLiteral("Page Setup Manager"), "PAGESETUP");
        QWidget* more = plot->add_column();
        small(plot, more, QStringLiteral("Smart Plot"), "SMARTPLOT");
        small(plot, more, QStringLiteral("Plotter Manager"), "PLOTTERMANAGER");
        small(plot, more, QStringLiteral("Plot Style Manager"), "STYLESMANAGER");
    }
    RibbonPanel* export_p = ribbon_->add_panel(output, QStringLiteral("Export to DWG/DXF/PDF"), 40);
    export_p->set_representative_icon(asset("export"));
    {
        auto* m = new QMenu(this);
        connect(m->addAction(ribbon_icon(QStringLiteral("assets/ribbon/file-dxf.svg")), QStringLiteral("DXF…")), &QAction::triggered,
                this, &MainWindow::file_export_dxf);
        connect(m->addAction(ribbon_icon(QStringLiteral("assets/ribbon/file-dwg.svg")), QStringLiteral("DWG…")), &QAction::triggered,
                this, &MainWindow::file_export_dwg);
        QAction* pdf = m->addAction(ribbon_icon(QStringLiteral("assets/ribbon/file-pdf.svg")), QStringLiteral("PDF…"));
        tag(pdf, "EXPORTPDF");
        connect(pdf, &QAction::triggered, this, [this] { processor_->start_command("EXPORTPDF"); });
        QAction* picture = m->addAction(ribbon_icon(QStringLiteral("assets/ribbon/image.svg")), Text::tr("Image…"));
        tag(picture, "PNGOUT");
        connect(picture, &QAction::triggered, this, [this] { processor_->start_command("PNGOUT"); });
        QAction* svg = m->addAction(ribbon_icon(QStringLiteral("assets/ribbon/file-svg.svg")), QStringLiteral("SVG…"));
        tag(svg, "SVGOUT");
        connect(svg, &QAction::triggered, this, [this] { processor_->start_command("SVGOUT"); });
        QToolButton* b = export_p->add_dropdown(asset("export"), QStringLiteral("Export"), m, /*split=*/false, RibbonTier::Primary);
        b->setObjectName(QStringLiteral("ribbon.export"));
        b->setToolTip(Text::tr("Export the drawing to a DXF, DWG or PDF file, an image or SVG."));
        QWidget* col = export_p->add_column();
        small(export_p, col, QStringLiteral("eTransmit"), "ETRANSMIT");
        QToolButton* setup = export_p->add_small(col, asset("dwg-setup"), QStringLiteral("DWG Setup"));
        setup->setObjectName(QStringLiteral("ribbon.dwg_setup"));
        setup->setToolTip(Text::tr("Configure or download the external DWG converter."));
        connect(setup, &QToolButton::clicked, this, &MainWindow::configure_dwg_converter);
    }

    // ================================================================== the modules' own
    // Their panels go to the tab they name: one of these, or one of their own.
    {
        std::map<QString, int> pages{{QStringLiteral("Home"), home},       {QStringLiteral("Insert"), insert},
                                     {QStringLiteral("Annotate"), annotate}, {QStringLiteral("Parametric"), parametric},
                                     {QStringLiteral("View"), view},       {QStringLiteral("Manage"), manage},
                                     {QStringLiteral("Output"), output}};
        // A large button's words on two lines, broken where they come out most even.
        const auto two_lines = [](QString label) {
            const qsizetype middle = label.size() / 2;
            qsizetype best = -1;
            for (qsizetype i = label.indexOf(QLatin1Char(' ')); i >= 0; i = label.indexOf(QLatin1Char(' '), i + 1)) {
                best = best < 0 || std::abs(i - middle) < std::abs(best - middle) ? i : best;
            }
            if (label.size() > 8 && best >= 0) {
                label[best] = QLatin1Char('\n');
            }
            return label;
        };
        // modules_ keeps the names the entries and buttons start.
        const auto fill_menu = [&](const auto& again, QMenu* menu, const std::vector<modules::ModuleMenuItem>& items) -> void {
            for (const modules::ModuleMenuItem& i : items) {
                const QString text = QString::fromStdString(i.label);
                if (!i.menu.empty()) {
                    again(again, menu->addMenu(text), i.menu);
                } else {
                    menu->addAction(i.answers.empty() ? action(i.command.c_str(), text, "script") : macro(text, i.command.c_str(), i.answers));
                }
            }
        };
        const auto add_module_buttons = [&](RibbonPanel* panel, const modules::ModulePanel& p) {
            QWidget* column = nullptr; // the one being filled, up to three small buttons
            int in_column = 0;
            bool behind = false;
            for (const bool more : {false, true}) {
                for (const modules::ModuleButton& b : p.buttons) {
                    if (b.more != more) {
                        continue;
                    }
                    if (more != behind) {
                        column = nullptr;
                        behind = more;
                    }
                    const char* name = b.command.c_str();
                    QMenu* menu = nullptr;
                    if (!b.menu.empty()) {
                        menu = new QMenu(this);
                        fill_menu(fill_menu, menu, b.menu);
                    }
                    const QString label = QString::fromStdString(b.label);
                    if (b.small) {
                        if (column == nullptr || in_column == 3) {
                            column = more ? panel->add_column_to(panel->expander()) : panel->add_column();
                            in_column = 0;
                        }
                        ++in_column;
                        menu != nullptr ? small_split(panel, column, label, name, menu, "script")
                                        : small(panel, column, label, name, "script");
                    } else {
                        column = nullptr;
                        const QIcon icon = icon_of(name, "script");
                        QWidget* host = more ? panel->expander() : nullptr;
                        if (host == nullptr) {
                            menu != nullptr ? large_split(panel, two_lines(label), name, menu, "script")
                                            : large(panel, two_lines(label), name, "script");
                        } else {
                            bind(menu != nullptr ? panel->add_dropdown_to(host, icon, two_lines(label), menu, /*split=*/true)
                                                 : panel->add_button_to(host, icon, two_lines(label)),
                                 name);
                        }
                    }
                }
            }
        };
        for (const modules::ModuleInfo& m : modules_) {
            for (const modules::ModulePanel& p : m.panels) {
                const QString tab = QString::fromStdString(p.tab);
                auto page = pages.find(tab);
                if (page == pages.end()) {
                    page = pages.emplace(tab, ribbon_->add_tab(tab)).first;
                }
                RibbonPanel* panel = ribbon_->add_panel(page->second, QString::fromStdString(p.title), 20);
                panel->setProperty("musacadModule", QString::fromStdString(m.id));
                panel->set_representative_icon(icon_of(p.buttons.front().command.c_str(), "script"));
                add_module_buttons(panel, p);
            }
        }
    }

    // Contextual tabs (hatch / text / block editor), shown reactively by the selection poll.
    build_contextual_tabs();

    // ------------------------------------------------------------------ restart
    // Shown while something waits for the next start; a click saves, closes and starts again.
    language_at_start_ = chosen_language();
    restart_pill_ = new QPushButton(ribbon_icon(QStringLiteral("assets/ribbon/restart.svg")), Text::tr("Restart to Apply"), this);
    restart_pill_->setObjectName(QStringLiteral("RestartPill"));
    restart_pill_->setIconSize(QSize(14, 14));
    restart_pill_->setCursor(Qt::PointingHandCursor);
    restart_pill_->setFocusPolicy(Qt::TabFocus);
    restart_pill_->setVisible(false);
    connect(restart_pill_, &QPushButton::clicked, this, &MainWindow::restart_program);
    ribbon_->add_strip_widget(restart_pill_);

    // ------------------------------------------------------------------ command search
    // AutoCAD's InfoCenter field at the right of the strip: a few letters of a command's
    // name or of what it does list the matches; Enter or a pick runs it.
    {
        auto* search = new QLineEdit;
        search->setObjectName(QStringLiteral("CommandSearch"));
        search->setPlaceholderText(Text::tr("Search commands"));
        search->setClearButtonEnabled(true);
        search->setMinimumWidth(180);
        search->setMaximumWidth(280);
        search->setToolTip(Text::tr("Type part of a command's name or of what it does; Enter runs it."));
        QStringList entries;
        std::set<std::string> seen;
        for (const command::CommandSuggestion& s : processor_->registry().suggest("")) {
            if (seen.insert(s.name).second) {
                entries << QString::fromStdString(s.name + " - ") + shown(s.description);
            }
        }
        entries.sort();
        auto* completer = new QCompleter(entries, search);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setFilterMode(Qt::MatchContains);
        completer->setMaxVisibleItems(12);
        search->setCompleter(completer);
        // Enter reaches both the list and the field, so the first of the two calls starts it, and only
        // after both: the command may open a window that stays.
        const auto run = [this, search, waiting = std::make_shared<bool>(false)](const QString& text) {
            const std::string name = text.section(QStringLiteral(" - "), 0, 0).trimmed().toStdString();
            if (*waiting || name.empty() || !processor_->registry().contains(name)) {
                return;
            }
            *waiting = true;
            QTimer::singleShot(0, search, [this, search, waiting, name] {
                *waiting = false;
                search->clear(); // the completer has written it by now
                command_widget_->focus_input();
                processor_->start_command(name);
            });
        };
        connect(completer, qOverload<const QString&>(&QCompleter::activated), this, run);
        connect(search, &QLineEdit::returnPressed, this, [search, run] { run(search->text()); });
        ribbon_->add_strip_widget(search);
    }

    // A quiet update indicator next to command search; details open only on request.
    update_button_ = new QToolButton(this);
    update_button_->setObjectName(QStringLiteral("UpdateIndicator"));
    update_button_->setAutoRaise(true);
    update_button_->setFocusPolicy(Qt::StrongFocus);
    update_button_->setIcon(QIcon(QStringLiteral(":/ribbon/update.svg")));
    update_button_->setIconSize(QSize(18, 18));
    update_button_->setFixedSize(28, 28);
    update_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    update_button_->setCursor(Qt::PointingHandCursor);
    update_button_->setVisible(false);
    connect(update_button_, &QToolButton::clicked, this, [this] {
        show_update_dialog(
            this, pending_update_, UpdateChecker::detect_channel(),
            [this] {
                QSettings().setValue(QStringLiteral("updates/skipped"), pending_update_.latest);
                update_button_->setVisible(false);
            },
            [this] { return save_all_before_quit(); }); // before an in-place update replaces the program
    });
    ribbon_->add_strip_widget(update_button_);

    setMenuWidget(ribbon_);
}

// The Properties panel's colour / linetype / lineweight controls: with a selection they
// edit it (the palette's write path); with none they set what new objects get (the
// current entity properties, AutoCAD's CECOLOR / CELTYPE / CELWEIGHT).
void MainWindow::apply_property_combo(core::PropertyId id, int index) {
    using core::PropertyValue;
    const int sel = viewport_ != nullptr ? viewport_->selection_count() : 0;
    core::EntityProps cur = viewport_ != nullptr ? viewport_->current_props() : core::EntityProps{};
    PropertyValue v;
    if (id == core::PropertyId::Color) {
        if (index == 0) {
            v.flag = true;
            cur.set_color_by_layer(true);
        } else if (index == color_combo_->count() - 1) {
            const QColor picked = QColorDialog::getColor(QColor(cur.color.r, cur.color.g, cur.color.b), this,
                                                         Text::tr("Select Colour"));
            if (!picked.isValid()) {
                refresh_property_combos(true);
                return;
            }
            v.flag = false;
            v.color = {static_cast<std::uint8_t>(picked.red()), static_cast<std::uint8_t>(picked.green()),
                       static_cast<std::uint8_t>(picked.blue())};
            cur.set_color_by_layer(false);
            cur.color = v.color;
        } else {
            v.flag = false;
            v.color = kColors[index - 1].rgb;
            cur.set_color_by_layer(false);
            cur.color = v.color;
        }
    } else if (id == core::PropertyId::Linetype) {
        v.flag = index == 0;
        v.choice = index == 0 ? 0 : index - 1;
        cur.set_linetype_by_layer(index == 0);
        if (index > 0) {
            cur.linetype = static_cast<core::Linetype>(index - 1);
        }
    } else {
        v.flag = index == 0;
        v.num = index == 0 ? 0.0 : lineweight_combo_->itemData(index).toDouble();
        cur.set_lineweight_by_layer(index == 0);
        if (index > 0) {
            cur.lineweight = static_cast<std::uint8_t>(lineweight_combo_->itemData(index).toInt());
        }
    }
    if (sel > 0) {
        engine_->submit(core::SetPropertyCommand{id, v, processor_->begin_group()});
    } else {
        engine_->submit(core::SetCurrentPropsCommand{cur});
    }
}

// Mirror the selection's (or the current) properties into the three controls; called from
// the selection poll. `force` repaints even when nothing changed (after a cancelled pick).
void MainWindow::refresh_property_combos(bool force) {
    if (color_combo_ == nullptr || viewport_ == nullptr) {
        return;
    }
    // The linetypes the drawing has loaded, after the built-in ones (an item's place is the
    // linetype's value plus one, ByLayer first).
    {
        QStringList names{QStringLiteral("ByLayer"), QStringLiteral("Continuous"), QStringLiteral("Dashed"),
                          QStringLiteral("Center"), QStringLiteral("Hidden")};
        for (const core::LinetypeDef& d : viewport_->linetypes()) {
            names << QString::fromStdString(d.name);
        }
        bool same = linetype_combo_->count() == names.size();
        for (int i = 0; same && i < names.size(); ++i) {
            same = linetype_combo_->itemText(i) == names[i];
        }
        if (!same) {
            const QSignalBlocker block(linetype_combo_);
            linetype_combo_->clear();
            linetype_combo_->addItems(names);
            force = true;
        }
    }
    const int sel = viewport_->selection_count();
    const core::EntityProps cur = viewport_->current_props();
    // What each control should show: -1 = varies across the selection.
    int color_idx = 0;
    int lt_idx = 0;
    int lw_idx = 0;
    const auto index_of_color = [&](core::Rgb c) {
        for (int i = 0; i < static_cast<int>(std::size(kColors)); ++i) {
            if (kColors[i].rgb == c) {
                return i + 1;
            }
        }
        return color_combo_->count() - 1; // a custom colour shows as "Select Colour…"
    };
    const auto index_of_lw = [&](int hundredths) {
        for (int i = 1; i < lineweight_combo_->count(); ++i) {
            if (lineweight_combo_->itemData(i).toInt() == hundredths) {
                return i;
            }
        }
        return 0;
    };
    if (sel > 0 && properties_panel_ != nullptr && properties_panel_->has_field(core::PropertyId::Color)) {
        const auto field = [&](core::PropertyId id, int& out, auto from_value) {
            if (!properties_panel_->has_field(id) || properties_panel_->field_varies(id)) {
                out = -1;
                return;
            }
            const core::PropertyValue v = properties_panel_->field_value(id);
            out = v.flag ? 0 : from_value(v);
        };
        field(core::PropertyId::Color, color_idx, [&](const core::PropertyValue& v) { return index_of_color(v.color); });
        field(core::PropertyId::Linetype, lt_idx, [&](const core::PropertyValue& v) { return v.choice + 1; });
        field(core::PropertyId::Lineweight, lw_idx, [&](const core::PropertyValue& v) { return index_of_lw(static_cast<int>(v.num)); });
    } else {
        color_idx = cur.color_by_layer() ? 0 : index_of_color(cur.color);
        lt_idx = cur.linetype_by_layer() ? 0 : static_cast<int>(cur.linetype) + 1;
        lw_idx = cur.lineweight_by_layer() ? 0 : index_of_lw(cur.lineweight);
    }
    const auto show = [&](QComboBox* box, int idx) {
        if (box->currentIndex() != idx || force) {
            const QSignalBlocker block(box);
            box->setCurrentIndex(idx);
        }
    };
    show(color_combo_, color_idx);
    show(linetype_combo_, lt_idx);
    show(lineweight_combo_, lw_idx);
}

} // namespace musacad::ui
