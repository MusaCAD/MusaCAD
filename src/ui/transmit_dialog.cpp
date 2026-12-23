// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// ETRANSMIT: the window that lists what a drawing uses and packs it.

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStringList>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "musacad/core/io/transmit.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

namespace io = core::io;

void MainWindow::open_transmit() {
    // The saved file is what is packed.
    const std::uint64_t id = viewport_->active_document_id();
    bool changed = false;
    for (const core::DocumentInfo& d : viewport_->documents()) {
        changed = changed || (d.id == id && d.dirty);
    }
    if (changed || active_doc_path().isEmpty()) {
        if (QMessageBox::question(this, QStringLiteral("eTransmit"),
                                  QStringLiteral("The drawing is packed as it is saved. Save it now?"),
                                  QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save) != QMessageBox::Save) {
            return;
        }
        file_save();
        if (!pump_with_progress(QStringLiteral("Saving…"),
                                [this] {
                                    if (viewport_->saves_handled() < saves_submitted_ || active_doc_path().isEmpty()) {
                                        return false;
                                    }
                                    for (const core::DocumentInfo& d : viewport_->documents()) {
                                        if (d.id == viewport_->active_document_id() && d.dirty) {
                                            return false;
                                        }
                                    }
                                    return true;
                                },
                                active_doc_path().isEmpty() ? 2'000 : 60'000)) {
            return; // cancelled, or the save said why it failed
        }
    }
    const QString path = active_doc_path();
    const QString name = QFileInfo(path).completeBaseName();

    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("transmitDialog"));
    dlg.setWindowTitle(QStringLiteral("eTransmit – %1").arg(QFileInfo(path).fileName()));
    dlg.resize(680, 420);
    auto* outer = new QVBoxLayout(&dlg);
    auto* tree = new QTreeWidget(&dlg);
    tree->setObjectName(QStringLiteral("transmitFiles"));
    tree->setHeaderLabels({QStringLiteral("File"), QStringLiteral("Type"), QStringLiteral("Used by"), QStringLiteral("Location")});
    tree->setRootIsDecorated(false);
    outer->addWidget(tree, 1);
    auto* status = new QLabel(&dlg);
    status->setWordWrap(true);
    outer->addWidget(status);
    auto* fonts = new QLabel(&dlg);
    fonts->setWordWrap(true);
    outer->addWidget(fonts);

    QSettings settings;
    settings.beginGroup(QStringLiteral("transmit"));
    auto* bind = new QCheckBox(QStringLiteral("Bind the references: make them part of the drawing"), &dlg);
    bind->setChecked(settings.value(QStringLiteral("bind"), false).toBool());
    outer->addWidget(bind);
    auto* row = new QHBoxLayout;
    auto* dxf = new QCheckBox(QStringLiteral("Add a DXF copy of the drawing:"), &dlg);
    dxf->setChecked(settings.value(QStringLiteral("dxf"), false).toBool());
    row->addWidget(dxf);
    auto* version = new QComboBox(&dlg);
    version->addItems({QStringLiteral("AutoCAD 2000"), QStringLiteral("AutoCAD R12")});
    version->setCurrentIndex(settings.value(QStringLiteral("r12"), false).toBool() ? 1 : 0);
    row->addWidget(version);
    row->addStretch(1);
    outer->addLayout(row);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    QPushButton* zip = buttons->addButton(QStringLiteral("Save as ZIP…"), QDialogButtonBox::ActionRole);
    QPushButton* folder = buttons->addButton(QStringLiteral("Save to Folder…"), QDialogButtonBox::ActionRole);
    zip->setDefault(true);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    const auto options = [&] {
        io::TransmitOptions o;
        o.bind = bind->isChecked();
        o.dxf = dxf->isChecked();
        o.dxf_version = version->currentIndex() == 1 ? io::DxfVersion::R12 : io::DxfVersion::R2000;
        return o;
    };
    const auto refresh = [&] {
        version->setEnabled(dxf->isChecked());
        tree->clear();
        io::TransmitPackage package;
        const io::IoResult r = io::transmit_files(path.toStdString(), options(), package);
        zip->setEnabled(r.ok);
        folder->setEnabled(r.ok);
        if (!r.ok) {
            status->setText(QString::fromStdString(r.message));
            return;
        }
        for (const io::TransmitFile& f : package.files) {
            const char* kind = f.kind == io::TransmitFile::Kind::Drawing     ? "Drawing"
                               : f.kind == io::TransmitFile::Kind::Reference ? "Reference"
                               : f.kind == io::TransmitFile::Kind::Image     ? "Image"
                                                                             : "Data link";
            const QString where = QString::fromStdString(f.path);
            auto* item = new QTreeWidgetItem(tree, {QString::fromStdString(f.name), QString::fromLatin1(kind),
                                                    QString::fromStdString(f.used_by),
                                                    f.missing ? QStringLiteral("Missing: %1").arg(where)
                                                              : QDir::toNativeSeparators(where)});
            if (f.missing) {
                for (int c = 0; c < 4; ++c) {
                    item->setForeground(c, QColor(0xE0, 0x6C, 0x6C));
                }
            }
        }
        for (int c = 0; c < 3; ++c) {
            tree->resizeColumnToContents(c);
        }
        const std::size_t missing = package.missing();
        status->setText(missing == 0 ? QStringLiteral("%1 file(s), none missing.").arg(package.files.size())
                                     : QStringLiteral("%1 of %2 files are missing and cannot be packed.")
                                           .arg(missing)
                                           .arg(package.files.size()));
        QStringList names;
        for (const std::string& f : package.fonts) {
            names << QString::fromStdString(f);
        }
        fonts->setVisible(!names.isEmpty());
        fonts->setText(QStringLiteral("Fonts used (not packed): %1").arg(names.join(QStringLiteral(", "))));
    };
    connect(bind, &QCheckBox::toggled, &dlg, refresh);
    connect(dxf, &QCheckBox::toggled, &dlg, refresh);
    refresh();

    const auto pack = [&](const QString& to, bool overwrite) {
        io::TransmitOptions o = options();
        o.overwrite = overwrite;
        const io::IoResult r = io::transmit(path.toStdString(), to.toStdString(), o);
        if (!r.ok) {
            QMessageBox::warning(&dlg, QStringLiteral("eTransmit"), QString::fromStdString(r.message));
            return;
        }
        settings.setValue(QStringLiteral("bind"), o.bind);
        settings.setValue(QStringLiteral("dxf"), o.dxf);
        settings.setValue(QStringLiteral("r12"), o.dxf_version == io::DxfVersion::R12);
        command_widget_->append_line(r.message);
        dlg.accept();
    };
    connect(zip, &QPushButton::clicked, &dlg, [&] {
        const QString to = QFileDialog::getSaveFileName(&dlg, QStringLiteral("Save Package As"),
                                                        suggested_save_name(QStringLiteral(".zip")),
                                                        QStringLiteral("ZIP file (*.zip)"));
        if (!to.isEmpty()) {
            pack(save_path_with_extension(to, QStringLiteral(".zip")), true);
        }
    });
    connect(folder, &QPushButton::clicked, &dlg, [&] {
        const QString in = QFileDialog::getExistingDirectory(&dlg, QStringLiteral("Folder to Put the Package In"));
        if (in.isEmpty()) {
            return;
        }
        // A folder of its own, named after the drawing.
        QString to = QDir(in).filePath(name);
        for (int n = 2; QFileInfo::exists(to); ++n) {
            to = QDir(in).filePath(QStringLiteral("%1-%2").arg(name).arg(n));
        }
        pack(to, false);
    });
    dlg.exec();
}

} // namespace musacad::ui
