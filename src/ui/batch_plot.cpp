// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// PUBLISH and SMARTPLOT without their window: the sheets of a drawing, and plotting a list of
// them.

#include "musacad/ui/batch_plot.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <set>

#include <QDir>
#include <QFileInfo>
#include <QPageSize>
#include <QPainter>
#include <QPrinter>
#include <QPrinterInfo>
#include <QTemporaryDir>

#include "musacad/core/io/document.hpp"
#include "musacad/core/io/drawing_kind.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/object_fields.hpp"
#include "musacad/core/scene_snapshot.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/ui/dwg_converter.hpp"
#include "musacad/ui/qt_font_engine.hpp"
#include "musacad/ui/qt_image_decoder.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {

const QtFontEngine& fonts() {
    static const auto* engine = new QtFontEngine; // kept to the end: its fonts need the application
    return *engine;
}

const QtImageDecoder& decoder() {
    static const QtImageDecoder d;
    return d;
}

/// The fields of the drawing being plotted, and those of the one on the screen again after.
class DrawingFields {
public:
    DrawingFields() : before_(core::text::field_context()) {}
    ~DrawingFields() { core::text::set_field_context(std::move(before_)); }
    DrawingFields(const DrawingFields&) = delete;
    DrawingFields& operator=(const DrawingFields&) = delete;

private:
    core::text::FieldContext before_;
};

std::string number(std::size_t n, std::size_t of) {
    std::string s = std::to_string(n);
    const std::size_t digits = std::max<std::size_t>(2, std::to_string(of).size());
    return s.size() < digits ? std::string(digits - s.size(), '0') + s : s;
}

} // namespace

PlotDrawing::PlotDrawing(core::GeometryStore store, std::string name, std::string path, std::string folder)
    : store_(std::move(store)), name_(std::move(name)), path_(std::move(path)) {
    store_.set_font_engine(&fonts());
    store_.set_image_decoder(&decoder());
    core::hide_unplotted(store_);
    images_ = make_store_image_source(store_, &decoder(), folder);
}

std::shared_ptr<PlotDrawing> PlotDrawing::load(const QString& path, QString& error) {
    core::io::Document doc;
    core::io::IoResult r;
    const std::string file = path.toStdString();
    const QFileInfo info(path);
    switch (core::io::drawing_kind(file)) {
    case core::io::DrawingKind::Musa:
        r = core::io::load_native(file, doc);
        break;
    case core::io::DrawingKind::Dxf:
        r = core::io::load_dxf(file, doc);
        break;
    case core::io::DrawingKind::Dwg: {
        const DwgConverter converter = DwgConverter::discover();
        if (!converter.available()) {
            error = DwgConverter::install_hint();
            return nullptr;
        }
        const QTemporaryDir folder;
        const QString dxf = QDir(folder.path()).filePath(QStringLiteral("drawing.dxf"));
        if (!folder.isValid() || !converter.to_dxf(path, dxf, error)) {
            return nullptr;
        }
        r = core::io::load_dxf(dxf.toStdString(), doc, info.absolutePath().toStdString());
        break;
    }
    }
    if (!r.ok) {
        error = shown(r.message);
        return nullptr;
    }
    core::GeometryStore store;
    store.set_font_engine(&fonts());
    store.set_image_decoder(&decoder());
    core::io::populate_store(store, doc);
    return std::make_shared<PlotDrawing>(std::move(store), info.completeBaseName().toStdString(), file,
                                         info.absolutePath().toStdString());
}

const core::RenderSnapshot& PlotDrawing::snapshot(std::uint8_t space, double tolerance) {
    // One a little finer than asked for is as good, one far finer only slower to plot.
    if (space_ != space || tolerance_ > tolerance * 1.001 || tolerance_ < tolerance * 0.2) {
        store_.set_active_space(space);
        core::text::set_field_context(core::text::field_context_of(store_, kernel_, path_));
        snapshot_.want_texts = true;
        core::build_render_snapshot(store_, kernel_, snapshot_, tolerance, store_.ltscale());
        space_ = space;
        tolerance_ = tolerance;
    }
    return snapshot_;
}

bool sheet_area(const PlotSheet& sheet, core::Vec2& lo, core::Vec2& hi) {
    if (sheet.spec.area == PlotSpec::Area::Window) {
        lo = sheet.spec.win_min;
        hi = sheet.spec.win_max;
        return hi.x > lo.x && hi.y > lo.y;
    }
    const DrawingFields fields;
    const core::RenderSnapshot& snap = sheet.drawing->snapshot(sheet.space, core::kDefaultTessTolerance);
    lo = snap.bounds_min;
    hi = snap.bounds_max;
    return snap.has_bounds;
}

