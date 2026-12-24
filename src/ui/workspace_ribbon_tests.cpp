// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/main_window.hpp"
#include "musacad/ui/ribbon_bar.hpp"
#include "musacad/ui/translate.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QScreen>
#include <QPointer>
#include <QSettings>
#include <QStackedWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <QThread>
#include <QVBoxLayout>
#include <cstdio>

namespace musacad::ui {

bool MainWindow::selftest_workspace_ribbon() {
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] workspace ribbon %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const auto pump = [] {
        QElapsedTimer elapsed;
        elapsed.start();
        while (elapsed.elapsed() < 60) {
            QCoreApplication::processEvents();
            QThread::msleep(2);
        }
    };
    const auto original = capture_workspace();
    const auto workspaces = saved_workspaces_;
    const auto current = current_workspace_;
    const bool harness = workspace_harness_;
    workspace_harness_ = true;
    const auto defaults = default_workspace_.value(QStringLiteral("ribbon_layout")).toMap();
    check(!defaults.isEmpty() && defaults.value(QStringLiteral("hidden_panels")).toStringList().isEmpty(),
          "the built-in workspace starts with the default ribbon");

    QWidget fixture(this, Qt::Tool);
    fixture.resize(900, 260);
    auto* row = new QVBoxLayout(&fixture);
    auto* ribbon = new RibbonBar(&fixture);
    row->addWidget(ribbon);
    const int tools = ribbon->add_tab(QStringLiteral("Tools"));
    const int view = ribbon->add_tab(QStringLiteral("View"));
    auto* first = ribbon->add_panel(tools, QStringLiteral("First"));
    auto* hidden = ribbon->add_panel(tools, QStringLiteral("Hidden"));
    auto* last = ribbon->add_panel(tools, QStringLiteral("Last"));
    ribbon->add_panel(view, QStringLiteral("Views"));
    for (auto* panel : {first, hidden, last}) panel->add_button(QIcon(), QStringLiteral("Tool"));
    const auto initial = ribbon->layout_state();
    fixture.show();
    pump();
    auto custom = initial;
    custom.insert(QStringLiteral("tab_order"), QStringList{QStringLiteral("View"), QStringLiteral("Tools")});
    custom.insert(QStringLiteral("hidden_tabs"), QStringList{QStringLiteral("View")});
    custom.insert(QStringLiteral("hidden_panels"), QStringList{QStringLiteral("Tools/Hidden")});
    custom.insert(QStringLiteral("panel_order"), QVariantMap{{QStringLiteral("Tools"),
        QStringList{QStringLiteral("Last"), QStringLiteral("Hidden"), QStringLiteral("First")}}});
    custom.insert(QStringLiteral("mode"), 2); // panel titles
    custom.insert(QStringLiteral("floating"), QVariantList{
        QVariantMap{{QStringLiteral("tab"), QStringLiteral("Tools")}, {QStringLiteral("panel"), QStringLiteral("First")},
                    {QStringLiteral("position"), QPoint(180, 180)}},
        QVariantMap{{QStringLiteral("tab"), QStringLiteral("Tools")}, {QStringLiteral("panel"), QStringLiteral("Last")},
                    {QStringLiteral("position"), QPoint(500, 180)}}});
    ribbon->restore_layout(custom);
    pump();
    auto* tabs = ribbon->findChild<QTabBar*>(QStringLiteral("RibbonTabs"));
    auto* pages = ribbon->findChild<QStackedWidget*>(QStringLiteral("RibbonPages"));
    check(tabs->tabText(0) == shown("View") && !tabs->isTabVisible(0) && hidden->isHidden(),
          "tab order and visibility are restored");
    check(tabs->currentIndex() == 1 && pages->currentIndex() == tools, "the selected tab matches its page after reordering");
    check(ribbon->is_floating(first) && ribbon->is_floating(last) && first->window()->isVisible(),
          "multiple floating panels are restored");
    check(ribbon->layout_state().value(QStringLiteral("mode")).toInt() == 2, "panel-title display mode is restored");
    const auto saved = ribbon->layout_state();
    QTemporaryDir directory;
    {
        QSettings file(directory.filePath(QStringLiteral("workspace.ini")), QSettings::IniFormat);
        file.setValue(QStringLiteral("workspace"), saved);
        file.sync();
        check(file.status() == QSettings::NoError, "layout settings are written");
    }
    ribbon->restore_layout(initial);
    pump();
    check(!ribbon->is_floating(first) && !ribbon->is_floating(last) && !hidden->isHidden() &&
          ribbon->structure().front().panels == std::vector<RibbonPanel*>{first, hidden, last},
          "restoring defaults docks panels in their default order");
    {
        QSettings file(directory.filePath(QStringLiteral("workspace.ini")), QSettings::IniFormat);
        ribbon->restore_layout(file.value(QStringLiteral("workspace")).toMap());
    }
    pump();
    check(ribbon->is_floating(first) && ribbon->is_floating(last) && hidden->isHidden() && !tabs->isTabVisible(0),
          "saved settings restore floating and hidden panels after reopening");
    ribbon->dock_panel(first);
    ribbon->dock_panel(last);
    check(ribbon->structure().at(1).panels == std::vector<RibbonPanel*>{last, hidden, first},
          "floating panels return to their saved order");
    auto invalid = custom;
    invalid.insert(QStringLiteral("hidden_tabs"), QStringList{QStringLiteral("Tools"), QStringLiteral("View")});
    auto floating = custom.value(QStringLiteral("floating")).toList();
    auto offscreen = floating.front().toMap();
    offscreen.insert(QStringLiteral("position"), QPoint(-100000, -100000));
    floating[0] = offscreen;
    floating << offscreen << QVariantMap{{QStringLiteral("tab"), QStringLiteral("Unknown")}};
    invalid.insert(QStringLiteral("floating"), floating);
    ribbon->restore_layout(invalid);
    pump();
    check(tabs->isTabVisible(0) || tabs->isTabVisible(1), "at least one fixed tab remains available");
    check(ribbon->layout_state().value(QStringLiteral("floating")).toList().size() == 2,
          "unknown and duplicate floating panels are ignored");
    if (QGuiApplication::platformName() != QStringLiteral("wayland")) {
        check(first->window()->screen()->availableGeometry().contains(first->window()->pos()),
              "off-screen floating panels return to the current screen");
    }
    const int contextual = ribbon->add_contextual_tab(QStringLiteral("Selection"), Qt::green,
                                                     [](const RibbonSel& sel) { return sel.count != 0; });
    ribbon->add_panel(contextual, QStringLiteral("Selected"));
    RibbonSel selection;
    selection.count = 1;
    ribbon->update_contextual(selection);
    ribbon->restore_layout(initial);
    check(pages->currentIndex() == contextual, "a selection-driven tab stays active when the workspace changes");
    ribbon->update_contextual({});
    check(pages->currentIndex() == tools, "leaving a contextual tab returns to the saved fixed tab");
    fixture.hide();

