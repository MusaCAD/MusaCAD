// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The window self-test of PUBLISH, SMARTPLOT and the plotters.

#include <array>
#include <cmath>
#include <cstdio>
#include <thread>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGroupBox>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/ui/batch_plot_dialog.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/plot_dialog.hpp"
#include "musacad/ui/plotters.hpp"

namespace musacad::ui {

namespace {

void outline(core::GeometryStore& s, double x, double y, double w, double h) {
    const std::array<core::Vec2, 4> v{{{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}};
    s.add_polyline(v, true);
}

} // namespace

bool MainWindow::selftest_batch_plot() {
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] publish %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const QTemporaryDir folder;
    const QDir files(folder.path());
    set_plotters_folder(files.filePath(QStringLiteral("plotters")));

    // Two A3 sheets at 1:10 and an A4 at 1:1 beside them, and a layer that does not plot.
    core::GeometryStore store;
    core::DrawingUnits units;
    units.insunits = 4;
    store.set_units(units);
    outline(store, 0, 0, 4200, 2970);
    outline(store, 5000, 0, 4200, 2970);
    outline(store, 10000, 0, 297, 210);
    core::Layer hidden;
    hidden.name = "Notes";
    hidden.plot = false;
    core::EntityProps on_hidden;
    on_hidden.layer = store.add_layer(hidden);
    store.add_line({100, 100}, {900, 900}, on_hidden);
    const auto drawing = std::make_shared<PlotDrawing>(store, "Set", "", "");

    const BatchPlotDialog::Progress at_once = [](const QString&, const std::function<bool(QString&)>& work, QString& error) { return work(error); };
    BatchPlotDialog dlg(drawing, PlotSpec{}, true, {}, at_once, this);
    auto* list = dlg.findChild<QTreeWidget*>(QStringLiteral("PublishSheets"));
    auto* smart = dlg.findChild<QGroupBox*>(QStringLiteral("PublishSmart"));
    check(list != nullptr && smart != nullptr && list->topLevelItemCount() == 3, "lists the sheets found by their frames");
    if (list == nullptr || smart == nullptr || list->topLevelItemCount() != 3) {
        set_plotters_folder({});
        return false;
    }
    std::vector<PlotSheet> sheets = dlg.sheets();
    check(sheets[0].spec.paper == "ISO A3" && !sheets[0].spec.fit && std::abs(sheets[0].spec.scale_num - 0.1) < 1e-9 &&
              sheets[2].spec.paper == "ISO A4" && list->topLevelItem(0)->text(4) == QLatin1String("1:10") &&
              list->topLevelItem(2)->text(4) == QLatin1String("1:1"),
          "each sheet has its own paper and scale");
    list->topLevelItem(1)->setCheckState(0, Qt::Unchecked);
    list->topLevelItem(0)->setText(0, QStringLiteral("Plan/A"));
    sheets = dlg.sheets();
    check(sheets.size() == 2 && sheets[0].name == "Plan/A", "plots what is ticked, by the names given");

    QString error;
    PlotJob job;
    job.path = files.filePath(QStringLiteral("set.pdf")).toStdString();
    check(plot_sheets(sheets, job, {}, error) == 2 && error.isEmpty() && QFileInfo(files.filePath(QStringLiteral("set.pdf"))).size() > 500,
          "writes one PDF");
    job.to = PlotJob::To::PdfEach;
    job.path = folder.path().toStdString();
    sheets[1].name = "plan_a"; // the same file, on a system that does not tell upper case from lower
    check(plot_sheets(sheets, job, {}, error) == 2 && QFileInfo::exists(files.filePath(QStringLiteral("Plan_A.pdf"))) &&
              QFileInfo::exists(files.filePath(QStringLiteral("plan_a (2).pdf"))),
          "writes a PDF for each sheet, no two to one file");
    job.path = files.filePath(QStringLiteral("no such folder/x.pdf")).toStdString();
    job.to = PlotJob::To::OnePdf;
    check(plot_sheets(sheets, job, {}, error) == 0 && !error.isEmpty(), "says when the file cannot be written");
    error.clear();
    job.path = files.filePath(QStringLiteral("part.pdf")).toStdString();
    check(plot_sheets(sheets, job, [](std::size_t i) { return i == 0; }, error) == 1, "stops when asked to");

    const core::RenderSnapshot& snap = drawing->snapshot(0, 0.1);
    check(snap.line_vertices.size() == 24, "leaves out the layers that do not plot");

    // Without the search: the model to its extents. With a drawing added: its sheets as well.
    const QString second = files.filePath(QStringLiteral("second.musa"));
    const bool saved = core::io::save_native(core::io::document_from_store(store), second.toStdString()).ok;
    dlg.add_drawings({second, second});
    check(saved && list->topLevelItemCount() == 6, "takes the sheets of other drawings, each drawing once");
    smart->setChecked(false);
    check(list->topLevelItemCount() == 2 && list->topLevelItem(0)->text(2) == QLatin1String("Model"),
          "lists the model and the layouts without the search");

    // The same drawing in the window, through the engine's copy.
    engine_->submit(core::OpenDocumentCommand{second.toStdString(), false, true, {}});
    for (int i = 0; i < 1500; ++i) {
        QCoreApplication::processEvents();
        engine_->consume_snapshot();
        if (engine_->snapshot().line_vertices.size() == 26) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const std::shared_ptr<PlotDrawing> copy = plot_drawing();
    check(copy != nullptr && copy->name() == "second" && frame_sheets(copy, PlotSpec{}, {}).size() == 3,
          "plots from a copy of the drawing in the window");
    engine_->submit(core::CloseDocumentCommand{engine_->snapshot().active_document_id});

    // A plotter: its paper sizes, in the Plot window and in the search.
    Plotter wide;
    wide.name = "Wide";
    wide.papers = {{"Roll 2000", 2000.0, 500.0}};
    wide.paper = "Roll 2000";
    wide.scale_x = 1.005;
    check(save_plotter(wide, error) && find_plotter("Wide") == wide && papers_of("Wide").size() == core::standard_papers().size() + 1 &&
              papers_of("PDF").size() == core::standard_papers().size(),
          "keeps a plotter with its paper sizes");
    Plotter bad;
    bad.name = "../bad";
    check(!save_plotter(bad, error) && !find_plotter("../bad"), "takes no plotter name that is a path");
    PlotDialog plot(PlotSpec{}, plot_targets(), {}, this);
    PlotSpec spec;
    spec.target = "Wide";
    spec.paper = "Roll 2000";
    spec.paper_w_mm = 2000.0;
    spec.paper_h_mm = 500.0;
    plot.set_spec(spec);
    check(plot.spec().target == "Wide" && plot.spec().paper == "Roll 2000" && plot.spec().paper_w_mm == 2000.0,
          "offers the plotter's sizes in the Plot window");
    spec.target = "PDF";
    spec.paper = "Odd";
    spec.paper_w_mm = 321.0;
    spec.paper_h_mm = 123.0;
    plot.set_spec(spec);
    check(plot.spec().paper == "Odd" && plot.spec().paper_h_mm == 123.0, "keeps a paper size it does not know");
    check(remove_plotter("Wide") && !find_plotter("Wide") && find_plotter("PDF"), "deletes a plotter");
    set_plotters_folder({});
    return all;
}

} // namespace musacad::ui
