// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The Plotter Manager: plotters with their own paper sizes, a file each.

#include "musacad/ui/plotters.hpp"

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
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
#include <QPrinterInfo>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTableWidget>
#include <QVBoxLayout>

#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {

constexpr double kLargestPaper = 100'000.0; // a roll of 100 m

QString& folder_override() {
    static QString folder;
    return folder;
}

QString file_of(const std::string& name) {
    return QDir(plotters_folder()).filePath(QString::fromStdString(name) + QStringLiteral(".json"));
}

bool good_name(const QString& n) {
    return !n.isEmpty() && n.size() <= 100 && !n.startsWith(u'.') && !n.endsWith(u'.') &&
           std::none_of(n.begin(), n.end(), [](QChar c) { return c.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(c); });
}

bool good_paper(const core::PaperSize& p) {
    return !p.name.empty() && p.short_mm >= 10.0 && p.long_mm >= p.short_mm && p.long_mm <= kLargestPaper;
}

double correction(double v) {
    return v >= 0.5 && v <= 2.0 ? v : 1.0;
}

std::optional<Plotter> read(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.read(1'000'000));
    if (!doc.isObject()) {
        return std::nullopt;
    }
    const QJsonObject o = doc.object();
    Plotter p;
    p.name = QFileInfo(path).completeBaseName().toStdString();
    p.device = o.value(QStringLiteral("device")).toString(QStringLiteral("PDF")).toStdString();
    p.paper = o.value(QStringLiteral("paper")).toString().toStdString();
    p.scale_x = correction(o.value(QStringLiteral("scale_x")).toDouble(1.0));
    p.scale_y = correction(o.value(QStringLiteral("scale_y")).toDouble(1.0));
    for (const QJsonValue& v : o.value(QStringLiteral("papers")).toArray()) {
        const QJsonObject one = v.toObject();
        const double w = one.value(QStringLiteral("width_mm")).toDouble();
        const double h = one.value(QStringLiteral("height_mm")).toDouble();
        core::PaperSize size{one.value(QStringLiteral("name")).toString().toStdString(), std::max(w, h), std::min(w, h)};
        if (good_paper(size)) {
            p.papers.push_back(std::move(size));
        }
    }
    return p;
}

} // namespace

void set_plotters_folder(const QString& folder) {
    folder_override() = folder;
}

QString plotters_folder() {
    return !folder_override().isEmpty()
               ? folder_override()
               : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/Plotters");
}

std::optional<Plotter> find_plotter(const std::string& name) {
    if (name.empty() || !good_name(QString::fromStdString(name))) {
        return std::nullopt;
    }
    std::optional<Plotter> p = read(file_of(name));
    if (name == "PDF") {
        if (!p) {
            p = Plotter{};
        }
        p->name = "PDF";
        p->device = "PDF";
    }
    return p;
}

std::vector<Plotter> plotters() {
    std::vector<Plotter> out{*find_plotter("PDF")};
    const QDir dir(plotters_folder(), QStringLiteral("*.json"), QDir::Name | QDir::IgnoreCase, QDir::Files);
    for (const QString& n : dir.entryList()) {
        if (std::optional<Plotter> p = read(dir.filePath(n)); p && p->name != "PDF") {
            out.push_back(std::move(*p));
        }
    }
    return out;
}

bool save_plotter(const Plotter& p, QString& error) {
    if (!good_name(QString::fromStdString(p.name))) {
        error = Text::tr("The name cannot be empty or have < > : \" / \\ | ? * in it.");
        return false;
    }
    QJsonArray papers;
    for (const core::PaperSize& s : p.papers) {
        papers.append(QJsonObject{{QStringLiteral("name"), QString::fromStdString(s.name)},
                                  {QStringLiteral("width_mm"), s.long_mm},
                                  {QStringLiteral("height_mm"), s.short_mm}});
    }
    const QJsonObject o{{QStringLiteral("device"), QString::fromStdString(p.device)},
                        {QStringLiteral("paper"), QString::fromStdString(p.paper)},
                        {QStringLiteral("scale_x"), p.scale_x},
                        {QStringLiteral("scale_y"), p.scale_y},
                        {QStringLiteral("papers"), papers}};
    const QByteArray bytes = QJsonDocument(o).toJson();
    QSaveFile f(file_of(p.name));
    if (!QDir().mkpath(plotters_folder()) || !f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
        error = Text::tr("The plotter could not be saved: %1").arg(f.errorString());
        return false;
    }
    return true;
}

bool remove_plotter(const std::string& name) {
    return find_plotter(name) && QFile::remove(file_of(name));
}

std::vector<core::PaperSize> papers_of(const std::string& target) {
    const auto standard = core::standard_papers();
    std::vector<core::PaperSize> out(standard.begin(), standard.end());
    if (const std::optional<Plotter> p = find_plotter(target)) {
        out.insert(out.end(), p->papers.begin(), p->papers.end());
    }
    return out;
}

