// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/main_window.hpp"
#include "musacad/command/command_processor.hpp"
#include "musacad/ui/command_icons.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/ui/ribbon_bar.hpp"
#include <QAction>
#include <QApplication>
#include <QLayout>
#include <QTimer>
#include <cstdio>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSettings>
#include <QToolButton>
#include <QToolBar>
#include <QElapsedTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace musacad::ui {

void MainWindow::save_qat_settings() const {
    if (!qat_persist_ || qat_menu_ == nullptr) return;
    QStringList shown;
    for (QAction* action : qat_menu_->actions()) {
        if (action->isCheckable() && action->isChecked() && action->data().toString() != QStringLiteral("below")) {
            shown << action->text();
        }
    }
    QSettings settings;
    settings.setValue(QStringLiteral("qat/commands"), qat_commands_);
    settings.setValue(QStringLiteral("qat/shown"), shown);
}

void MainWindow::set_qat_commands(const QStringList& commands) {
    if (qat_menu_ == nullptr) return;
    QStringList normalized;
    for (const QString& command : commands) {
        const auto* info = processor_->registry().find("." + command.toStdString());
        if (info == nullptr || !processor_->registry().contains("." + info->name)) continue;
        const QString name = QString::fromStdString(info->name);
        if (!normalized.contains(name)) normalized << name;
    }
    if (normalized == qat_commands_) return;
    QStringList hidden;
    for (QAction* action : qat_menu_->actions()) {
        if (action->property("qatCommand").isValid()) {
            if (!action->isChecked()) hidden << action->text();
            delete action;
        }
    }
    ribbon_->clear_qat_commands();
    qat_command_buttons_.clear();
    qat_commands_ = normalized;
    for (const QString& name : qat_commands_) {
        const auto* info = processor_->registry().find("." + name.toStdString());
        auto* command = new QAction(ribbon_icon(QString::fromStdString(info->icon)), name, ribbon_);
        command->setToolTip(QStringLiteral("%1\n%2").arg(name, QString::fromStdString(info->description)));
        auto* button = ribbon_->add_qat_command(command);
        button->setObjectName(QStringLiteral("QatCommand_%1").arg(name));
        connect(command, &QAction::triggered, this, [this, name] {
            command_widget_->focus_input();
            processor_->start_command("." + name.toStdString());
        });
        auto* tick = new QAction(name, qat_menu_);
        tick->setProperty("qatCommand", name);
        tick->setCheckable(true);
        tick->setChecked(!hidden.contains(name));
        command->setVisible(tick->isChecked());
        connect(tick, &QAction::toggled, this, [this, command](bool on) {
            command->setVisible(on);
            save_qat_settings();
        });
        qat_menu_->insertAction(qat_more_commands_, tick);
        qat_command_buttons_.push_back(button);
    }
    save_qat_settings();
}

void MainWindow::restore_qat_commands() {
    QSettings settings;
    const auto commands = settings.value(QStringLiteral("qat/commands")).toStringList();
    const auto shown = settings.value(QStringLiteral("qat/shown")).toStringList();
    const bool has_shown = settings.contains(QStringLiteral("qat/shown"));
    const bool persist = qat_persist_;
    qat_persist_ = false;
    set_qat_commands(commands);
    if (has_shown) {
        for (QAction* action : qat_menu_->actions()) {
            if (action->property("qatCommand").isValid()) action->setChecked(shown.contains(action->text()));
        }
    }
    qat_persist_ = persist;
}

