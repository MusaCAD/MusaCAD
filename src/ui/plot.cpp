// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/plot.hpp"
#include "musacad/ui/plot_styles.hpp"

#include "musacad/ui/qt_image_decoder.hpp"

#include <algorithm>
#include <cstdint>
#include <array>
#include <cctype>
#include <cmath>
#include <vector>

#include <QBrush>
#include <QColor>
#include <QFile>
#include <QFont>
#include <QFontMetricsF>
#include <QLineF>
#include <QPageSize>
#include <QPaintDevice>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QPen>
#include <QPointF>
#include <QPolygonF>
#include <QImage>
#include <QRectF>
#include <QTransform>
#include <QSizeF>
#include <QString>

#include <map>
#include <memory>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/image.hpp"
#include "musacad/core/image_decoder.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/core/scene_snapshot.hpp"

namespace musacad::ui {

namespace {
constexpr double kMmPerInch = 25.4;
constexpr int kPlotDpi = 300; ///< PDF device resolution; the tolerance rule assumes it

double luminance(core::Rgb c) {
    return 0.30 * c.r + 0.59 * c.g + 0.11 * c.b;
}

} // namespace

bool resolve_paper(std::string_view name, bool landscape, double& w_mm, double& h_mm) {
    const core::PaperSize* p = core::find_paper(name, core::standard_papers());
    if (p == nullptr) {
        return false;
    }
    w_mm = landscape ? p->long_mm : p->short_mm;
    h_mm = landscape ? p->short_mm : p->long_mm;
    return true;
}

double plot_tolerance(core::Vec2 amin, core::Vec2 amax, double paper_w_mm, double paper_h_mm) {
    const double area_diag = std::max(core::length(amax - amin), 1e-9);
    const double paper_diag_px = std::hypot(paper_w_mm, paper_h_mm) / kMmPerInch * kPlotDpi;
    return std::max(area_diag / paper_diag_px * 0.3, 1e-9);
}

bool write_plot_pdf(const std::string& path, const core::RenderSnapshot& snap,
                    const PlotSpec& spec, core::Vec2 amin, core::Vec2 amax, std::string& error,
                    const ImageSource* images) {
    // Opened here, not by the writer: it says nothing when it cannot (a PDF that is open in
    // another program on Windows, or read-only), and the old file would pass for the new one.
    QFile file(QString::fromStdString(path));
    if (!file.open(QIODevice::WriteOnly)) {
        error = "could not write the PDF: " + path;
        return false;
    }
    {
        QPdfWriter w(&file);
        w.setPageSize(QPageSize(QSizeF(spec.paper_w_mm, spec.paper_h_mm), QPageSize::Millimeter));
        w.setResolution(kPlotDpi);
        paint_plot(w, snap, spec, amin, amax, images);
    } // the writer must be destroyed before the file is complete on disk
    if (!file.flush() || file.error() != QFileDevice::NoError || file.size() == 0) {
        error = "could not write the PDF: " + path;
        return false;
    }
    return true;
}

namespace {
/// Decodes on first use and caches by definition index, so N placements of one logo
/// decode once. Deliberately NOT in the snapshot: pixels must never ride the triple
/// buffer (see core::ImageInstance).
class StoreImageSource final : public ImageSource {
public:
    StoreImageSource(const core::GeometryStore& store, const core::IImageDecoder* decoder,
                     std::string_view drawing_dir)
        : store_(store), decoder_(decoder), dir_(drawing_dir) {}

