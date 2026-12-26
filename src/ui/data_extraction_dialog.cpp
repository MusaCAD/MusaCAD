// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// DATAEXTRACTION: what to take from the objects, shown as it will come out, and where it goes.

#include <algorithm>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "musacad/command/command_context.hpp"
#include "musacad/core/data_extract.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/translate.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

int MainWindow::open_data_extraction_dialog(command::DataExtractionSettings& io) {
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("DataExtractionDialog"));
    dlg.setWindowTitle(Text::tr("Data Extraction"));
    auto* outer = new QVBoxLayout(&dlg);
    auto* body = new QHBoxLayout;
    outer->addLayout(body, 1);

    auto* left = new QVBoxLayout;
    body->addLayout(left);
    auto* form = new QFormLayout;
    left->addLayout(form);
    auto* from = new QComboBox(&dlg);
    from->addItems({Text::tr("The whole drawing"), Text::tr("The selected objects")});
    from->setCurrentIndex(io.all ? 0 : 1);
    from->setEnabled(!io.all); // nothing is selected
    form->addRow(Text::tr("From"), from);
    auto* kinds = new QComboBox(&dlg);
    kinds->addItems({Text::tr("Blocks"), Text::tr("All objects")});
    form->addRow(Text::tr("Objects"), kinds);

    // What was chosen the last time.
    QSettings settings;
    const QString group = QStringLiteral("data_extraction/");
    kinds->setCurrentIndex(settings.value(group + QStringLiteral("all_objects"), false).toBool() ? 1 : 0);
    const QStringList last = settings.value(group + QStringLiteral("properties")).toStringList();

    left->addWidget(new QLabel(Text::tr("Properties"), &dlg));
    auto* properties = new QListWidget(&dlg);
    properties->setObjectName(QStringLiteral("ExtractProperties"));
    for (const std::string_view p : core::extract_properties()) {
        const QString name = QString::fromUtf8(p.data(), static_cast<qsizetype>(p.size()));
        auto* item = new QListWidgetItem(shown(std::string(p)), properties);
        item->setData(Qt::UserRole, name);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(last.contains(name) ? Qt::Checked : Qt::Unchecked);
    }
    left->addWidget(properties, 1);
    auto* attributes = new QCheckBox(Text::tr("Block attributes"), &dlg);
    attributes->setChecked(settings.value(group + QStringLiteral("attributes"), true).toBool());
    left->addWidget(attributes);
    auto* combine = new QCheckBox(Text::tr("Count equal rows as one"), &dlg);
    combine->setToolTip(Text::tr("Lengths and areas are added up."));
    combine->setChecked(settings.value(group + QStringLiteral("combine"), true).toBool());
    left->addWidget(combine);

    auto* right = new QVBoxLayout;
    body->addLayout(right, 1);
    auto* preview = new QTableWidget(&dlg);
    preview->setObjectName(QStringLiteral("ExtractPreview"));
    preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
    preview->verticalHeader()->setVisible(false);
    right->addWidget(preview, 1);
    auto* status = new QLabel(&dlg);
    right->addWidget(status);

    auto* table = new QCheckBox(Text::tr("Place a table in the drawing"), &dlg);
    table->setChecked(settings.value(group + QStringLiteral("table"), true).toBool());
    outer->addWidget(table);
    auto* file_row = new QHBoxLayout;
    auto* to_file = new QCheckBox(Text::tr("Write a CSV file"), &dlg);
    auto* path = new QLineEdit(&dlg);
    auto* browse = new QPushButton(Text::tr("Browse..."), &dlg);
    file_row->addWidget(to_file);
    file_row->addWidget(path, 1);
    file_row->addWidget(browse);
    outer->addLayout(file_row);
    const auto pick_file = [this, &dlg, path] {
        const QString p = QFileDialog::getSaveFileName(&dlg, Text::tr("Write a CSV file"), suggested_save_name(QStringLiteral(".csv")),
                                                       Text::tr("CSV (comma delimited) (*.csv)"));
        if (!p.isEmpty()) {
            path->setText(save_path_with_extension(p, QStringLiteral(".csv")));
        }
        return !p.isEmpty();
    };
    connect(browse, &QPushButton::clicked, &dlg, [to_file, pick_file] {
        if (pick_file()) {
            to_file->setChecked(true);
        }
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    outer->addWidget(buttons);

    const auto options = [=] {
        core::ExtractOptions o;
        o.all_objects = kinds->currentIndex() == 1;
        o.attributes = attributes->isChecked();
        o.combine = combine->isChecked();
        for (int i = 0; i < properties->count(); ++i) {
            if (properties->item(i)->checkState() == Qt::Checked) {
                o.properties.push_back(properties->item(i)->data(Qt::UserRole).toString().toStdString());
            }
        }
        return o;
    };
    // The rows come from the engine: asked for on a change, shown when they are there.
    static std::uint64_t serial = 0;
    auto asked = std::make_shared<std::uint64_t>(0);
    auto* poll = new QTimer(&dlg);
    poll->setInterval(15);
    const auto refresh = [this, options, from, asked, poll] {
        core::DataExtractCommand c;
        c.all = from->currentIndex() == 0;
        c.what = options();
        c.preview = *asked = ++serial;
        engine_->submit(c);
        poll->start();
    };
    connect(poll, &QTimer::timeout, &dlg, [this, asked, poll, preview, status, buttons] {
        engine_->consume_snapshot();
        const core::RenderSnapshot& s = engine_->snapshot();
        if (s.extract_id != *asked || s.extract_rows == nullptr) {
            return;
        }
        poll->stop();
        constexpr std::size_t kShown = 200;
        const auto& grid = *s.extract_rows;
        const std::size_t rows = grid.size() - 1;
        preview->clear();
        preview->setColumnCount(static_cast<int>(grid.front().size()));
        preview->setRowCount(static_cast<int>(std::min(rows, kShown)));
        QStringList titles;
        for (const std::string& t : grid.front()) {
            titles << shown(t);
        }
        preview->setHorizontalHeaderLabels(titles);
        for (std::size_t r = 0; r < std::min(rows, kShown); ++r) {
            for (std::size_t c = 0; c < grid[r + 1].size(); ++c) {
                preview->setItem(static_cast<int>(r), static_cast<int>(c), new QTableWidgetItem(QString::fromStdString(grid[r + 1][c])));
            }
        }
        preview->resizeColumnsToContents();
        status->setText(rows == 0         ? Text::tr("Nothing to extract.")
                        : rows > kShown   ? Text::tr("%1 rows. The first %2 are shown.").arg(rows).arg(kShown)
                                          : Text::tr("%n row(s)", "", static_cast<int>(rows)));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(rows > 0);
    });
    connect(from, &QComboBox::activated, &dlg, refresh);
    connect(kinds, &QComboBox::activated, &dlg, [refresh, properties, kinds] {
        // All objects by name alone say little: the usual columns to begin with.
        bool any = false;
        for (int i = 0; i < properties->count(); ++i) {
            any = any || properties->item(i)->checkState() == Qt::Checked;
        }
        if (kinds->currentIndex() == 1 && !any) {
            const QSignalBlocker block(properties);
            for (int i = 0; i < properties->count(); ++i) {
                const QString p = properties->item(i)->data(Qt::UserRole).toString();
                if (p == QStringLiteral("Layer") || p == QStringLiteral("Length") || p == QStringLiteral("Area")) {
                    properties->item(i)->setCheckState(Qt::Checked);
                }
            }
        }
        refresh();
    });
    connect(properties, &QListWidget::itemChanged, &dlg, refresh);
    connect(attributes, &QCheckBox::toggled, &dlg, refresh);
    connect(combine, &QCheckBox::toggled, &dlg, refresh);

    // The choices as a file, for the next drawing or somebody else.
    auto* save = buttons->addButton(Text::tr("Save Settings..."), QDialogButtonBox::ResetRole);
    auto* load = buttons->addButton(Text::tr("Load Settings..."), QDialogButtonBox::ResetRole);
    const QString kFilter = Text::tr("Data extraction settings (*.json)");
    connect(save, &QPushButton::clicked, &dlg, [this, &dlg, options, table, kFilter] {
        QString p = QFileDialog::getSaveFileName(&dlg, Text::tr("Save Settings"), {}, kFilter);
        if (p.isEmpty()) {
            return;
        }
        p = save_path_with_extension(p, QStringLiteral(".json"));
        const core::ExtractOptions o = options();
        QJsonArray names;
        for (const std::string& n : o.properties) {
            names.append(QString::fromStdString(n));
        }
        const QByteArray bytes = QJsonDocument(QJsonObject{{QStringLiteral("musacad"), QStringLiteral("data extraction")},
                                                           {QStringLiteral("all_objects"), o.all_objects},
                                                           {QStringLiteral("attributes"), o.attributes},
                                                           {QStringLiteral("combine"), o.combine},
                                                           {QStringLiteral("table"), table->isChecked()},
                                                           {QStringLiteral("properties"), names}})
                                     .toJson();
        QSaveFile f(p);
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
            QMessageBox::warning(&dlg, Text::tr("Save Settings"), Text::tr("The file cannot be written."));
        }
    });
    connect(load, &QPushButton::clicked, &dlg, [&dlg, refresh, kinds, properties, attributes, combine, table, kFilter] {
        const QString p = QFileDialog::getOpenFileName(&dlg, Text::tr("Load Settings"), {}, kFilter);
        if (p.isEmpty()) {
            return;
        }
        QFile f(p);
        const QJsonObject o = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        if (o.value(QStringLiteral("musacad")).toString() != QStringLiteral("data extraction")) {
            QMessageBox::warning(&dlg, Text::tr("Load Settings"), Text::tr("This file has no data extraction settings."));
            return;
        }
        {
            const QSignalBlocker quiet[] = {QSignalBlocker(properties), QSignalBlocker(attributes), QSignalBlocker(combine)};
            kinds->setCurrentIndex(o.value(QStringLiteral("all_objects")).toBool() ? 1 : 0);
            attributes->setChecked(o.value(QStringLiteral("attributes")).toBool(true));
            combine->setChecked(o.value(QStringLiteral("combine")).toBool(true));
            table->setChecked(o.value(QStringLiteral("table")).toBool(true));
            const QJsonArray names = o.value(QStringLiteral("properties")).toArray();
            for (int i = 0; i < properties->count(); ++i) {
                QListWidgetItem* item = properties->item(i);
                item->setCheckState(names.contains(item->data(Qt::UserRole).toString()) ? Qt::Checked : Qt::Unchecked);
            }
        }
        refresh();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, [&dlg, table, to_file, path, pick_file] {
        if (!table->isChecked() && !to_file->isChecked()) {
            QMessageBox::information(&dlg, Text::tr("Data Extraction"), Text::tr("Choose a table, a CSV file, or both."));
            return;
        }
        if (to_file->isChecked() && path->text().trimmed().isEmpty() && !pick_file()) {
            return;
        }
        dlg.accept();
    });
    refresh();
    dlg.resize(820, 520);
    if (dlg.exec() != QDialog::Accepted) {
        return 0;
    }
    io.what = options();
    io.all = from->currentIndex() == 0;
    io.table = table->isChecked();
    io.path = to_file->isChecked() ? save_path_with_extension(path->text().trimmed(), QStringLiteral(".csv")).toStdString() : std::string();
    settings.setValue(group + QStringLiteral("all_objects"), io.what.all_objects);
    settings.setValue(group + QStringLiteral("attributes"), io.what.attributes);
    settings.setValue(group + QStringLiteral("combine"), io.what.combine);
    settings.setValue(group + QStringLiteral("table"), io.table);
    QStringList chosen;
    for (const std::string& p : io.what.properties) {
        chosen << QString::fromStdString(p);
    }
    settings.setValue(group + QStringLiteral("properties"), chosen);
    return 1;
}

} // namespace musacad::ui
