// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/app/plot_cli.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>

#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/io_result.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/core/scene_snapshot.hpp"
#include "musacad/core/object_fields.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/ui/image_export.hpp"
#include "musacad/ui/batch_plot.hpp"
#include "musacad/ui/plot.hpp"
#include "musacad/ui/plot_styles.hpp"
#include "musacad/ui/qt_font_engine.hpp"
#include "musacad/ui/qt_image_decoder.hpp"

namespace musacad::app {

namespace {

/// --frames and --layouts: the sheets SMARTPLOT and PUBLISH would list, plotted the same way.
int run_batch(const CliOptions& o, std::string& error) {
    const bool folder = !o.plot.output.empty() && (o.plot.output.back() == '/' || o.plot.output.back() == '\\' ||
                                                    std::filesystem::is_directory(o.plot.output));
    ui::PictureFormat format{};
    if (!folder && ui::picture_format_of(o.plot.output, format)) {
        error = "--frames and --layouts plot to a PDF, or to a folder";
        return kExitUsage;
    }
    if (o.plot.area == PlotRequest::Area::Window && o.plot.frames == PlotRequest::Frames::None) {
        error = "--window goes with --frames, not with --layouts";
        return kExitUsage;
    }
    if (!o.plot.fit || o.plot.pixels[0] > 0 || o.plot.background != PlotRequest::Background::White) {
        error = "--scale, --size and --background do not go with --frames or --layouts";
        return kExitUsage;
    }
    ui::PlotSpec base;
    if (!ui::resolve_paper(o.plot.paper, true, base.paper_w_mm, base.paper_h_mm)) {
        error = "unknown paper size: " + o.plot.paper;
        return kExitUsage;
    }
    base.paper = core::find_paper(o.plot.paper, core::standard_papers())->name;
    base.style = o.plot.monochrome ? ui::PlotSpec::Style::Monochrome : ui::PlotSpec::Style::None;
    base.style_table = o.plot.style_table;
    if (!base.style_table.empty() && ui::find_plot_style(base.style_table) == nullptr) {
        error = "the plot style table cannot be read: " + base.style_table;
        return kExitLoad;
    }
    QString why;
    const std::shared_ptr<ui::PlotDrawing> drawing = ui::PlotDrawing::load(QString::fromStdString(o.input), why);
    if (drawing == nullptr) {
        error = o.input + ": " + why.toStdString();
        return kExitLoad;
    }
    std::vector<ui::PlotSheet> sheets;
    if (o.plot.frames == PlotRequest::Frames::None) {
        sheets = ui::layout_sheets(drawing, base, false);
    } else {
        using By = core::PlotFrameSearch::By;
        ui::FrameOptions options;
        options.search.by = o.plot.frames == PlotRequest::Frames::Auto    ? By::Auto
                            : o.plot.frames == PlotRequest::Frames::Block ? By::Block
                                                                          : By::Layer;
        options.search.names = o.plot.frame_names;
        options.search.order = static_cast<core::PlotFrameSearch::Order>(o.plot.order);
        if (o.plot.area == PlotRequest::Area::Window) {
            options.search.window = {{o.plot.win[0], o.plot.win[1]}, {o.plot.win[2], o.plot.win[3]}};
        }
        options.layouts = o.plot.layouts;
        options.paper = o.plot.paper_given ? base.paper : std::string();
        options.name_tag = o.plot.name_by;
        sheets = ui::frame_sheets(drawing, base, options);
    }
    if (sheets.empty()) {
        error = o.input + (o.plot.frames == PlotRequest::Frames::None ? ": no layout has anything on it" : ": no sheets found");
        return kExitLoad;
    }
    ui::PlotJob job;
    job.to = folder ? ui::PlotJob::To::PdfEach : ui::PlotJob::To::OnePdf;
    job.path = o.plot.output;
    if (std::error_code ec; folder && !std::filesystem::is_directory(job.path, ec) &&
                            !std::filesystem::create_directories(job.path, ec)) {
        error = "could not make the folder: " + job.path;
        return kExitOutput;
    }
    const std::vector<std::string> files = folder ? ui::sheet_files(sheets, job.path) : std::vector<std::string>{};
    const int done = ui::plot_sheets(sheets, job, {}, why);
    if (!why.isEmpty()) {
        error = why.toStdString();
        return kExitOutput;
    }
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        const ui::PlotSpec& s = sheets[i].spec;
        std::printf("%s (%s %s, %s)\n", folder ? files[i].c_str() : sheets[i].name.c_str(), s.paper.c_str(),
                    s.landscape ? "landscape" : "portrait", s.fit ? "fit" : "to scale");
    }
    std::printf("%s -> %s (%d %s)\n", o.input.c_str(), o.plot.output.c_str(), done, done == 1 ? "sheet" : "sheets");
    return kExitOk;
}

} // namespace