std::vector<std::string> plot_targets() {
    std::vector<std::string> out;
    for (const Plotter& p : plotters()) {
        out.push_back(p.name);
    }
    for (const QPrinterInfo& pi : QPrinterInfo::availablePrinters()) {
        std::string name = pi.printerName().toStdString();
        if (std::find(out.begin(), out.end(), name) == out.end()) { // a plotter can have the printer's name
            out.push_back(std::move(name));
        }
    }
    return out;
}

bool edit_plotter(QWidget* parent, Plotter& plotter, bool is_new) {
    const bool pdf = plotter.name == "PDF" && !is_new;
    QDialog dlg(parent);
    dlg.setObjectName(QStringLiteral("PlotterDialog"));
    dlg.setWindowTitle(is_new ? Text::tr("New Plotter") : Text::tr("Plotter - %1").arg(QString::fromStdString(plotter.name)));
    auto* outer = new QVBoxLayout(&dlg);
    auto* form = new QFormLayout;
    outer->addLayout(form);
    auto* name = new QLineEdit(is_new ? QString() : QString::fromStdString(plotter.name), &dlg);
    name->setObjectName(QStringLiteral("PlotterName"));
    name->setEnabled(is_new);
    form->addRow(Text::tr("Name"), name);
    auto* device = new QComboBox(&dlg);
    device->setObjectName(QStringLiteral("PlotterDevice"));
    device->addItem(Text::tr("PDF File…"), QStringLiteral("PDF"));
    for (const QPrinterInfo& pi : QPrinterInfo::availablePrinters()) {
        device->addItem(pi.printerName(), pi.printerName());
    }
    const QString now = QString::fromStdString(plotter.device);
    if (device->findData(now) < 0) {
        device->addItem(Text::tr("%1 (missing)").arg(now), now);
    }
    device->setCurrentIndex(device->findData(now));
    device->setEnabled(!pdf);
    form->addRow(Text::tr("Plots to"), device);

    outer->addWidget(new QLabel(Text::tr("Paper sizes of its own, in millimeters:"), &dlg));
    auto* table = new QTableWidget(0, 3, &dlg);
    table->setObjectName(QStringLiteral("PlotterPapers"));
    table->setHorizontalHeaderLabels({Text::tr("Name"), Text::tr("Width"), Text::tr("Height")});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    outer->addWidget(table, 1);
    const auto add_row = [table](const QString& n, double w, double h) {
        const int r = table->rowCount();
        table->insertRow(r);
        table->setItem(r, 0, new QTableWidgetItem(n));
        for (int c = 1; c <= 2; ++c) {
            auto* box = new QDoubleSpinBox(table);
            box->setRange(10.0, kLargestPaper);
            box->setDecimals(1);
            box->setValue(c == 1 ? w : h);
            table->setCellWidget(r, c, box);
        }
        return r;
    };
    for (const core::PaperSize& p : plotter.papers) {
        add_row(QString::fromStdString(p.name), p.long_mm, p.short_mm);
    }
    auto* row = new QHBoxLayout;
    auto* add = new QPushButton(Text::tr("Add"), &dlg);
    auto* remove = new QPushButton(Text::tr("Remove"), &dlg);
    row->addWidget(add);
    row->addWidget(remove);
    row->addStretch(1);
    outer->addLayout(row);
    QObject::connect(add, &QPushButton::clicked, &dlg, [table, add_row] {
        const int r = add_row(Text::tr("Custom %1").arg(table->rowCount() + 1), 1000.0, 500.0);
        table->setCurrentCell(r, 0);
        table->editItem(table->item(r, 0));
    });
    QObject::connect(remove, &QPushButton::clicked, &dlg, [table] {
        if (table->currentRow() >= 0) {
            table->removeRow(table->currentRow());
        }
    });

    auto* more = new QFormLayout;
    outer->addLayout(more);
    // What a machine measures wrong: a line meant to be 100 mm long that plots 99.5.
    const auto correct = [&](double factor) {
        auto* box = new QDoubleSpinBox(&dlg);
        box->setRange(50.0, 200.0);
        box->setDecimals(3);
        box->setSuffix(QStringLiteral(" %"));
        box->setValue(factor * 100.0);
        box->setToolTip(Text::tr("A line of 100 mm that plots 99.5 mm long needs 100.503 %."));
        return box;
    };
    auto* scale_x = correct(plotter.scale_x);
    auto* scale_y = correct(plotter.scale_y);
    more->addRow(Text::tr("Correct the width by"), scale_x);
    more->addRow(Text::tr("Correct the height by"), scale_y);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    outer->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
        Plotter p = plotter;
        p.name = name->text().trimmed().toStdString();
        p.device = device->currentData().toString().toStdString();
        p.scale_x = scale_x->value() / 100.0;
        p.scale_y = scale_y->value() / 100.0;
        p.papers.clear();
        for (int r = 0; r < table->rowCount(); ++r) {
            const double w = qobject_cast<QDoubleSpinBox*>(table->cellWidget(r, 1))->value();
            const double h = qobject_cast<QDoubleSpinBox*>(table->cellWidget(r, 2))->value();
            core::PaperSize size{table->item(r, 0)->text().trimmed().toStdString(), std::max(w, h), std::min(w, h)};
            const auto standard = core::standard_papers();
            const auto same = [&](const core::PaperSize& o) { return o.name == size.name; };
            if (size.name.empty() || std::any_of(p.papers.begin(), p.papers.end(), same) ||
                std::any_of(standard.begin(), standard.end(), same)) {
                QMessageBox::warning(&dlg, dlg.windowTitle(), Text::tr("Each paper size needs a name of its own."));
                table->setCurrentCell(r, 0);
                return;
            }
            p.papers.push_back(std::move(size));
        }
        if (is_new && find_plotter(p.name)) {
            QMessageBox::warning(&dlg, dlg.windowTitle(),
                                 Text::tr("There is already a plotter named %1.").arg(QString::fromStdString(p.name)));
            return;
        }
        QString error;
        if (!save_plotter(p, error)) {
            QMessageBox::warning(&dlg, dlg.windowTitle(), error);
            return;
        }
        plotter = std::move(p);
        dlg.accept();
    });
    dlg.resize(460, 440);
    return dlg.exec() == QDialog::Accepted;
}