    bool pixels(std::uint16_t def, std::uint32_t& width, std::uint32_t& height,
                std::vector<std::uint8_t>& rgba) const override {
        if (decoder_ == nullptr) {
            return false; // no decoder injected: geometry still plots, pixels do not
        }
        if (const auto it = cache_.find(def); it != cache_.end()) {
            width = it->second.width;
            height = it->second.height;
            rgba = it->second.rgba;
            return it->second.valid();
        }
        core::DecodedImage img;
        if (const core::ImageDef* d = store_.image_def(def)) {
            if (!d->bytes.empty()) {
                img = decoder_->decode_bytes(d->bytes); // embedded payload wins
            } else if (std::string full; core::resolve_image_path(dir_, d->source, full)) {
                img = decoder_->decode_file(full);
            }
        }
        const bool ok = img.valid();
        width = img.width;
        height = img.height;
        rgba = img.rgba;
        cache_.emplace(def, std::move(img));
        return ok;
    }

private:
    const core::GeometryStore& store_;
    const core::IImageDecoder* decoder_;
    std::string dir_;
    mutable std::map<std::uint16_t, core::DecodedImage> cache_;
};
} // namespace

namespace {
/// The images a snapshot from the engine names: what the drawing window shows of them.
class SnapshotImageSource final : public ImageSource {
public:
    explicit SnapshotImageSource(const core::RenderSnapshot& snap) : snap_(snap) {}

