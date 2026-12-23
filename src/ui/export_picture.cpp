// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// PNGOUT, JPGOUT, SVGOUT and Export > Image / SVG: the drawing as a picture. The page is
// painted by the plot renderer, so it shows what the PDF shows.

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QSettings>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "musacad/core/geometry_engine.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/ui/image_export.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

bool MainWindow::picture_area(const PlotSpec& spec, core::Vec2& amin, core::Vec2& amax) {
    engine_->consume_snapshot();
    const core::RenderSnapshot& live = engine_->snapshot();
    if (spec.area == PlotSpec::Area::Window) {
        amin = spec.win_min;
        amax = spec.win_max;
    } else if (spec.area == PlotSpec::Area::Display) {
        viewport_->view_world_rect(amin, amax);
    } else if (live.has_bounds) {
        amin = live.bounds_min;
        amax = live.bounds_max;
        // Room for the outermost lines' width.
        const double room = 0.01 * std::max(amax.x - amin.x, amax.y - amin.y);
        amin = amin - core::Vec2{room, room};
        amax = amax + core::Vec2{room, room};
    } else {
        return false;
    }
    return true;
}

bool MainWindow::write_picture(const QString& path, PictureFormat format, PlotSpec spec, double dpi,
                               std::string& error) {
    core::Vec2 amin;
    core::Vec2 amax;
    if (!prepare_plot(spec, amin, amax)) {
        error = "there is nothing to export";
        return false;
    }
    const core::RenderSnapshot& snap = engine_->plot_snapshot();
    QString unused;
    run_with_progress(
        QStringLiteral("Exporting…"),
        [&](QString&) { return write_plot_picture(path.toStdString(), format, snap, spec, amin, amax, dpi, error); },
        unused);
    return error.empty();
}