std::vector<PlotSheet> layout_sheets(const std::shared_ptr<PlotDrawing>& drawing, const PlotSpec& base, bool model) {
    std::vector<PlotSheet> out;
    if (model) {
        PlotSheet s;
        s.drawing = drawing;
        s.name = drawing->name() + "-Model";
        s.layout = "Model";
        s.spec = base;
        s.spec.area = PlotSpec::Area::Extents;
        core::Vec2 lo;
        core::Vec2 hi;
        if (sheet_area(s, lo, hi)) {
            const bool landscape = hi.x - lo.x >= hi.y - lo.y;
            if (landscape != s.spec.landscape) {
                s.spec.landscape = landscape;
                std::swap(s.spec.paper_w_mm, s.spec.paper_h_mm);
            }
            out.push_back(std::move(s));
        }
    }
    const DrawingFields fields;
    for (const core::Layout& l : drawing->store().layouts()) {
        if (!drawing->snapshot(l.id, core::kDefaultTessTolerance).has_bounds) {
            continue; // nothing on it: not a page
        }
        PlotSheet s;
        s.drawing = drawing;
        s.space = l.id;
        s.name = drawing->name() + "-" + l.name;
        s.layout = l.name;
        s.spec = base;
        const double longer = std::max(l.page.paper_w_mm, l.page.paper_h_mm);
        const double shorter = std::min(l.page.paper_w_mm, l.page.paper_h_mm);
        s.spec.paper = l.page.paper;
        s.spec.landscape = l.page.landscape;
        s.spec.paper_w_mm = l.page.landscape ? longer : shorter;
        s.spec.paper_h_mm = l.page.landscape ? shorter : longer;
        s.spec.area = PlotSpec::Area::Window;
        s.spec.win_min = {0.0, 0.0};
        s.spec.win_max = {s.spec.paper_w_mm, s.spec.paper_h_mm};
        s.spec.fit = false;
        s.spec.scale_num = 1.0;
        s.spec.scale_den = 1.0;
        s.spec.center = true;
        s.spec.off_x_mm = 0.0;
        s.spec.off_y_mm = 0.0;
        if (!l.page.name.empty()) { // it was given a page setup
            s.spec.plot_lineweights = l.page.plot_lineweights;
            s.spec.style = static_cast<PlotSpec::Style>(std::min<std::uint8_t>(l.page.style, 2));
            s.spec.style_table = l.page.style_table;
        }
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<PlotSheet> frame_sheets(const std::shared_ptr<PlotDrawing>& drawing, const PlotSpec& base,
                                    const FrameOptions& options) {
    const std::span<const core::PaperSize> papers =
        options.papers.empty() ? core::standard_papers() : std::span<const core::PaperSize>(options.papers);
    std::vector<std::pair<std::uint8_t, std::string>> spaces{{options.search.space, {}}};
    if (options.layouts) {
        for (const core::Layout& l : drawing->store().layouts()) {
            spaces.emplace_back(l.id, l.name);
        }
    }
    std::vector<PlotSheet> out;
    std::vector<core::PlotFrame> all;
    for (const auto& [space, layout] : spaces) {
        core::PlotFrameSearch search = options.search;
        search.space = space;
        std::vector<core::PlotFrame> frames = core::find_plot_frames(drawing->store(), search, papers);
        if (!layout.empty() && frames.size() < 2) {
            // A layout is a sheet itself; only one that holds several is taken apart.
            for (PlotSheet& s : layout_sheets(drawing, base, false)) {
                if (s.space == space) {
                    if (!frames.empty()) {
                        all.push_back(frames.front());
                        s.frame = std::move(frames.front());
                    }
                    out.push_back(std::move(s));
                }
            }
            continue;
        }
        for (core::PlotFrame& f : frames) {
            PlotSheet s;
            s.drawing = drawing;
            s.space = space;
            s.layout = layout.empty() ? "Model" : layout;
            s.spec = base;
            s.spec.area = PlotSpec::Area::Window;
            s.spec.win_min = f.lo;
            s.spec.win_max = f.hi;
            s.spec.center = true;
            s.spec.off_x_mm = 0.0;
            s.spec.off_y_mm = 0.0;
            const auto match = options.paper.empty() ? core::match_paper(f, drawing->store().units(), papers) : std::nullopt;
            if (match) {
                s.matched = true;
                s.spec.paper = match->paper.name;
                s.spec.landscape = match->landscape;
                s.spec.paper_w_mm = match->width_mm();
                s.spec.paper_h_mm = match->height_mm();
                s.spec.fit = false;
                s.spec.scale_num = match->mm_per_unit;
                s.spec.scale_den = 1.0;
                s.spec.off_x_mm = match->shift_mm;
            } else {
                const core::PaperSize* p = core::find_paper(options.paper.empty() ? base.paper : options.paper, papers);
                const double longer = p != nullptr ? p->long_mm : std::max(base.paper_w_mm, base.paper_h_mm);
                const double shorter = p != nullptr ? p->short_mm : std::min(base.paper_w_mm, base.paper_h_mm);
                s.spec.paper = p != nullptr ? p->name : base.paper;
                s.spec.landscape = f.width() >= f.height();
                s.spec.paper_w_mm = s.spec.landscape ? longer : shorter;
                s.spec.paper_h_mm = s.spec.landscape ? shorter : longer;
                s.spec.fit = true;
            }
            all.push_back(f);
            s.frame = std::move(f);
            out.push_back(std::move(s));
        }
    }
    const std::string tag = options.name_tag.empty() ? core::sheet_name_tag(all) : options.name_tag;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::string named = out[i].frame ? core::frame_attribute(*out[i].frame, tag) : std::string();
        if (!named.empty()) {
            out[i].name = named;
        } else if (out[i].name.empty()) { // a layout has its own
            out[i].name = drawing->name() + "-" + number(i + 1, out.size());
        }
    }
    return out;
}

std::vector<std::string> sheet_files(const std::vector<PlotSheet>& sheets, const std::string& folder) {
    std::vector<std::string> out;
    std::set<QString> used;
    for (const PlotSheet& s : sheets) {
        QString name = QString::fromStdString(s.name).simplified();
        for (QChar& c : name) {
            if (c.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(c)) {
                c = QLatin1Char('_'); // no file name on one system or another
            }
        }
        name = name.left(120);
        while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
            name.chop(1);
        }
        while (name.startsWith(QLatin1Char('.'))) {
            name.remove(0, 1); // not a hidden file
        }
        if (name.isEmpty()) {
            name = QStringLiteral("Sheet");
        }
        QString one = name;
        for (int i = 2; !used.insert(one.toLower()).second; ++i) {
            one = QStringLiteral("%1 (%2)").arg(name).arg(i);
        }
        out.push_back(QDir(QString::fromStdString(folder)).filePath(one + QStringLiteral(".pdf")).toStdString());
    }
    return out;
}