void MainWindow::open_qat_customization() {
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("QatCommandsDialog"));
    dialog.setWindowTitle(QStringLiteral("Customize Quick Access Toolbar"));
    dialog.resize(560, 540);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QStringLiteral("Choose additional commands for the Quick Access Toolbar."), &dialog));
    auto* search = new QLineEdit(&dialog);
    search->setObjectName(QStringLiteral("QatCommandSearch"));
    search->setAccessibleName(QStringLiteral("Search commands"));
    search->setPlaceholderText(QStringLiteral("Search commands"));
    search->setClearButtonEnabled(true);
    layout->addWidget(search);
    auto* list = new QListWidget(&dialog);
    list->setObjectName(QStringLiteral("QatCommandList"));
    list->setAccessibleName(QStringLiteral("Additional commands"));
    layout->addWidget(list);
    auto commands = processor_->registry().commands();
    std::sort(commands.begin(), commands.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    for (const auto& command : commands) {
        const QString name = QString::fromStdString(command.name);
        const auto* info = processor_->registry().find("." + command.name);
        if (info == nullptr) continue;
        auto* item = new QListWidgetItem(ribbon_icon(QString::fromStdString(info->icon)), name, list);
        item->setData(Qt::UserRole, name);
        item->setToolTip(QString::fromStdString(command.description));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(qat_commands_.contains(name) ? Qt::Checked : Qt::Unchecked);
    }
    auto* count = new QLabel(&dialog);
    const auto update_count = [list, count] {
        int checked = 0;
        for (int i = 0; i < list->count(); ++i) checked += list->item(i)->checkState() == Qt::Checked;
        count->setText(QStringLiteral("%1 commands selected").arg(checked));
    };
    connect(list, &QListWidget::itemChanged, &dialog, update_count);
    update_count();
    layout->addWidget(count);
    connect(search, &QLineEdit::textChanged, &dialog, [list](const QString& text) {
        for (int i = 0; i < list->count(); ++i) {
            auto* item = list->item(i);
            item->setHidden(!item->text().contains(text, Qt::CaseInsensitive) &&
                            !item->toolTip().contains(text, Qt::CaseInsensitive));
        }
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    search->setFocus();
    if (dialog.exec() != QDialog::Accepted) return;
    // Keep the existing order and append newly selected commands.
    QStringList selected;
    for (int i = 0; i < list->count(); ++i) {
        auto* item = list->item(i);
        if (item->checkState() == Qt::Checked) selected << item->data(Qt::UserRole).toString();
    }
    QStringList ordered;
    for (const auto& name : qat_commands_) if (selected.contains(name)) ordered << name;
    for (const auto& name : selected) if (!ordered.contains(name)) ordered << name;
    set_qat_commands(ordered);
}

bool MainWindow::selftest_qat() {
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] qat %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const auto workspace = capture_workspace();
    const bool persist = qat_persist_;
    QSettings settings;
    const bool had_commands = settings.contains(QStringLiteral("qat/commands"));
    const bool had_shown = settings.contains(QStringLiteral("qat/shown"));
    const auto saved_commands = settings.value(QStringLiteral("qat/commands"));
    const auto saved_shown = settings.value(QStringLiteral("qat/shown"));
    qat_persist_ = true;
    set_qat_commands({QStringLiteral("LINE"), QStringLiteral("CIRCLE"), QStringLiteral("LINE"), QStringLiteral("unknown-command")});
    const QStringList expected{QStringLiteral("LINE"), QStringLiteral("CIRCLE")};
    check(qat_commands_ == expected && qat_command_buttons_.size() == 2, "commands are validated and duplicates are ignored");
    settings.sync();
    check(settings.value(QStringLiteral("qat/commands")).toStringList() == expected, "additional commands are saved");
    auto* line = ribbon_->findChild<QToolButton*>(QStringLiteral("QatCommand_LINE"));
    auto* menu = ribbon_->findChild<QToolButton*>(QStringLiteral("QatCustomize"));
    auto* toolbar = ribbon_->findChild<QToolBar*>(QStringLiteral("QatCommands"));
    check(line && menu && toolbar && toolbar->parentWidget() == menu->parentWidget() &&
              toolbar->parentWidget()->layout()->indexOf(toolbar) < menu->parentWidget()->layout()->indexOf(menu),
          "added buttons stay before the toolbar drop-down");
    if (line) line->click();
    check(processor_->has_active_command() && processor_->current_prompt().find("first point") != std::string::npos,
          "a toolbar button starts its command");
    processor_->cancel();
    const auto circle_tick = [this]() -> QAction* {
        for (QAction* action : qat_menu_->actions()) {
            if (action->property("qatCommand").toString() == QLatin1String("CIRCLE")) return action;
        }
        return nullptr;
    };
    if (auto* tick = circle_tick()) tick->setChecked(false);
    const auto custom_workspace = capture_workspace();
    set_qat_commands({QStringLiteral("OFFSET")});
    apply_workspace(custom_workspace);
    check(qat_commands_ == expected && circle_tick() && !circle_tick()->isChecked(), "workspaces restore commands and visibility");
    save_qat_settings();
    settings.sync();
    qat_persist_ = false;
    set_qat_commands({});
    restore_qat_commands();
    check(qat_commands_ == expected && circle_tick() && !circle_tick()->isChecked(), "saved commands and visibility reload");

    const auto edit = [&](bool accept) {
        bool inspected = false;
        QTimer timer;
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, &timer, [&] {
            auto* dialog = findChild<QDialog*>(QStringLiteral("QatCommandsDialog"));
            if (!dialog) return;
            auto* list = dialog->findChild<QListWidget*>(QStringLiteral("QatCommandList"));
            auto* search = dialog->findChild<QLineEdit*>(QStringLiteral("QatCommandSearch"));
            if (!list || !search) { dialog->reject(); return; }
            search->setText(QStringLiteral("OFFSET"));
            bool found = false;
            bool filters = true;
            for (int i = 0; i < list->count(); ++i) {
                auto* item = list->item(i);
                if (item->text() == QLatin1String("OFFSET")) {
                    found = !item->isHidden();
                    item->setCheckState(Qt::Checked);
                } else if (item->text() == QLatin1String("LINE")) {
                    filters = item->isHidden();
                    item->setCheckState(Qt::Unchecked);
                }
            }
            inspected = found && filters;
            if (qEnvironmentVariableIsSet("MUSACAD_QAT_SHOT")) {
                dialog->grab().save(qEnvironmentVariable("MUSACAD_QAT_SHOT"));
            }
            if (accept) dialog->accept(); else dialog->reject();
        });
        timer.start(80);
        qat_more_commands_->trigger();
        timer.stop();
        return inspected;
    };
    check(edit(false) && qat_commands_ == expected, "search filters commands and Cancel keeps the toolbar");
    check(edit(true) && qat_commands_ == QStringList{QStringLiteral("CIRCLE"), QStringLiteral("OFFSET")},
          "More Commands adds and removes selected tools");
    check(!ribbon_->findChild<QToolButton*>(QStringLiteral("QatCommand_LINE")) &&
              ribbon_->findChild<QToolButton*>(QStringLiteral("QatCommand_OFFSET")), "removed tools leave no stale buttons");
    const QSize original_size = size();
    QStringList many;
    for (const auto& command : processor_->registry().commands()) many << QString::fromStdString(command.name);
    set_qat_commands(many);
    resize(1000, 760);
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 150) QCoreApplication::processEvents();
    toolbar = ribbon_->findChild<QToolBar*>(QStringLiteral("QatCommands"));
    bool overflow = false;
    if (toolbar) {
        for (auto* button : toolbar->findChildren<QToolButton*>()) {
            if (button->isVisible() && button->menu() != nullptr) {
                overflow = !button->menu()->actions().empty();
            }
        }
    }
    check(width() <= original_size.width() && toolbar && toolbar->width() < toolbar->sizeHint().width() && overflow,
          "a long toolbar uses an overflow menu in a narrow window");
    apply_workspace(workspace);
    resize(original_size);
    if (had_commands) settings.setValue(QStringLiteral("qat/commands"), saved_commands);
    else settings.remove(QStringLiteral("qat/commands"));
    if (had_shown) settings.setValue(QStringLiteral("qat/shown"), saved_shown);
    else settings.remove(QStringLiteral("qat/shown"));
    settings.sync();
    qat_persist_ = persist;
    return all;
}

} // namespace musacad::ui