int run_plot(const CliOptions& o, std::string& error) {
    if (o.plot.batch()) {
        return run_batch(o, error);
    }
    // .svg, .png and .jpg are pictures of the same page; any other name is a PDF.
    ui::PictureFormat format{};
    const bool picture = ui::picture_format_of(o.plot.output, format);
    const bool sized = o.plot.pixels[0] > 0;
    if (sized && (!picture || format == ui::PictureFormat::Svg)) {
        error = "--size is for PNG and JPEG images";
        return kExitUsage;
    }
    if (!picture && o.plot.background != PlotRequest::Background::White) {
        error = "--background is for PNG, JPEG and SVG images";
        return kExitUsage;
    }
    if (picture && format == ui::PictureFormat::Jpeg && o.plot.background == PlotRequest::Background::Transparent) {
        error = "a JPEG has no transparent background; use PNG";
        return kExitUsage;
    }
    // 1. Load through the SAME core loaders the engine's OpenDocumentCommand uses.
    core::io::Document doc;
    const core::io::IoResult r = o.input_is_dxf ? core::io::load_dxf(o.input, doc)
                                                : core::io::load_native(o.input, doc);
    if (!r.ok) {
        error = o.input + ": " + r.message;
        return kExitLoad;
    }

    // 2. The store, with the same Qt font engine the GUI injects -- so TTF/OTF text
    //    plots as real outlines headlessly instead of silently falling back to strokes.
    core::GeometryStore store;
    const ui::QtFontEngine fonts;
    store.set_font_engine(&fonts);
    // The same raster decoder the GUI injects, through the same IImageDecoder seam --
    // so an embedded logo or an external pictorial reaches paper headlessly.
    const ui::QtImageDecoder decoder;
    store.set_image_decoder(&decoder);
    core::io::populate_store(store, doc);
    core::NativeKernel2D field_kernel;
    core::text::set_field_context(core::text::field_context_of(store, field_kernel, o.input)); // FIELD values

    // 3. The sheet.
    ui::PlotSpec spec;
    if (!ui::resolve_paper(o.plot.paper, o.plot.landscape, spec.paper_w_mm, spec.paper_h_mm)) {
        error = "unknown paper size: " + o.plot.paper;
        return kExitUsage;
    }
    if (sized) {
        spec.paper_w_mm = o.plot.pixels[0] / o.plot.dpi * 25.4;
        spec.paper_h_mm = o.plot.pixels[1] / o.plot.dpi * 25.4;
    }
    spec.background = static_cast<ui::PlotSpec::Background>(o.plot.background);
    spec.paper = o.plot.paper;
    spec.landscape = o.plot.landscape;
    spec.fit = o.plot.fit;
    spec.scale_num = o.plot.scale_num;
    spec.scale_den = o.plot.scale_den;
    spec.center = true;
    spec.style = o.plot.monochrome ? ui::PlotSpec::Style::Monochrome : ui::PlotSpec::Style::None;
    spec.style_table = o.plot.style_table;
    if (!spec.style_table.empty() && ui::find_plot_style(spec.style_table) == nullptr) {
        error = "the plot style table cannot be read: " + spec.style_table;
        return kExitLoad;
    }
    spec.target = "PDF";

    // 4. The plot area. Extents comes from a probe snapshot's bounds -- the same
    //    snapshot field ZOOM extents and the GUI's Extents plot read.
    core::NativeKernel2D kernel;
    core::RenderSnapshot snap;
    core::Vec2 amin;
    core::Vec2 amax;
    if (o.plot.area == PlotRequest::Area::Window) {
        amin = {o.plot.win[0], o.plot.win[1]};
        amax = {o.plot.win[2], o.plot.win[3]};
        spec.area = ui::PlotSpec::Area::Window;
        spec.win_min = amin;
        spec.win_max = amax;
    } else {
        core::build_render_snapshot(store, kernel, snap, core::kDefaultTessTolerance,
                                    store.ltscale());
        if (!snap.has_bounds) {
            error = o.input + ": nothing to plot (the drawing has no geometry)";
            return kExitLoad;
        }
        amin = snap.bounds_min;
        amax = snap.bounds_max;
        if (picture && spec.fit) {
            // Room for the outermost lines' width: an image has no page margin.
            const double room = 0.01 * std::max(amax.x - amin.x, amax.y - amin.y);
            amin = amin - core::Vec2{room, room};
            amax = amax + core::Vec2{room, room};
        }
        spec.area = ui::PlotSpec::Area::Extents;
    }

    core::hide_unplotted(store); // layers set not to plot, as PLOT leaves them out
    // 5. The plot-resolution snapshot: curves tessellated to the SHARED plot tolerance
    //    (~0.3 px at 300 DPI over the plotted region), then the shared PDF writer.
    const double tol = ui::plot_tolerance(amin, amax, spec.paper_w_mm, spec.paper_h_mm);
    snap.want_texts = true;
    core::build_render_snapshot(store, kernel, snap, tol, store.ltscale());
    // External image sources resolve relative to the DRAWING's directory (and may not
    // escape it), so a .musa that references ./logo.png works wherever it is opened from.
    const std::filesystem::path drawing_dir =
        std::filesystem::absolute(std::filesystem::path(o.input)).parent_path();
    const std::unique_ptr<ui::ImageSource> images =
        ui::make_store_image_source(store, &decoder, drawing_dir.string());
    if (picture) {
        if (!ui::write_plot_picture(o.plot.output, format, snap, spec, amin, amax, o.plot.dpi, error, images.get())) {
            return kExitOutput;
        }
        if (format != ui::PictureFormat::Svg) {
            const ui::PixelSize px = ui::picture_pixels(spec.paper_w_mm, spec.paper_h_mm, o.plot.dpi);
            std::printf("%s -> %s (%d x %d pixels)\n", o.input.c_str(), o.plot.output.c_str(), px.width, px.height);
            return kExitOk;
        }
    } else if (!ui::write_plot_pdf(o.plot.output, snap, spec, amin, amax, error, images.get())) {
        return kExitOutput;
    }
    std::printf("%s -> %s (%s %s, %s, %zu line vertices)\n", o.input.c_str(),
                o.plot.output.c_str(), spec.paper.c_str(),
                spec.landscape ? "landscape" : "portrait", spec.fit ? "fit" : "scaled",
                snap.line_vertices.size());
    return kExitOk;
}

} // namespace musacad::app