void open_plotter_manager(QWidget* parent) {
    auto* dlg = new QDialog(parent);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setObjectName(QStringLiteral("PlotterManager"));
    dlg->setWindowTitle(Text::tr("Plotter Manager"));
    auto* outer = new QVBoxLayout(dlg);
    auto* about = new QLabel(Text::tr("A plotter is a printer, or PDF files, with paper sizes of its own. Choose it under "
                                      "Printer/plotter in the Plot window. Paper sizes added to PDF are there for every PDF."),
                             dlg);
    about->setWordWrap(true);
    outer->addWidget(about);
    auto* body = new QHBoxLayout;
    outer->addLayout(body, 1);
    auto* list = new QListWidget(dlg);
    body->addWidget(list, 1);
    auto* side = new QVBoxLayout;
    body->addLayout(side);
    const auto button = [&](const QString& text) {
        auto* b = new QPushButton(text, dlg);
        side->addWidget(b);
        return b;
    };
    auto* add = button(Text::tr("New..."));
    auto* edit = button(Text::tr("Edit..."));
    auto* copy = button(Text::tr("Copy..."));
    auto* remove = button(Text::tr("Delete"));
    side->addStretch(1);
    auto* close = button(Text::tr("Close"));
    const auto refill = [list](const std::string& keep) {
        list->clear();
        for (const Plotter& p : plotters()) {
            auto* item = new QListWidgetItem(QString::fromStdString(p.name), list);
            if (p.name == keep) {
                list->setCurrentItem(item);
            }
        }
        if (list->currentItem() == nullptr) {
            list->setCurrentRow(0);
        }
    };
    const auto chosen = [list] {
        return list->currentItem() == nullptr ? std::nullopt : find_plotter(list->currentItem()->text().toStdString());
    };
    QObject::connect(list, &QListWidget::currentItemChanged, dlg, [remove](QListWidgetItem* item) {
        remove->setEnabled(item != nullptr && item->text() != QLatin1String("PDF"));
    });
    QObject::connect(add, &QPushButton::clicked, dlg, [dlg, refill] {
        Plotter p;
        p.name.clear();
        if (edit_plotter(dlg, p, true)) {
            refill(p.name);
        }
    });
    QObject::connect(copy, &QPushButton::clicked, dlg, [dlg, refill, chosen] {
        if (std::optional<Plotter> p = chosen(); p && edit_plotter(dlg, *p, true)) {
            refill(p->name);
        }
    });
    QObject::connect(edit, &QPushButton::clicked, dlg, [dlg, refill, chosen] {
        if (std::optional<Plotter> p = chosen(); p && edit_plotter(dlg, *p, false)) {
            refill(p->name);
        }
    });
    QObject::connect(list, &QListWidget::itemDoubleClicked, edit, &QPushButton::click);
    QObject::connect(remove, &QPushButton::clicked, dlg, [dlg, refill, chosen] {
        const std::optional<Plotter> p = chosen();
        if (p && QMessageBox::question(dlg, dlg->windowTitle(),
                                       Text::tr("Delete the plotter %1?").arg(QString::fromStdString(p->name))) == QMessageBox::Yes) {
            (void)remove_plotter(p->name);
            refill({});
        }
    });
    QObject::connect(close, &QPushButton::clicked, dlg, &QDialog::close);
    refill("PDF");
    dlg->resize(460, 320);
    dlg->show();
}

} // namespace musacad::ui
