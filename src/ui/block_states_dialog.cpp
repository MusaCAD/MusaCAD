// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// BVSTATE: the visibility states of the block in the Block Editor.

#include <QDialog>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include "musacad/core/geometry_engine.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

namespace {
const core::BlockParameter* visibility_of(const core::EditedBlock& b) {
    for (const core::BlockParameter& p : b.dynamic.parameters) {
        if (p.kind == core::BlockParameter::Kind::Visibility) {
            return &p;
        }
    }
    return nullptr;
}
} // namespace

void MainWindow::open_visibility_states() {
    using Op = core::BlockParameterCommand::Op;
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Visibility States"));
    dlg.setObjectName(QStringLiteral("VisibilityStates"));
    auto* row = new QHBoxLayout(&dlg);
    auto* left = new QVBoxLayout;
    left->addWidget(new QLabel(QStringLiteral("Visibility states:"), &dlg));
    auto* list = new QListWidget(&dlg);
    left->addWidget(list);
    auto* note = new QLabel(QStringLiteral("BVHIDE and BVSHOW hide and show objects in the current state."), &dlg);
    note->setWordWrap(true);
    left->addWidget(note);
    row->addLayout(left, 1);
    auto* right = new QVBoxLayout;
    const auto button = [&](const char* text) {
        auto* b = new QPushButton(QString::fromLatin1(text), &dlg);
        b->setAutoDefault(false);
        right->addWidget(b);
        return b;
    };
    QPushButton* current = button("Set Current");
    QPushButton* fresh = button("New...");
    QPushButton* rename = button("Rename...");
    QPushButton* remove = button("Delete");
    QPushButton* up = button("Move Up");
    QPushButton* down = button("Move Down");
    right->addStretch(1);
    QPushButton* close = button("Close");
    row->addLayout(right);

    const auto refill = [&](const QString& select) {
        const core::EditedBlock b = viewport_->edited_block();
        const core::BlockParameter* p = visibility_of(b);
        list->clear();
        for (std::size_t i = 0; p != nullptr && i < p->states.size(); ++i) {
            const QString name = QString::fromStdString(p->states[i].name);
            auto* item = new QListWidgetItem(name, list);
            if (i == b.state) {
                QFont f = item->font();
                f.setBold(true);
                item->setFont(f);
                item->setToolTip(QStringLiteral("The current state"));
            }
            if (name == select || (select.isEmpty() && i == b.state)) {
                list->setCurrentItem(item);
            }
        }
        const int n = list->count();
        const int at = list->currentRow();
        remove->setEnabled(n > 1);
        up->setEnabled(at > 0);
        down->setEnabled(at >= 0 && at + 1 < n);
    };
    const auto selected = [&] { return list->currentItem() != nullptr ? list->currentItem()->text() : QString(); };
    // Sends the change and shows the list as the engine then has it.
    const auto send = [&](Op op, const QString& name, const QString& to = {},
                          core::BlockParameterCommand::Start start = core::BlockParameterCommand::Start::AsCurrent,
                          bool upwards = false) {
        const core::EditedBlock before = viewport_->edited_block();
        core::BlockParameterCommand c;
        c.op = op;
        c.name = name.toStdString();
        c.new_name = to.toStdString();
        c.start = start;
        c.up = upwards;
        engine_->submit(std::move(c));
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 2000) {
            const core::EditedBlock now = viewport_->edited_block();
            if (now.state != before.state || !(now.dynamic == before.dynamic)) {
                break;
            }
            QEventLoop loop;
            QTimer::singleShot(15, &loop, &QEventLoop::quit);
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        }
        refill(!to.isEmpty() ? to : op == Op::DeleteState ? QString() : name);
    };
    const auto make_current = [&] {
        const core::EditedBlock b = viewport_->edited_block();
        const core::BlockParameter* p = visibility_of(b);
        if (!selected().isEmpty() && p != nullptr && b.state < p->states.size() &&
            p->states[b.state].name != selected().toStdString()) {
            send(Op::SetState, selected());
        }
    };
    connect(current, &QPushButton::clicked, &dlg, make_current);
    connect(list, &QListWidget::itemDoubleClicked, &dlg, make_current);
    connect(list, &QListWidget::currentRowChanged, &dlg, [&](int at) {
        up->setEnabled(at > 0);
        down->setEnabled(at >= 0 && at + 1 < list->count());
    });
    connect(fresh, &QPushButton::clicked, &dlg, [&] {
        bool ok = false;
        const QString name =
            QInputDialog::getText(&dlg, QStringLiteral("New Visibility State"), QStringLiteral("Visibility state name:"),
                                  QLineEdit::Normal, QStringLiteral("VisibilityState%1").arg(list->count()), &ok)
                .trimmed();
        if (!ok || name.isEmpty()) {
            return;
        }
        const QStringList starts{QStringLiteral("Leave the objects as they are in the current state"),
                                 QStringLiteral("Hide all the objects"), QStringLiteral("Show all the objects")};
        const QString start = QInputDialog::getItem(&dlg, QStringLiteral("New Visibility State"),
                                                    QStringLiteral("In the new state:"), starts, 0, false, &ok);
        if (ok) {
            send(Op::NewState, name, {}, static_cast<core::BlockParameterCommand::Start>(starts.indexOf(start)));
        }
    });
    connect(rename, &QPushButton::clicked, &dlg, [&] {
        bool ok = false;
        const QString name =
            QInputDialog::getText(&dlg, QStringLiteral("Rename Visibility State"), QStringLiteral("New name:"),
                                  QLineEdit::Normal, selected(), &ok)
                .trimmed();
        if (ok && !name.isEmpty() && name != selected()) {
            send(Op::RenameState, selected(), name);
        }
    });
    connect(remove, &QPushButton::clicked, &dlg, [&] { send(Op::DeleteState, selected()); });
    connect(up, &QPushButton::clicked, &dlg,
            [&] { send(Op::MoveState, selected(), {}, core::BlockParameterCommand::Start::AsCurrent, true); });
    connect(down, &QPushButton::clicked, &dlg, [&] { send(Op::MoveState, selected()); });
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
    refill({});
    dlg.resize(440, 320);
    dlg.exec();
}

} // namespace musacad::ui
