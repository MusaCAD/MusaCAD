// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The window self-test of modules: a form's values, and the Modules window's list.

#include <algorithm>
#include <cstdio>
#include <memory>

#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>

#include "module_windows.hpp"
#include "monocypher-ed25519.h"
#include "musacad/core/io/transmit.hpp"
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
                        {Kind::Check, "red", "Red", {}, {}, 0.0, true},
                        {Kind::Combo, "material", "Material", {"Steel", "Brass"}, "Bronze", 0.0, false}},
                       [&](const std::vector<command::FormField>& v) {
                           ++drawn;
                           seen = v[0].number;
                           return command::FormPicture{{{0, 0}, {seen, 1}}, {}, {}, seen < 0 ? "too small" : "fine", seen < 0};
                       },
                       {}};
    {
        const std::unique_ptr<QDialog> dlg(make_form(this, form));
        auto* width = dlg->findChild<QDoubleSpinBox*>(QStringLiteral("ModuleForm.width"));
        auto* note = dlg->findChild<QLineEdit*>(QStringLiteral("ModuleForm.note"));
        auto* hole = dlg->findChild<QComboBox*>(QStringLiteral("ModuleForm.hole"));
        auto* red = dlg->findChild<QCheckBox*>(QStringLiteral("ModuleForm.red"));
        const bool made = width != nullptr && note != nullptr && hole != nullptr && red != nullptr;
        check(made && drawn == 1 && hole->currentText() == QLatin1String("Square") && red->isChecked(), "form starts with its values");
        auto* material = dlg->findChild<QComboBox*>(QStringLiteral("ModuleForm.material"));
        check(material != nullptr && material->isEditable() && material->count() == 2 && material->currentText() == QLatin1String("Bronze"),
              "combo field shows a value that is not in its list");
        check(made && width->text().size() == 3, "form shows 3.5, not 3.5000");
        if (made) {
            width->setValue(20.0);
            check(seen == 20.0 && drawn == 2, "preview follows the values");
            const auto* text = dlg->findChild<QLabel*>(QStringLiteral("ModuleFormText"));
            check(text != nullptr && text->text() == QLatin1String("fine"), "what the values give is under the picture");
            width->setValue(-1.0);
            check(text != nullptr && text->text() == QLatin1String("too small"), "and what is wrong with them");
            const auto* buttons = dlg->findChild<QDialogButtonBox*>();
            check(!buttons->button(QDialogButtonBox::Ok)->isEnabled(), "OK waits for values that can be drawn");
            width->setValue(20.0);
            check(buttons->button(QDialogButtonBox::Ok)->isEnabled(), "and is there again with them");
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
        check(form.fields[1].text == "brass" && form.fields[3].checked && form.fields[4].text == "Bronze", "OK takes the values");
    }
    {
        // Another kind has other fields; what was typed in the ones that stay is kept.
        const auto fields = [](const std::string& kind, double size) {
            std::vector<command::FormField> out{{Kind::Choice, "kind", "Kind", {"Round", "Square"}, kind, 0.0, false, true},
                                                {Kind::Number, "size", "Size", {}, {}, size, false}};
            if (kind == "Square") {
                out.push_back({Kind::Number, "corner", "Corner", {}, {}, size / 4, false});
            }
            return out;
        };
        command::Form live{"Hole", fields("Round", 8.0), {}, [&](const std::vector<command::FormField>& v, const std::string&) {
                               return fields(v[0].text, v[1].number);
                           }};
        const std::unique_ptr<QDialog> dlg(make_form(this, live));
        dlg->findChild<QDoubleSpinBox*>(QStringLiteral("ModuleForm.size"))->setValue(12.0);
        dlg->show();
        const int wide = dlg->findChild<QDoubleSpinBox*>(QStringLiteral("ModuleForm.size"))->maximumWidth();
        dlg->findChild<QComboBox*>(QStringLiteral("ModuleForm.kind"))->setCurrentIndex(1);
        const auto* corner = dlg->findChild<QDoubleSpinBox*>(QStringLiteral("ModuleForm.corner"));
        check(corner != nullptr && corner->value() == 3.0, "another kind brings its own fields");
        check(corner != nullptr && corner->maximumWidth() == wide, "and they are as wide as the ones before");
        dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        check(live.fields.size() == 3 && live.fields[0].text == "Square" && live.fields[1].number == 12.0, "OK takes the fields shown");
    }

    const QTemporaryDir folder;
    const QByteArray before = qgetenv("MUSACAD_MODULES");
    qputenv("MUSACAD_MODULES", QFile::encodeName(folder.path()));
    // The cards of a page, and what is in one of them.
    const auto cards = [](const QDialog* dlg, const char* page) {
        return dlg->findChild<QWidget*>(QString::fromLatin1(page))->findChildren<QFrame*>(QStringLiteral("ModuleCard"));
    };
    const auto words = [](const QWidget* in, const char* name) {
        const auto* l = in->findChild<QLabel*>(QString::fromLatin1(name));
        return l != nullptr ? l->text() : QString();
    };
    const auto button = [](const QWidget* in, const char* name) { return in->findChild<QPushButton*>(QString::fromLatin1(name)); };
    bool other = false; // the modules in use are not the ones installed
    int restarts = 0;
    int changes = 0;
    const ModuleHost host{[&] { ++changes; other = true; }, [&] { return other; }, [&] { ++restarts; }};
    ModuleSource none;
    none.fetch = [](QObject*, const QString&, qint64, const ModuleSource::Done& done) { done({}, QStringLiteral("no network")); };
    const auto open = [&](const ModuleSource& from) {
        std::unique_ptr<QDialog> dlg(open_modules_window(this, host, from));
        dlg->setAttribute(Qt::WA_DeleteOnClose, false);
        return dlg;
    };
    {
        const auto dlg = open(none);
        check(cards(dlg.get(), "ModulesInstalled").isEmpty() && dlg->findChild<QTabWidget*>()->currentIndex() == 1,
              "none installed: what is available is in front");
        check(words(dlg.get(), "ModulesStatus").contains(QLatin1String("no network")), "without a network it says so");
    }
    QDir(folder.path()).mkdir(QStringLiteral("one"));
    QFile json(folder.filePath(QStringLiteral("one/module.json")));
    if (json.open(QIODevice::WriteOnly)) {
        json.write(R"({"id": "one", "name": "One", "version": "1.0", "api": "1.0", "capabilities": ["draw", "read"], "license": "MIT",
                       "description": "<b>Plates</b>", "commands": [{"name": "ONEPLATE", "description": "<b>Draws</b>."}]})");
        json.close();
    }
    {
        const auto dlg = open(none);
        const auto own = cards(dlg.get(), "ModulesInstalled");
        QStringList can;
        if (own.size() == 1) {
            for (const QLabel* l : own[0]->findChildren<QLabel*>(QStringLiteral("ModuleCan"))) {
                can << l->text();
            }
        }
        check(own.size() == 1 && dlg->findChild<QTabWidget*>()->currentIndex() == 0 &&
                  can == QStringList{Text::tr("adds objects"), Text::tr("reads objects")},
              "one installed, with what it does");
        if (own.size() == 1) {
            const auto* about = own[0]->findChild<QLabel*>(QStringLiteral("ModuleDescription"));
            check(about != nullptr && about->textFormat() == Qt::PlainText, "its words are not read as HTML");
            check(!own[0]->findChild<QLabel*>(QStringLiteral("ModulePicture"))->pixmap().isNull(), "it has a picture");
            button(own[0], "ModuleCommands")->click();
            check(own[0]->findChildren<QLabel*>(QStringLiteral("ModuleCommand")).size() == 1, "its commands are a click away");
            check(button(own[0], "ModuleUpdate") == nullptr, "no update without a list");
        }
        check(!dlg->findChild<QFrame*>(QStringLiteral("RestartBanner"))->isVisible(), "nothing waits for a restart");
    }

    // With a list signed here in place of GitHub's.
    std::uint8_t seed[32] = {7};
    std::uint8_t secret[64] = {};
    std::uint8_t pub[32] = {};
    crypto_ed25519_key_pair(secret, pub, seed);
    const auto module_json = [](const char* version) {
        return QByteArrayLiteral(R"({"id":"plates","name":"Plates","version":")") + version +
               R"(","api":"1.0","capabilities":["draw"],"commands":[{"name":"PLATE"}]})";
    };
    const auto zip_of = [&](const char* version) {
        return QByteArray::fromStdString(core::io::zip_archive({{"module.json", module_json(version).toStdString()}, {"main.lua", "return {}"}}));
    };
    const auto list_of = [&](int serial, const char* version) {
        const QByteArray zip = zip_of(version);
        const QByteArray text = "{\"kind\":\"musacad-modules\",\"format\":1,\"serial\":" + QByteArray::number(serial) +
                                ",\"modules\":[{\"file\":\"packages/plates.zip\",\"size\":" + QByteArray::number(zip.size()) + ",\"sha256\":\"" +
                                QCryptographicHash::hash(zip, QCryptographicHash::Sha256).toHex() + "\",\"icon\":\"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'><path d='M4 4H20V20H4Z'/></svg>\",\"module\":" +
                                module_json(version) + "}]}";
        std::uint8_t signature[64] = {};
        crypto_ed25519_sign(signature, secret, reinterpret_cast<const std::uint8_t*>(text.constData()), static_cast<std::size_t>(text.size()));
        return "{\"list\":\"" + text.toBase64() + "\",\"signature\":\"" +
               QByteArray(reinterpret_cast<const char*>(signature), 64).toBase64() + "\"}";
    };
    QByteArray list = list_of(5, "1.0");
    QByteArray zip = zip_of("1.0");
    QStringList asked;
    ModuleSource source;
    source.keys = {QByteArray(reinterpret_cast<const char*>(pub), 32).toHex().toStdString()};
    source.fetch = [&](QObject*, const QString& file, qint64, const ModuleSource::Done& done) {
        asked << file;
        const QByteArray& bytes = file.endsWith(QLatin1String(".zip")) ? zip : list;
        done(bytes, bytes.isEmpty() ? QStringLiteral("no network") : QString());
    };
    QSettings().remove(QStringLiteral("modules/list_serial"));
    {
        const auto dlg = open(source);
        auto* tabs = dlg->findChild<QTabWidget*>(QStringLiteral("ModulesTabs"));
        auto* refresh = button(dlg.get(), "ModulesRefresh");
        // The cards are made again at each change: they are looked up each time.
        const auto plates = [&](const char* page) -> QFrame* {
            for (QFrame* c : cards(dlg.get(), page)) {
                if (c->property("module").toString() == QLatin1String("plates")) {
                    return c;
                }
            }
            return nullptr;
        };
        const auto status = [&] { return words(dlg.get(), "ModulesStatus"); };
        check(asked.size() == 1 && cards(dlg.get(), "ModulesAvailable").size() == 1 && plates("ModulesInstalled") == nullptr,
              "the list is read when the window opens");
        const auto* offered = plates("ModulesAvailable");
        check(offered != nullptr && button(offered, "ModuleInstall") != nullptr && words(offered, "ModuleCan") == Text::tr("adds objects"),
              "a module that can be installed, with what it does");
        zip.append('x');
        button(plates("ModulesAvailable"), "ModuleInstall")->click();
        check(plates("ModulesInstalled") == nullptr && !status().isEmpty() && changes == 0, "a changed download is not installed");
        zip.chop(1);
        button(plates("ModulesAvailable"), "ModuleInstall")->click();
        check(plates("ModulesInstalled") != nullptr && button(plates("ModulesAvailable"), "ModuleInstall") == nullptr &&
                  words(plates("ModulesAvailable"), "ModuleHave") == Text::tr("Installed") && changes == 1,
              "installed, and said so");
        auto* again = button(dlg.get(), "ModulesRestart");
        check(again->isVisible(), "the window offers a restart then");
        again->click();
        check(restarts == 1, "and asks the program for it");
        list = list_of(6, "1.1");
        zip = zip_of("1.1");
        refresh->click();
        const auto* card = plates("ModulesInstalled");
        check(words(card, "ModuleNewer").contains(QLatin1String("1.1")) && button(card, "ModuleUpdate") != nullptr &&
                  button(card, "ModuleUpdate")->isEnabled() && tabs->tabText(0) == Text::tr("Installed (%1), updates: %2").arg(2).arg(1),
              "a newer one shows at the installed module");
        QApplication::processEvents(); // a layout shows what it gets in the next round
        check(std::ranges::all_of(cards(dlg.get(), "ModulesInstalled"), [](const QWidget* c) { return c->isVisible() && c->height() > 60; }),
              "and the cards are on the screen");
        if (const QString shot = qEnvironmentVariable("MUSACAD_MODULES_SHOT"); !shot.isEmpty()) {
            dlg->grab().save(shot);
        }
        button(plates("ModulesInstalled"), "ModuleUpdate")->click();
        check(cards(dlg.get(), "ModulesInstalled").size() == 2 && words(plates("ModulesInstalled"), "ModuleVersion") == QLatin1String("1.1") &&
                  button(plates("ModulesInstalled"), "ModuleUpdate") == nullptr,
              "updated in place");
        list = list_of(4, "0.9");
        refresh->click();
        check(words(plates("ModulesAvailable"), "ModuleVersion") == QLatin1String("1.1") && !status().isEmpty(), "an old list is not used");
        list.clear();
        refresh->click();
        check(status().contains(QLatin1String("no network")) && refresh->isEnabled() && plates("ModulesAvailable") != nullptr,
              "the list from before stays without a network");
    }
    {
        // The header's button: there while the modules differ from the ones at the start.
        auto* pill = findChild<QPushButton*>(QStringLiteral("RestartPill"));
        const QStringList at_start = modules_at_start_;
        update_restart_pill();
        check(pill != nullptr && !pill->isHidden() && !pill->icon().isNull(), "the header offers a restart after a change");
        if (const QString shot = qEnvironmentVariable("MUSACAD_PILL_SHOT"); !shot.isEmpty()) {
            QApplication::processEvents();
            grab().save(shot);
        }
        before.isNull() ? qunsetenv("MUSACAD_MODULES") : qputenv("MUSACAD_MODULES", before);
        QTemporaryDir empty;
        qputenv("MUSACAD_MODULES", QFile::encodeName(empty.path()));
        modules_at_start_.clear();
        update_restart_pill();
        check(pill != nullptr && pill->isHidden(), "and not when nothing changed");
        modules_at_start_ = at_start;
    }
    QSettings().remove(QStringLiteral("modules/list_serial"));
    before.isNull() ? qunsetenv("MUSACAD_MODULES") : qputenv("MUSACAD_MODULES", before);
    return all;
}

} // namespace musacad::ui
