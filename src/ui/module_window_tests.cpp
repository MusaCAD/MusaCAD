// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The window self-test of modules: a form's values, and the Modules window's list.

#include <cstdio>
#include <memory>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTemporaryDir>

#include "module_windows.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

bool MainWindow::selftest_modules() {
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] modules %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };

    using Kind = command::FormField::Kind;
    int drawn = 0;
    double seen = 0.0;
    command::Form form{"Plate",
                       {{Kind::Number, "width", "Width", {}, {}, 3.5, false},
                        {Kind::Text, "note", "Note", {}, "steel", 0.0, false},
                        {Kind::Choice, "hole", "Hole", {"Round", "Square"}, "Square", 0.0, false},
                        {Kind::Check, "red", "Red", {}, {}, 0.0, true}},
                       [&](const std::vector<command::FormField>& v) {
                           ++drawn;
                           seen = v[0].number;
                           return std::vector<core::Vec2>{{0, 0}, {seen, 1}};
                       }};
    {
        const std::unique_ptr<QDialog> dlg(make_form(this, form));
        auto* width = dlg->findChild<QDoubleSpinBox*>(QStringLiteral("ModuleForm.width"));
        auto* note = dlg->findChild<QLineEdit*>(QStringLiteral("ModuleForm.note"));
        auto* hole = dlg->findChild<QComboBox*>(QStringLiteral("ModuleForm.hole"));
        auto* red = dlg->findChild<QCheckBox*>(QStringLiteral("ModuleForm.red"));
        const bool made = width != nullptr && note != nullptr && hole != nullptr && red != nullptr;
        check(made && drawn == 1 && hole->currentText() == QLatin1String("Square") && red->isChecked(), "form starts with its values");
        check(made && width->text().size() == 3, "form shows 3.5, not 3.5000");
        if (made) {
            width->setValue(20.0);
            check(seen == 20.0 && drawn == 2, "preview follows the values");
            check(width->text() == QLatin1String("20"), "a whole number keeps its zero");
            note->setText(QStringLiteral("brass"));
            hole->setCurrentIndex(0);
            red->setChecked(false);
            check(form.fields[1].text == "steel", "nothing is taken before OK");
            dlg->accept();
        }
    }
    {
        const std::unique_ptr<QDialog> dlg(make_form(this, form));
        dlg->findChild<QLineEdit*>(QStringLiteral("ModuleForm.note"))->setText(QStringLiteral("brass"));
        dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        check(form.fields[1].text == "brass" && form.fields[3].checked, "OK takes the values");
    }

    const QTemporaryDir folder;
    const QByteArray before = qgetenv("MUSACAD_MODULES");
    qputenv("MUSACAD_MODULES", QFile::encodeName(folder.path()));
    const auto shown = [this] {
        const std::unique_ptr<QDialog> dlg(open_modules_window(this));
        dlg->setAttribute(Qt::WA_DeleteOnClose, false);
        return std::pair{dlg->findChild<QListWidget*>(QStringLiteral("ModulesList"))->count(),
                         dlg->findChild<QPushButton*>(QStringLiteral("ModulesRemove"))->isEnabled()
                             ? dlg->findChild<QLabel*>(QStringLiteral("ModulesDetails"))->text()
                             : QString()};
    };
    check(shown() == std::pair{0, QString()}, "none installed");
    QDir(folder.path()).mkdir(QStringLiteral("one"));
    QFile json(folder.filePath(QStringLiteral("one/module.json")));
    if (json.open(QIODevice::WriteOnly)) {
        json.write(R"({"id": "one", "name": "One", "version": "1.0", "api": "1.0", "capabilities": ["draw", "read"], "license": "MIT",
                       "commands": [{"name": "ONEPLATE", "description": "<b>Draws</b>."}]})");
        json.close();
    }
    const auto [count, details] = shown();
    check(count == 1 && details.contains(QLatin1String("ONEPLATE")) &&
              details.contains(Text::tr("reads objects")) && !details.contains(Text::tr("erases objects")),
          "one installed, with its command and what it does");
    before.isNull() ? qunsetenv("MUSACAD_MODULES") : qputenv("MUSACAD_MODULES", before);
    return all;
}

} // namespace musacad::ui