void MainWindow::export_picture(PictureFormat format) {
    const bool svg = format == PictureFormat::Svg;
    const QString title = svg ? QStringLiteral("Export SVG") : QStringLiteral("Export Image");
    // A layout exports its sheet, 1:1; the model an area the window asks for.
    PlotSpec spec = current_plot_seed();
    engine_->consume_snapshot();
    const bool sheet = engine_->snapshot().active_space != 0;
    if (!sheet && !engine_->snapshot().has_bounds) {
        command_widget_->append_line(title.toStdString() + ": the drawing is empty.");
        return;
    }

    QSettings settings;
    settings.beginGroup(QStringLiteral("export_picture"));
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("ExportPictureDialog"));
    dlg.setWindowTitle(title);
    auto* outer = new QVBoxLayout(&dlg);
    auto* form = new QFormLayout;
    outer->addLayout(form);
    auto* kind = new QComboBox(&dlg);
    kind->addItem(QStringLiteral("PNG"), static_cast<int>(PictureFormat::Png));
    kind->addItem(QStringLiteral("JPEG"), static_cast<int>(PictureFormat::Jpeg));
    kind->setCurrentIndex(format == PictureFormat::Jpeg ? 1 : 0);
    if (svg) {
        kind->hide();
    } else {
        form->addRow(QStringLiteral("Format"), kind);
    }
    auto* area = new QComboBox(&dlg);
    if (sheet) {
        area->addItem(QStringLiteral("Layout"), static_cast<int>(PlotSpec::Area::Window));
        area->setEnabled(false);
    } else {
        area->addItem(QStringLiteral("Extents"), static_cast<int>(PlotSpec::Area::Extents));
        area->addItem(QStringLiteral("Display"), static_cast<int>(PlotSpec::Area::Display));
        if (spec.area == PlotSpec::Area::Window) {
            area->addItem(QStringLiteral("Last plot window"), static_cast<int>(PlotSpec::Area::Window));
        }
    }
    form->addRow(QStringLiteral("Area"), area);
    auto* width_mm = new QDoubleSpinBox(&dlg);
    width_mm->setRange(1.0, 10000.0);
    width_mm->setDecimals(1);
    width_mm->setSuffix(QStringLiteral(" mm"));
    width_mm->setValue(sheet ? spec.paper_w_mm : settings.value(QStringLiteral("width_mm"), 200.0).toDouble());
    width_mm->setEnabled(!sheet);
    form->addRow(QStringLiteral("Width"), width_mm);
    auto* dpi = new QSpinBox(&dlg);
    dpi->setRange(10, 4800);
    dpi->setSuffix(QStringLiteral(" dpi"));
    dpi->setValue(settings.value(QStringLiteral("dpi"), 300).toInt());
    if (svg) {
        dpi->hide();
    } else {
        form->addRow(QStringLiteral("Resolution"), dpi);
    }
    auto* background = new QComboBox(&dlg);
    background->addItems({QStringLiteral("White"), QStringLiteral("Dark"), QStringLiteral("Transparent")});
    background->setCurrentIndex(std::clamp(settings.value(QStringLiteral("background"), 0).toInt(), 0, 2));
    form->addRow(QStringLiteral("Background"), background);
    auto* size = new QLabel(&dlg);
    form->addRow(QStringLiteral("Size"), size);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dlg);
    QPushButton* go = buttons->addButton(QStringLiteral("Export…"), QDialogButtonBox::AcceptRole);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    // The page the choices make, and its size as text.
    const auto page = [&](PlotSpec& s) {
        s.background = static_cast<PlotSpec::Background>(background->currentIndex());
        if (sheet) {
            return true;
        }
        s.area = static_cast<PlotSpec::Area>(area->currentData().toInt());
        core::Vec2 amin;
        core::Vec2 amax;
        if (!picture_area(s, amin, amax)) {
            return false;
        }
        s.area = PlotSpec::Area::Window; // the area as it is now, with its margin
        s.win_min = amin;
        s.win_max = amax;
        fit_page_to_area(s, amin, amax, width_mm->value());
        return true;
    };
    const auto refresh = [&] {
        PlotSpec s = spec;
        const bool jpeg = !svg && kind->currentData().toInt() == static_cast<int>(PictureFormat::Jpeg);
        const bool ok = page(s) && !(jpeg && s.background == PlotSpec::Background::Transparent);
        go->setEnabled(ok);
        QString text = QStringLiteral("%1 × %2 mm").arg(s.paper_w_mm, 0, 'f', 1).arg(s.paper_h_mm, 0, 'f', 1);
        if (!svg) {
            const PixelSize px = picture_pixels(s.paper_w_mm, s.paper_h_mm, dpi->value());
            text = QStringLiteral("%1 × %2 pixels").arg(px.width).arg(px.height);
        }
        size->setText(jpeg && s.background == PlotSpec::Background::Transparent
                          ? QStringLiteral("JPEG has no transparent background")
                          : text);
    };
    connect(kind, &QComboBox::currentIndexChanged, &dlg, refresh);
    connect(area, &QComboBox::currentIndexChanged, &dlg, refresh);
    connect(background, &QComboBox::currentIndexChanged, &dlg, refresh);
    connect(width_mm, &QDoubleSpinBox::valueChanged, &dlg, refresh);
    connect(dpi, &QSpinBox::valueChanged, &dlg, refresh);
    refresh();
    if (dlg.exec() != QDialog::Accepted || !page(spec)) {
        return;
    }
    if (!sheet) {
        settings.setValue(QStringLiteral("width_mm"), width_mm->value());
    }
    if (!svg) {
        settings.setValue(QStringLiteral("dpi"), dpi->value());
        format = static_cast<PictureFormat>(kind->currentData().toInt());
    }
    settings.setValue(QStringLiteral("background"), background->currentIndex());

    const QString ext = svg                               ? QStringLiteral(".svg")
                        : format == PictureFormat::Jpeg ? QStringLiteral(".jpg")
                                                          : QStringLiteral(".png");
    const QString filter = svg                               ? QStringLiteral("SVG (*.svg)")
                           : format == PictureFormat::Jpeg ? QStringLiteral("JPEG (*.jpg *.jpeg)")
                                                             : QStringLiteral("PNG (*.png)");
    QString path = QFileDialog::getSaveFileName(this, title, suggested_save_name(ext), filter);
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QStringLiteral(".jpeg"), Qt::CaseInsensitive)) {
        path = save_path_with_extension(path, ext);
    }
    std::string error;
    if (!write_picture(path, format, spec, dpi->value(), error)) {
        QMessageBox::warning(this, title, QString::fromStdString(error));
        return;
    }
    command_widget_->append_line("Exported " + path.toStdString() + ".");
}

} // namespace musacad::ui