    QPointer<RibbonPanel> floating_on_close;
    {
        QWidget close_fixture(this, Qt::Tool);
        auto* close_row = new QVBoxLayout(&close_fixture);
        auto* close_ribbon = new RibbonBar(&close_fixture);
        close_row->addWidget(close_ribbon);
        auto* panel = close_ribbon->add_panel(close_ribbon->add_tab(QStringLiteral("Tools")), QStringLiteral("Draw"));
        panel->expander();
        floating_on_close = panel;
        close_fixture.show();
        pump();
        close_ribbon->float_panel(panel, QPoint(180, 180));
        pump();
    }
    check(floating_on_close.isNull(), "closing a window safely destroys a floating panel with a slide-out");

    const QString a = QStringLiteral("Ribbon test A");
    const QString b = QStringLiteral("Ribbon test B");
    ribbon_->restore_layout(defaults);
    check(workspace_op("saveas", a, {}), "the first named workspace is saved");
    auto changed = defaults;
    auto order = changed.value(QStringLiteral("tab_order")).toStringList();
    if (order.size() > 1) order.swapItemsAt(0, 1);
    changed.insert(QStringLiteral("tab_order"), order);
    changed.insert(QStringLiteral("hidden_tabs"), QStringList{order.back()});
    changed.insert(QStringLiteral("mode"), 3); // panel buttons
    ribbon_->restore_layout(changed);
    const auto expected = ribbon_->layout_state();
    check(workspace_op("saveas", b, {}) && workspace_op("current", a, {}) && ribbon_->layout_state() == defaults,
          "switching workspaces restores the first layout");
    check(workspace_op("current", b, {}) && ribbon_->layout_state() == expected,
          "switching back restores the second layout and display mode");
    auto legacy = capture_workspace();
    legacy.remove(QStringLiteral("ribbon_layout"));
    legacy.insert(QStringLiteral("ribbon_minimized"), false);
    apply_workspace(legacy);
    check(ribbon_->layout_state().value(QStringLiteral("tab_order")) == expected.value(QStringLiteral("tab_order")),
          "older workspaces preserve the current ribbon arrangement");
    check(workspace_op("current", QStringLiteral("Drafting & Annotation"), {}) && ribbon_->layout_state() == defaults,
          "the built-in workspace restores the original ribbon");
    saved_workspaces_ = workspaces;
    current_workspace_ = current;
    apply_workspace(original);
    workspace_harness_ = harness;
    return all;
}

} // namespace musacad::ui
