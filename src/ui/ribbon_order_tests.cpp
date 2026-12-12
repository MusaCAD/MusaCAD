// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/main_window.hpp"
#include "musacad/ui/ribbon_bar.hpp"
#include "musacad/command/command_processor.hpp"
#include <QIcon>
#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSettings>
#include <QThread>
#include <QVBoxLayout>
#include <cstdio>

namespace musacad::ui {

bool MainWindow::selftest_ribbon_order() {
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] ribbon order %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const auto pump = [](int ms = 40) {
        QElapsedTimer elapsed;
        elapsed.start();
        while (elapsed.elapsed() < ms) {
            QCoreApplication::processEvents();
            QThread::msleep(2);
        }
    };
    QSettings settings;
    const QStringList keys{QStringLiteral("ribbon/hidden_tabs"), QStringLiteral("ribbon/hidden_panels"),
                           QStringLiteral("ribbon/tab_order"), QStringLiteral("ribbon/panel_order")};
    QVariantMap saved;
    for (const auto& key : keys) {
        if (settings.contains(key)) saved.insert(key, settings.value(key));
        settings.remove(key);
    }
    QWidget fixture(this, Qt::Tool);
    fixture.setWindowTitle(QStringLiteral("Ribbon layout"));
    fixture.resize(900, 240);
    auto* layout = new QVBoxLayout(&fixture);
    auto* ribbon = new RibbonBar(&fixture);
    layout->addWidget(ribbon);
    const int page = ribbon->add_tab(QStringLiteral("Tools"));
    auto* first = ribbon->add_panel(page, QStringLiteral("First"));
    auto* middle = ribbon->add_panel(page, QStringLiteral("Middle"));
    auto* last = ribbon->add_panel(page, QStringLiteral("Last"));
    for (auto* panel : {first, middle, last}) panel->add_button(QIcon(), QStringLiteral("Tool"));
    auto* slideout = first->expander(); // exercise a title button as well as plain title labels
    ribbon->set_persist(true);
    fixture.show();
    fixture.activateWindow();
    pump(100);
    const auto order = [&] { return ribbon->structure().front().panels; };
    const auto send = [](QWidget* title, QEvent::Type type, QPoint global, Qt::MouseButton button, Qt::MouseButtons held) {
        QMouseEvent event(type, QPointF(title->mapFromGlobal(global)), QPointF(global), button, held, Qt::NoModifier);
        QApplication::sendEvent(title, &event);
    };
    const auto begin = [&](RibbonPanel* panel, QPoint to) {
        auto* title = panel->title_widget();
        const QPoint from = title->mapToGlobal(title->rect().center());
        send(title, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        send(title, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    };
    const auto finish = [&](RibbonPanel* panel, QPoint to) {
        send(panel->title_widget(), QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        pump();
    };
    QPoint end = last->mapToGlobal(QPoint(last->width() - 1, last->height() / 2));
    begin(first, end);
    auto* marker = ribbon->findChild<QFrame*>(QStringLiteral("RibbonPanelDropMarker"));
    check(marker && marker->isVisible() && !ribbon->is_floating(first), "a horizontal drag shows an insertion mark");
    if (qEnvironmentVariableIsSet("MUSACAD_RIBBON_ORDER_SHOT")) {
        fixture.grab().save(qEnvironmentVariable("MUSACAD_RIBBON_ORDER_SHOT"));
    }
    finish(first, end);
    const std::vector<RibbonPanel*> moved{middle, last, first};
    check(order() == moved && marker && !marker->isVisible() && !slideout->isVisible(),
          "dropping a panel changes its order without opening its slide-out");
    const auto stored = settings.value(QStringLiteral("ribbon/panel_order")).toMap();
    check(stored.value(QStringLiteral("Tools")).toStringList() ==
              QStringList{QStringLiteral("Middle"), QStringLiteral("Last"), QStringLiteral("First")}, "panel order is saved");
    const QPoint front = middle->mapToGlobal(QPoint(1, middle->height() / 2));
    processor_->start_command("LINE");
    begin(first, front);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(first->title_widget(), &escape);
    finish(first, front);
    check(order() == moved && !marker->isVisible() && processor_->has_active_command(),
          "Escape cancels the drag without cancelling the drawing command");
    processor_->cancel();
    const QPoint outside = ribbon->mapToGlobal(QPoint(60, ribbon->height() + 80));
    begin(middle, outside);
    check(!ribbon->is_floating(middle), "an outside drag waits for release");
    finish(middle, outside);
    check(ribbon->is_floating(middle), "dropping outside floats the panel");
    ribbon->float_panel(last, outside + QPoint(100, 0));
    ribbon->dock_panel(middle);
    ribbon->dock_panel(last);
    pump();
    check(order() == moved, "multiple floating panels return to their ordered positions");
    last->hide();
    begin(first, front);
    finish(first, front);
    check(order() == std::vector<RibbonPanel*>{first, middle, last} && last->isHidden(), "reordering keeps hidden panels");
    settings.setValue(QStringLiteral("ribbon/panel_order"), QVariantMap{{QStringLiteral("Tools"),
        QStringList{QStringLiteral("Unknown"), QStringLiteral("Last"), QStringLiteral("Last"), QStringLiteral("First")}}});
    ribbon->restore_shown();
    check(order() == std::vector<RibbonPanel*>{last, first, middle} && last->isHidden(), "restore ignores unknown and duplicate names");
    auto* extra = ribbon->add_panel(page, QStringLiteral("New panel"));
    extra->add_button(QIcon(), QStringLiteral("Tool"));
    ribbon->restore_shown();
    check(order() == std::vector<RibbonPanel*>{last, first, middle, extra}, "new panels remain available after restore");
    fixture.hide();
    for (const auto& key : keys) {
        if (saved.contains(key)) settings.setValue(key, saved.value(key));
        else settings.remove(key);
    }
    settings.sync();
    return all;
}

} // namespace musacad::ui
