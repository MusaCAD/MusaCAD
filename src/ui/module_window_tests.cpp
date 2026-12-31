// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The window self-test of modules: a form's values, and the Modules window's list.

#include <cstdio>
#include <memory>

#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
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

    // The Available tab, with a list signed here in place of GitHub's.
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
                                QCryptographicHash::hash(zip, QCryptographicHash::Sha256).toHex() + "\",\"module\":" + module_json(version) + "}]}";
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
        const std::unique_ptr<QDialog> dlg(open_modules_window(this, source));
        dlg->setAttribute(Qt::WA_DeleteOnClose, false);
        auto* tabs = dlg->findChild<QTabWidget*>(QStringLiteral("ModulesTabs"));
        auto* available = dlg->findChild<QListWidget*>(QStringLiteral("AvailableList"));
        auto* install = dlg->findChild<QPushButton*>(QStringLiteral("AvailableInstall"));
        auto* refresh = dlg->findChild<QPushButton*>(QStringLiteral("AvailableRefresh"));
        auto* status = dlg->findChild<QLabel*>(QStringLiteral("AvailableStatus"));
        auto* about = dlg->findChild<QLabel*>(QStringLiteral("AvailableDetails"));
        auto* own = dlg->findChild<QListWidget*>(QStringLiteral("ModulesList"));
        check(asked.isEmpty(), "nothing is asked for before the tab is opened");
        tabs->setCurrentIndex(1);
        check(asked.size() == 1 && available->count() == 1 && install->isEnabled() && about->text().contains(QLatin1String("PLATE")) &&
                  about->text().contains(Text::tr("adds objects")),
              "the list, with what the module does");
        zip.append('x');
        install->click();
        check(own->count() == 1 && !status->text().isEmpty(), "a changed download is not installed");
        zip.chop(1);
        install->click();
        check(own->count() == 2 && !install->isEnabled() && about->text().contains(Text::tr("Installed: %1").arg(QStringLiteral("1.0"))),
              "installed, and said so");
        list = list_of(6, "1.1");
        zip = zip_of("1.1");
        refresh->click();
        check(install->isEnabled() && install->text() == Text::tr("Update"), "a newer one is an update");
        install->click();
        check(own->count() == 2 && !install->isEnabled(), "updated in place");
        list = list_of(4, "0.9");
        refresh->click();
        check(available->item(0)->text() == QLatin1String("Plates 1.1") && !status->text().isEmpty(), "an old list is not used");
        list.clear();
        refresh->click();
        check(status->text().contains(QLatin1String("no network")) && refresh->isEnabled(), "without a network it says so");
    }
    QSettings().remove(QStringLiteral("modules/list_serial"));
    before.isNull() ? qunsetenv("MUSACAD_MODULES") : qputenv("MUSACAD_MODULES", before);
    return all;
}

} // namespace musacad::ui