    bool pixels(std::uint16_t def, std::uint32_t& width, std::uint32_t& height,
                std::vector<std::uint8_t>& rgba) const override {
        auto it = cache_.find(def);
        if (it == cache_.end()) {
            core::DecodedImage img;
            if (def < snap_.image_defs.size()) {
                const core::ImageDefView& d = snap_.image_defs[def];
                if (d.bytes) {
                    img = decoder_.decode_bytes(*d.bytes);
                } else if (std::string full; core::resolve_image_path(snap_.image_dir, d.source, full)) {
                    img = decoder_.decode_file(full);
                }
            }
            it = cache_.emplace(def, std::move(img)).first;
        }
        width = it->second.width;
        height = it->second.height;
        rgba = it->second.rgba;
        return it->second.valid();
    }

private:
    const core::RenderSnapshot& snap_;
    QtImageDecoder decoder_;
    mutable std::map<std::uint16_t, core::DecodedImage> cache_;
};
} // namespace

std::unique_ptr<ImageSource> make_store_image_source(const core::GeometryStore& store,
                                                     const core::IImageDecoder* decoder,
                                                     std::string_view drawing_dir) {
    return std::make_unique<StoreImageSource>(store, decoder, drawing_dir);
}

core::Rgb plot_color(core::Rgb resolved, PlotSpec::Style style, bool computed_color,
                     PlotSpec::Background background) {
    core::Rgb c = resolved;
    if (background == PlotSpec::Background::Dark) {
        if (style == PlotSpec::Style::Monochrome) {
            return {255, 255, 255};
        }
        if (!computed_color && c.r <= 40 && c.g <= 40 && c.b <= 40) {
            c = {255, 255, 255};
        }
        if (style == PlotSpec::Style::Grayscale) {
            const auto g = static_cast<std::uint8_t>(std::clamp(luminance(c), 0.0, 255.0));
            return {g, g, g};
        }
        return c;
    }
    // White-on-dark-screen geometry must show on white paper: near-white -> black. A
    // computed colour (a gradient band) is what it says and stays.
    if (!computed_color && c.r >= 240 && c.g >= 240 && c.b >= 240) {
        c = {0, 0, 0};
    }
    switch (style) {
    case PlotSpec::Style::None:
        return c;
    case PlotSpec::Style::Monochrome:
        return {0, 0, 0};
    case PlotSpec::Style::Grayscale: {
        const auto g = static_cast<std::uint8_t>(std::clamp(luminance(c), 0.0, 255.0));
        return {g, g, g};
    }
    }
    return c;
}

core::Rgb plot_color(core::Rgb resolved, const core::io::PlotStyleTable& table, bool computed_color,
                     PlotSpec::Background background) {
    const core::io::PlotStyle* style = computed_color ? nullptr : table.for_color(resolved);
    const core::Rgb seen = plot_color(resolved, PlotSpec::Style::None, computed_color, background);
    return style == nullptr ? seen : core::io::plot_style_color(*style, seen);
}

namespace {
/// A PDF's own text, for finding, marking and copying it: the letters are drawn as lines and
/// shapes, so each text is also written with a font, as long and as tall as the drawn one. It
/// goes down before the page's background, in its colour, and is not seen.
template <class ToDevice>
void write_texts(QPainter& p, const core::RenderSnapshot& snap, core::Vec2 lo, core::Vec2 hi, const QColor& page,
                 const ToDevice& to_dev) {
    if (snap.texts.empty()) {
        return;
    }
    p.save();
    QFont font(QStringLiteral("sans-serif"));
    font.setPixelSize(100);
    font.setLetterSpacing(QFont::AbsoluteSpacing, 0.1); // any spacing keeps "fi" two letters, found as typed
    p.setFont(font);
    p.setPen(page);
    const QFontMetricsF fm = p.fontMetrics();
    const double cap = fm.capHeight() > 0.0 ? fm.capHeight() : 70.0;
    const QTransform base = p.transform();
    for (const core::PlacedText& t : snap.texts) {
        const core::Vec2 at = t.middle();
        if (at.x < lo.x || at.x > hi.x || at.y < lo.y || at.y > hi.y) {
            continue; // not on this sheet
        }
        const QString s = QString::fromStdString(t.text);
        const double w = fm.horizontalAdvance(s);
        if (s.trimmed().isEmpty() || !(w > 0.0)) {
            continue;
        }
        const QPointF o = to_dev(t.origin);
        const QPointF along = (to_dev(t.origin + t.along) - o) / w;
        const QPointF down = (o - to_dev(t.origin + t.up)) / cap;
        const QTransform place(along.x(), along.y(), down.x(), down.y(), o.x(), o.y());
        if (!place.isInvertible()) {
            continue;
        }
        p.setTransform(place * base);
        p.drawText(QPointF(0.0, 0.0), s);
    }
    p.restore();
}

/// paint_plot's body, on a painter already open on `device`.
void paint_plot_on(QPainter& p, const QPaintDevice& device, const core::RenderSnapshot& snap, const PlotSpec& spec,
                   core::Vec2 amin, core::Vec2 amax, const ImageSource* images) {
    const double dev_w = device.width();
    const double dev_h = device.height();
    const double dpx = device.logicalDpiX() > 0 ? device.logicalDpiX() : 96.0;
    const double dpy = device.logicalDpiY() > 0 ? device.logicalDpiY() : 96.0;
    if (dev_w <= 0.0 || dev_h <= 0.0) {
        return;
    }

    // The extents are taken at the outermost line's centre, so the line on that edge would be cut
    // in half by the clip. A little room round them keeps it whole.
    if (spec.area == PlotSpec::Area::Extents) {
        core::add_extents_room(amin, amax);
    }

    // World area to plot (guard against a zero-size area).
    double aw = amax.x - amin.x;
    double ah = amax.y - amin.y;
    if (!(aw > 0.0)) {
        aw = 1.0;
    }
    if (!(ah > 0.0)) {
        ah = 1.0;
    }

    // Scale: millimetres of paper per drawing unit.
    double mm_per_unit = 0.0;
    if (spec.fit) {
        const double paper_w_mm = dev_w / dpx * kMmPerInch;
        const double paper_h_mm = dev_h / dpy * kMmPerInch;
        mm_per_unit = std::min(paper_w_mm / aw, paper_h_mm / ah);
    } else {
        mm_per_unit = spec.scale_den != 0.0 ? spec.scale_num / spec.scale_den : 1.0;
    }
    if (!(mm_per_unit > 0.0)) {
        mm_per_unit = 1.0;
    }
    const double px_per_unit_x = mm_per_unit * dpx / kMmPerInch * spec.correct_x;
    const double px_per_unit_y = mm_per_unit * dpy / kMmPerInch * spec.correct_y;

    // Placement: centre the scaled drawing on the sheet, then apply the offset.
    const double scaled_w = aw * px_per_unit_x;
    const double scaled_h = ah * px_per_unit_y;
    const double off_x_px = spec.off_x_mm * dpx / kMmPerInch;
    const double off_y_px = spec.off_y_mm * dpy / kMmPerInch;
    const double ox = (spec.center ? (dev_w - scaled_w) * 0.5 : 0.0) + off_x_px;
    const double oy = (spec.center ? (dev_h - scaled_h) * 0.5 : 0.0) + off_y_px;

    // World -> device pixels (y-flip: world is y-up, the device is y-down).
    const auto to_dev = [&](const core::Vec2& w) -> QPointF {
        const double x = ox + (w.x - amin.x) * px_per_unit_x;
        const double y = oy + (ah - (w.y - amin.y)) * px_per_unit_y;
        return {x, y};
    };

    p.setRenderHint(QPainter::Antialiasing, true);
    // The dark is the drawing window's own. Masks (WIPEOUT) take the background's colour; with
    // none they are white, as on paper.
    const QColor page = spec.background == PlotSpec::Background::Dark ? QColor(23, 26, 31) : QColor(Qt::white);
    if (spec.background != PlotSpec::Background::Transparent) {
        if (dynamic_cast<const QPdfWriter*>(&device) != nullptr) {
            write_texts(p, snap, amin, {amin.x + aw, amin.y + ah}, page, to_dev);
        }
        p.fillRect(0, 0, static_cast<int>(dev_w), static_cast<int>(dev_h), page);
    }

    // Clip to the plotted area (AutoCAD Window/Display behaviour): geometry OUTSIDE the
    // area must not slash across the sheet. The area [amin,amax] maps to this device rect;
    // without the clip a small/stale window draws every off-window entity to the page edge.
    {
        const QPointF tl = to_dev({amin.x, amax.y}); // world top-left -> device
        const QPointF br = to_dev({amax.x, amin.y});
        p.setClipRect(QRectF(tl, br).normalized());
    }

    // Everything in its draw order (DRAWORDER), the far first: each raster image, fill
    // triangle, wipeout mask, segment and point carries the depth the scene gave it. At one
    // depth (one object, or a snapshot without depths) images go first, then fills, line work,
    // wipeout masks, text and points -- so a note on a mask plots readable, and an image is a
    // backdrop that never hides a dimension.
    enum class Kind : std::uint8_t { Image, Fill, Line, Wipeout, Text, Point };
    struct Prim {
        float depth;
        Kind kind;
        std::uint32_t batch; ///< its batch (images: its index)
        std::uint32_t index; ///< the segment, the first vertex of the triangle, the point
    };
    // What is off the plotted area is left out, not only clipped: a sheet of a drawing with a
    // hundred of them holds that sheet. The room is for the widest line, half of it.
    const double room = 10.0 / mm_per_unit;
    const auto on_page = [&](const core::Vec2* v, std::size_t n) {
        core::Vec2 lo = v[0];
        core::Vec2 hi = v[0];
        for (std::size_t i = 1; i < n; ++i) {
            lo = {std::min(lo.x, v[i].x), std::min(lo.y, v[i].y)};
            hi = {std::max(hi.x, v[i].x), std::max(hi.y, v[i].y)};
        }
        return hi.x >= amin.x - room && lo.x <= amin.x + aw + room && hi.y >= amin.y - room && lo.y <= amin.y + ah + room;
    };
    const auto depth_at = [](const std::vector<float>& d, std::size_t i) { return i < d.size() ? d[i] : 0.5f; };
    std::vector<Prim> prims;
    const SnapshotImageSource own(snap);
    if (images == nullptr && !snap.image_defs.empty()) {
        images = &own;
    }
    if (images != nullptr) {
        for (std::uint32_t i = 0; i < snap.images.size(); ++i) {
            if (on_page(&snap.images[i].quad[0], 4)) {
                prims.push_back({snap.images[i].depth, Kind::Image, i, 0});
            }
        }
    }
    for (std::uint32_t bi = 0; bi < snap.fill_batches.size(); ++bi) {
        const core::ColorBatch& b = snap.fill_batches[bi];
        for (std::uint32_t v = b.first; v + 2 < b.first + b.count; v += 3) {
            if (on_page(&snap.fill_vertices[v], 3)) {
                prims.push_back({depth_at(snap.fill_depth, v), Kind::Fill, bi, v});
            }
        }
    }
    for (std::uint32_t v = 0; v + 2 < snap.wipeout_vertices.size(); v += 3) {
        if (on_page(&snap.wipeout_vertices[v], 3)) {
            prims.push_back({depth_at(snap.wipeout_depth, v), Kind::Wipeout, 0, v});
        }
    }
    for (std::uint32_t bi = 0; bi < snap.line_batches.size(); ++bi) {
        const core::ColorBatch& b = snap.line_batches[bi];
        for (std::uint32_t s = b.first; s < b.first + b.count; ++s) {
            if (on_page(&snap.line_vertices[2 * std::size_t{s}], 2)) {
                prims.push_back({depth_at(snap.line_depth, s), b.is_text ? Kind::Text : Kind::Line, bi, s});
            }
        }
    }
    for (std::uint32_t bi = 0; bi < snap.point_batches.size(); ++bi) {
        const core::ColorBatch& b = snap.point_batches[bi];
        for (std::uint32_t i = b.first; i < b.first + b.count; ++i) {
            if (on_page(&snap.points[i], 1)) {
                prims.push_back({depth_at(snap.point_depth, i), Kind::Point, bi, i});
            }
        }
    }
    std::stable_sort(prims.begin(), prims.end(), [](const Prim& a, const Prim& b) {
        if (a.depth != b.depth) {
            return a.depth > b.depth; // the far first
        }
        return a.kind < b.kind;
    });

    const auto paint_image = [&](const core::ImageInstance& inst) {
        std::uint32_t iw = 0;
        std::uint32_t ih = 0;
        std::vector<std::uint8_t> rgba;
        if (!images->pixels(inst.def, iw, ih, rgba) || iw == 0 || ih == 0) {
            return; // a missing external file omits THAT image, not the plot
        }
        const QImage img(rgba.data(), static_cast<int>(iw), static_cast<int>(ih),
                         static_cast<int>(iw) * 4, QImage::Format_RGBA8888);
        // The instance's UV rect selects the (clipped) source region; the quad gives
        // the destination. Both come from the shared resolver, so the plot shows
        // exactly the region pick and bounds agree on.
        const QRectF src(inst.uv[0] * iw, inst.uv[1] * ih,
                         (inst.uv[2] - inst.uv[0]) * iw, (inst.uv[3] - inst.uv[1]) * ih);
        // Map the quad through the world->device transform. The quad is a rotated
        // rectangle, so an affine transform reproduces it exactly.
        const QPointF p0 = to_dev(inst.quad[0]); // bottom-left
        const QPointF p1 = to_dev(inst.quad[1]); // bottom-right
        const QPointF p3 = to_dev(inst.quad[3]); // top-left
        // Device space is y-down, so the image's TOP-left maps to quad corner 3.
        QTransform tr(( p1.x() - p0.x()) / src.width(), (p1.y() - p0.y()) / src.width(),
                      ( p0.x() - p3.x()) / src.height(), (p0.y() - p3.y()) / src.height(),
                      p3.x(), p3.y());
        p.save();
        if (!inst.clip_world.empty()) {
            // A polygonal clip: the boundary as a device-space clip path.
            QPolygonF poly;
            for (const core::Vec2& w : inst.clip_world) {
                poly << to_dev(w);
            }
            QPainterPath clip;
            clip.addPolygon(poly);
            clip.closeSubpath();
            p.setClipPath(clip);
        }
        p.setTransform(tr, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(QRectF(0, 0, src.width(), src.height()), img, src);
        p.restore();
    };

    // Fill triangles of one batch at one depth (one object's) as one path, filled in one go:
    // triangles drawn one at a time leave antialiasing hairlines along every shared edge (a
    // gradient's bands, a solid hatch's fan); one path with the winding rule rasterises their
    // union, seamlessly.
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    QColor path_color;
    bool path_open = false;
    const auto flush = [&] {
        if (path_open) {
            p.fillPath(path, QBrush(path_color));
            path = QPainterPath();
            path.setFillRule(Qt::WindingFill);
            path_open = false;
        }
    };
    const auto add_triangle = [&](const core::Vec2* v) {
        path.moveTo(to_dev(v[0]));
        path.lineTo(to_dev(v[1]));
        path.lineTo(to_dev(v[2]));
        path.closeSubpath();
        path_open = true;
    };
    // Line segments: one pen per (colour, lineweight) batch. Pen width is the entity's
    // real lineweight in paper millimetres -- independent of the drawing scale.
    const std::shared_ptr<const core::io::PlotStyleTable> styles = find_plot_style(spec.style_table);
    const auto color_for = [&](core::Rgb color, bool computed) {
        return styles != nullptr ? plot_color(color, *styles, computed, spec.background)
                                 : plot_color(color, spec.style, computed, spec.background);
    };
    const auto pen_for = [&](const core::ColorBatch& b) {
        const core::Rgb c = color_for(b.color, false);
        const core::io::PlotStyle* style = styles != nullptr ? styles->for_color(b.color) : nullptr;
        double width_px = 0.0; // 0 = a cosmetic 1px hairline
        if (spec.plot_lineweights && snap.lineweight_display && b.lineweight > 0) {
            width_px = (static_cast<double>(b.lineweight) / 100.0) * dpx / kMmPerInch;
        }
        if (spec.plot_lineweights && style != nullptr && style->lineweight > 0.0) {
            width_px = style->lineweight * dpx / kMmPerInch; // the style's, whatever the object has
        }
        QPen pen(QColor(c.r, c.g, c.b));
        pen.setWidthF(width_px);
        pen.setCapStyle(style != nullptr && style->end_style == 0   ? Qt::FlatCap
                        : style != nullptr && style->end_style == 1 ? Qt::SquareCap
                                                                    : Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        return pen;
    };
    std::int64_t pen_batch = -1;
    const Prim* run = nullptr; // the first of the fills gathered into `path`
    for (const Prim& pr : prims) {
        const bool same_run = run != nullptr && pr.kind == run->kind && pr.batch == run->batch && pr.depth == run->depth &&
                              (pr.kind == Kind::Fill || pr.kind == Kind::Wipeout);
        if (!same_run) {
            flush();
            run = nullptr;
        }
        switch (pr.kind) {
        case Kind::Image:
            pen_batch = -1;
            paint_image(snap.images[pr.batch]);
            break;
        case Kind::Fill:
        case Kind::Wipeout:
            if (!same_run) {
                run = &pr;
                if (pr.kind == Kind::Wipeout) {
                    path_color = page;
                } else {
                    const core::ColorBatch& b = snap.fill_batches[pr.batch];
                    const core::Rgb c = color_for(b.color, b.computed_color);
                    path_color = QColor(c.r, c.g, c.b);
                }
            }
            add_triangle((pr.kind == Kind::Wipeout ? snap.wipeout_vertices.data() : snap.fill_vertices.data()) + pr.index);
            break;
        case Kind::Line:
        case Kind::Text: {
            if (pen_batch != static_cast<std::int64_t>(pr.batch) + 1) {
                p.setBrush(Qt::NoBrush);
                p.setPen(pen_for(snap.line_batches[pr.batch]));
                pen_batch = static_cast<std::int64_t>(pr.batch) + 1;
            }
            const std::size_t s = pr.index;
            p.drawLine(QLineF(to_dev(snap.line_vertices[2 * s]), to_dev(snap.line_vertices[2 * s + 1])));
            break;
        }
        case Kind::Point: {
            // Standalone points: small filled dots.
            const core::Rgb c = color_for(snap.point_batches[pr.batch].color, false);
            p.setPen(Qt::NoPen);
            p.setBrush(QBrush(QColor(c.r, c.g, c.b)));
            pen_batch = -1;
            const double r = std::max(0.5, 0.3 * dpx / kMmPerInch); // ~0.3mm dot
            p.drawEllipse(to_dev(snap.points[pr.index]), r, r);
            break;
        }
        }
    }
    flush();
    // Construction lines are not in the line work: they go on past the sheet, so each is cut at
    // the plotted area (with room for its width).
    for (const core::ConstructionLineView& x : snap.construction_lines) {
        core::Vec2 a;
        core::Vec2 b;
        if (!core::clip_construction_line(x, {amin.x - room, amin.y - room}, {amin.x + aw + room, amin.y + ah + room}, a, b)) {
            continue;
        }
        core::ColorBatch as_batch;
        as_batch.color = x.color;
        as_batch.lineweight = x.lineweight;
        p.setBrush(Qt::NoBrush);
        p.setPen(pen_for(as_batch));
        p.drawLine(QLineF(to_dev(a), to_dev(b)));
    }
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::NoBrush);
}
} // namespace

void paint_plot(QPaintDevice& device, const core::RenderSnapshot& snap, const PlotSpec& spec,
                core::Vec2 amin, core::Vec2 amax, const ImageSource* images) {
    QPainter p(&device);
    paint_plot_on(p, device, snap, spec, amin, amax, images);
    p.end();
}

void paint_plot(QPainter& painter, const QPaintDevice& device, const core::RenderSnapshot& snap, const PlotSpec& spec,
                core::Vec2 amin, core::Vec2 amax, const ImageSource* images) {
    painter.save();
    paint_plot_on(painter, device, snap, spec, amin, amax, images);
    painter.restore();
}

PdfBook::PdfBook(std::string path) : path_(std::move(path)) {}

PdfBook::~PdfBook() = default;

void PdfBook::add_page(const core::RenderSnapshot& snap, const PlotSpec& spec, core::Vec2 amin, core::Vec2 amax,
                       const ImageSource* images) {
    const QPageSize size(QSizeF(spec.paper_w_mm, spec.paper_h_mm), QPageSize::Millimeter);
    ++pages_;
    if (file_ == nullptr) {
        file_ = std::make_unique<QFile>(QString::fromStdString(path_));
        if (!file_->open(QIODevice::WriteOnly)) {
            return; // finish() says so
        }
        writer_ = std::make_unique<QPdfWriter>(file_.get());
        writer_->setPageSize(size);
        writer_->setResolution(kPlotDpi);
        painter_ = std::make_unique<QPainter>(writer_.get());
    } else if (writer_ == nullptr) {
        return;
    } else {
        writer_->setPageSize(size); // the next page's size
        writer_->newPage();
    }
    paint_plot(*painter_, *writer_, snap, spec, amin, amax, images);
}

bool PdfBook::finish(std::string& error) {
    if (painter_ != nullptr) {
        painter_->end();
    }
    painter_.reset();
    writer_.reset(); // the file is complete once the writer is gone
    const bool written = file_ != nullptr && file_->isOpen() && file_->flush() &&
                         file_->error() == QFileDevice::NoError && file_->size() > 0;
    file_.reset();
    if (!written) {
        error = pages_ == 0 ? std::string("nothing to publish") : "could not write the PDF: " + path_;
        return false;
    }
    return true;
}

core::PageSetup to_page_setup(const PlotSpec& s, const std::string& name) {
    core::PageSetup ps;
    ps.name = name;
    ps.paper = s.paper;
    ps.target = s.target;
    ps.paper_w_mm = s.paper_w_mm;
    ps.paper_h_mm = s.paper_h_mm;
    ps.landscape = s.landscape;
    ps.area = static_cast<std::uint8_t>(s.area);
    ps.win_min = s.win_min;
    ps.win_max = s.win_max;
    ps.fit = s.fit;
    ps.scale_num = s.scale_num;
    ps.scale_den = s.scale_den;
    ps.center = s.center;
    ps.off_x_mm = s.off_x_mm;
    ps.off_y_mm = s.off_y_mm;
    ps.plot_lineweights = s.plot_lineweights;
    ps.style = static_cast<std::uint8_t>(s.style);
    ps.style_table = s.style_table;
    return ps;
}

PlotSpec from_page_setup(const core::PageSetup& ps) {
    PlotSpec s;
    s.paper = ps.paper;
    s.target = ps.target;
    s.paper_w_mm = ps.paper_w_mm;
    s.paper_h_mm = ps.paper_h_mm;
    s.landscape = ps.landscape;
    s.area = static_cast<PlotSpec::Area>(std::min<std::uint8_t>(ps.area, 2));
    s.win_min = ps.win_min;
    s.win_max = ps.win_max;
    s.fit = ps.fit;
    s.scale_num = ps.scale_num;
    s.scale_den = ps.scale_den;
    s.center = ps.center;
    s.off_x_mm = ps.off_x_mm;
    s.off_y_mm = ps.off_y_mm;
    s.plot_lineweights = ps.plot_lineweights;
    s.style = static_cast<PlotSpec::Style>(std::min<std::uint8_t>(ps.style, 2));
    s.style_table = ps.style_table;
    return s;
}

} // namespace musacad::ui