int plot_sheets(const std::vector<PlotSheet>& sheets, const PlotJob& job, const std::function<bool(std::size_t)>& step,
                QString& error) {
    const DrawingFields fields;
    const std::vector<std::string> files =
        job.to == PlotJob::To::PdfEach ? sheet_files(sheets, job.path) : std::vector<std::string>{};
    std::unique_ptr<PdfBook> book;
    if (job.to == PlotJob::To::OnePdf) {
        book = std::make_unique<PdfBook>(job.path);
    }
    QPrinterInfo printer;
    std::unique_ptr<QPrinter> device;
    std::unique_ptr<QPainter> painter;
    QSizeF loaded;
    if (job.to == PlotJob::To::Printer) {
        printer = QPrinterInfo::printerInfo(QString::fromStdString(job.printer));
        if (printer.isNull()) {
            error = Text::tr("Printer not found: ") + QString::fromStdString(job.printer);
            return 0;
        }
    }
    int done = 0;
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        if (step && !step(i)) {
            break;
        }
        const PlotSheet& s = sheets[i];
        core::Vec2 lo;
        core::Vec2 hi;
        if (!sheet_area(s, lo, hi)) {
            continue; // an empty model has no page
        }
        const core::RenderSnapshot& snap =
            s.drawing->snapshot(s.space, plot_tolerance(lo, hi, s.spec.paper_w_mm, s.spec.paper_h_mm));
        if (book != nullptr) {
            book->add_page(snap, s.spec, lo, hi, s.drawing->images());
        } else if (job.to == PlotJob::To::PdfEach) {
            std::string why;
            if (!write_plot_pdf(files[i], snap, s.spec, lo, hi, why, s.drawing->images())) {
                error = shown(why);
                return done;
            }
        } else {
            // A job of its own for each run of one paper size: a printer takes one size for a job.
            const QSizeF size(s.spec.paper_w_mm, s.spec.paper_h_mm);
            if (painter != nullptr && size == loaded) {
                device->newPage();
            } else {
                painter.reset();
                device = std::make_unique<QPrinter>(printer, QPrinter::HighResolution);
                device->setDocName(QString::fromStdString(s.name));
                device->setCopyCount(std::max(1, job.copies));
                if (!device->setPageSize(QPageSize(size, QPageSize::Millimeter))) {
                    error = Text::tr("The printer rejected the page size.");
                    return done;
                }
                device->setFullPage(!s.spec.fit); // a sheet at its scale is placed on the paper itself
                painter = std::make_unique<QPainter>();
                if (!painter->begin(device.get())) {
                    painter.reset();
                    error = Text::tr("Printing failed.");
                    return done;
                }
                loaded = size;
            }
            paint_plot(*painter, *device, snap, s.spec, lo, hi, s.drawing->images());
        }
        ++done;
    }
    if (book != nullptr) {
        std::string why;
        if (!book->finish(why)) {
            error = shown(why);
            return 0;
        }
    }
    return done;
}

} // namespace musacad::ui
