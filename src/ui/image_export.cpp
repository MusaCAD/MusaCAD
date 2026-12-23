// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/image_export.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include <QBuffer>
#include <QByteArray>
#include <QImage>
#include <QImageWriter>
#include <QPaintDevice>
#include <QPaintEngine>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QSaveFile>
#include <QString>

namespace musacad::ui {

namespace {
constexpr double kMmPerInch = 25.4;
/// The SVG device counts in hundredths of a millimetre; the file is written in millimetres.
constexpr double kUnitsPerMm = 100.0;
constexpr int kSvgDpi = 2540;
/// A hairline: one pixel of the 300 dpi PDF.
constexpr double kHairlineMm = kMmPerInch / 300.0;
/// Larger bitmaps take gigabytes while they are painted.
constexpr double kMaxPixels = 400e6;
constexpr int kMaxSide = 32000;

QByteArray num(double v) {
    QByteArray s = QByteArray::number(v, 'f', 4);
    while (s.endsWith('0')) {
        s.chop(1);
    }
    if (s.endsWith('.')) {
        s.chop(1);
    }
    return s == "-0" ? QByteArray("0") : s;
}

QByteArray mm(double units) { return num(units / kUnitsPerMm); }

/// Writes what QPainter draws as SVG elements. It covers what paint_plot uses: solid paths,
/// lines, images and clips.
class SvgEngine final : public QPaintEngine {
public:
    SvgEngine()
        : QPaintEngine(PaintEngineFeatures(PrimitiveTransform | PainterPaths | PixmapTransform | AlphaBlend |
                                           Antialiasing | PaintOutsidePaintEvent)) {}

    bool begin(QPaintDevice*) override { return true; }
    bool end() override {
        flush_lines();
        close_group();
        return true;
    }
    Type type() const override { return User; }

    void updateState(const QPaintEngineState& state) override {
        const DirtyFlags dirty = state.state();
        if (dirty & (DirtyClipPath | DirtyClipRegion | DirtyClipEnabled)) {
            flush_lines();
            close_group();
            if (dirty & DirtyClipPath) {
                clip_ = state.clipOperation() == Qt::NoClip ? QPainterPath() : state.transform().map(state.clipPath());
            } else if (dirty & DirtyClipRegion) {
                clip_ = QPainterPath();
                if (state.clipOperation() != Qt::NoClip) {
                    clip_.addRegion(state.clipRegion());
                    clip_ = state.transform().map(clip_);
                }
            }
            if ((dirty & DirtyClipEnabled) && !state.isClipEnabled()) {
                clip_ = QPainterPath();
            }
        }
        if (dirty & DirtyPen) {
            flush_lines();
            pen_ = state.pen();
        }
        if (dirty & DirtyBrush) {
            brush_ = state.brush();
        }
        if (dirty & DirtyTransform) {
            flush_lines();
            transform_ = state.transform();
        }
    }

    void drawLines(const QLineF* lines, int count) override {
        for (int i = 0; i < count; ++i) {
            const QPointF a = transform_.map(lines[i].p1());
            const QPointF b = transform_.map(lines[i].p2());
            // A curve arrives as many short lines: end to end they are one path.
            if (points_ == 0 || a != line_end_) {
                lines_ += "M" + mm(a.x()) + " " + mm(a.y());
            }
            lines_ += "L" + mm(b.x()) + " " + mm(b.y());
            line_end_ = b;
            if (++points_ >= 5000) {
                flush_lines(); // some viewers are slow with one endless path
            }
        }
    }

    void drawPath(const QPainterPath& path) override {
        flush_lines();
        const QByteArray d = path_data(transform_.map(path));
        if (d.isEmpty()) {
            return;
        }
        open_group();
        body_ += "<path d=\"" + d + "\"";
        body_ += brush_.style() == Qt::NoBrush
                     ? QByteArray(" fill=\"none\"")
                     : " fill=\"" + brush_.color().name().toLatin1() + "\"" +
                           (path.fillRule() == Qt::OddEvenFill ? QByteArray(" fill-rule=\"evenodd\"") : QByteArray());
        if (pen_.style() != Qt::NoPen) {
            body_ += stroke();
        }
        body_ += "/>\n";
    }

    void drawPolygon(const QPointF* points, int count, PolygonDrawMode mode) override {
        QPainterPath path;
        path.setFillRule(mode == WindingMode ? Qt::WindingFill : Qt::OddEvenFill);
        for (int i = 0; i < count; ++i) {
            i == 0 ? path.moveTo(points[i]) : path.lineTo(points[i]);
        }
        if (mode != PolylineMode) {
            path.closeSubpath();
        }
        const QBrush keep = brush_;
        if (mode == PolylineMode) {
            brush_ = Qt::NoBrush;
        }
        drawPath(path);
        brush_ = keep;
    }

    void drawPixmap(const QRectF& r, const QPixmap& pixmap, const QRectF& source) override {
        drawImage(r, pixmap.toImage(), source, Qt::AutoColor);
    }

    void drawImage(const QRectF& r, const QImage& image, const QRectF& source, Qt::ImageConversionFlags) override {
        flush_lines();
        const QImage part = image.copy(source.toAlignedRect().intersected(image.rect()));
        QByteArray png;
        QBuffer buffer(&png);
        if (part.isNull() || !buffer.open(QIODevice::WriteOnly) || !part.save(&buffer, "PNG")) {
            return;
        }
        open_group();
        const QTransform& t = transform_;
        body_ += "<image x=\"" + num(r.x()) + "\" y=\"" + num(r.y()) + "\" width=\"" + num(r.width()) + "\" height=\"" +
                 num(r.height()) + "\" preserveAspectRatio=\"none\" transform=\"matrix(" +
                 QByteArray::number(t.m11() / kUnitsPerMm, 'g', 12) + " " +
                 QByteArray::number(t.m12() / kUnitsPerMm, 'g', 12) + " " +
                 QByteArray::number(t.m21() / kUnitsPerMm, 'g', 12) + " " +
                 QByteArray::number(t.m22() / kUnitsPerMm, 'g', 12) + " " + mm(t.dx()) + " " + mm(t.dy()) +
                 ")\" xlink:href=\"data:image/png;base64," + png.toBase64() + "\"/>\n";
    }

    [[nodiscard]] const QByteArray& body() const { return body_; }
    [[nodiscard]] const QByteArray& clips() const { return clips_; }

private:
    static QByteArray path_data(const QPainterPath& path) {
        QByteArray d;
        for (int i = 0; i < path.elementCount(); ++i) {
            const QPainterPath::Element e = path.elementAt(i);
            if (e.isMoveTo()) {
                if (i > 0) {
                    d += "Z";
                }
                d += "M";
            } else if (e.isLineTo()) {
                d += "L";
            } else if (e.isCurveTo()) {
                d += "C";
            } else {
                d += " "; // the curve's next point
            }
            d += mm(e.x) + " " + mm(e.y);
        }
        return d.isEmpty() ? d : d + "Z";
    }

    [[nodiscard]] QByteArray stroke() const {
        const double width = pen_.widthF() > 0.0 ? pen_.widthF() / kUnitsPerMm : kHairlineMm;
        return " stroke=\"" + pen_.color().name().toLatin1() + "\" stroke-width=\"" + num(width) + "\"";
    }

    void flush_lines() {
        if (points_ == 0) {
            return;
        }
        open_group();
        body_ += "<path d=\"" + lines_ + "\" fill=\"none\"" + stroke() + "/>\n";
        lines_.clear();
        points_ = 0;
    }

    void open_group() {
        if (in_group_) {
            return;
        }
        in_group_ = true;
        if (clip_.isEmpty()) {
            body_ += "<g>\n";
            return;
        }
        const QByteArray d = path_data(clip_);
        if (d != clip_data_) {
            clip_data_ = d;
            ++clip_count_;
            clips_ += "<clipPath id=\"clip" + QByteArray::number(clip_count_) + "\"><path d=\"" + d + "\"/></clipPath>\n";
        }
        body_ += "<g clip-path=\"url(#clip" + QByteArray::number(clip_count_) + ")\">\n";
    }

    void close_group() {
        if (in_group_) {
            body_ += "</g>\n";
            in_group_ = false;
        }
    }

    QByteArray body_;
    QByteArray clips_;
    QByteArray clip_data_;
    QByteArray lines_;
    QPointF line_end_;
    int points_ = 0;
    int clip_count_ = 0;
    bool in_group_ = false;
    QPainterPath clip_;
    QTransform transform_;
    QPen pen_{Qt::NoPen};
    QBrush brush_{Qt::NoBrush};
};

class SvgDevice final : public QPaintDevice {
public:
    SvgDevice(double w_mm, double h_mm) : w_(w_mm), h_(h_mm) {}

    QPaintEngine* paintEngine() const override { return &engine_; }

    [[nodiscard]] QByteArray document() const {
        const QByteArray w = num(w_);
        const QByteArray h = num(h_);
        QByteArray s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                       "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
                       "version=\"1.1\" width=\"" + w + "mm\" height=\"" + h + "mm\" viewBox=\"0 0 " + w + " " + h + "\">\n";
        if (!engine_.clips().isEmpty()) {
            s += "<defs>\n" + engine_.clips() + "</defs>\n";
        }
        s += "<g stroke-linecap=\"round\" stroke-linejoin=\"round\">\n" + engine_.body() + "</g>\n</svg>\n";
        return s;
    }

protected:
    int metric(PaintDeviceMetric m) const override {
        switch (m) {
        case PdmWidth: return static_cast<int>(std::lround(w_ * kUnitsPerMm));
        case PdmHeight: return static_cast<int>(std::lround(h_ * kUnitsPerMm));
        case PdmWidthMM: return static_cast<int>(std::lround(w_));
        case PdmHeightMM: return static_cast<int>(std::lround(h_));
        case PdmDpiX:
        case PdmDpiY:
        case PdmPhysicalDpiX:
        case PdmPhysicalDpiY: return kSvgDpi;
        case PdmNumColors: return 0x7fffffff;
        case PdmDepth: return 24;
        case PdmDevicePixelRatio: return 1;
        case PdmDevicePixelRatioScaled: return static_cast<int>(devicePixelRatioFScale());
        default: return QPaintDevice::metric(m);
        }
    }

private:
    double w_;
    double h_;
    mutable SvgEngine engine_;
};
} // namespace

bool picture_format_of(std::string_view path, PictureFormat& format) {
    const std::size_t dot = path.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    std::string ext(path.substr(dot + 1));
    for (char& c : ext) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (ext == "png") {
        format = PictureFormat::Png;
    } else if (ext == "jpg" || ext == "jpeg") {
        format = PictureFormat::Jpeg;
    } else if (ext == "svg") {
        format = PictureFormat::Svg;
    } else {
        return false;
    }
    return true;
}

PixelSize picture_pixels(double paper_w_mm, double paper_h_mm, double dpi) {
    const auto px = [dpi](double side) {
        return static_cast<int>(std::lround(std::clamp(side / kMmPerInch * dpi, 1.0, 1e6)));
    };
    return {px(paper_w_mm), px(paper_h_mm)};
}

void fit_page_to_area(PlotSpec& spec, core::Vec2 amin, core::Vec2 amax, double width_mm) {
    const double w = amax.x - amin.x;
    const double h = amax.y - amin.y;
    // A single line has no height (or no width): the page still needs some.
    const double shape = w > 0.0 && h > 0.0 ? std::clamp(h / w, 0.01, 100.0) : 1.0;
    spec.paper_w_mm = width_mm;
    spec.paper_h_mm = width_mm * shape;
    spec.landscape = spec.paper_w_mm >= spec.paper_h_mm;
    spec.fit = true;
    spec.center = true;
    spec.off_x_mm = 0.0;
    spec.off_y_mm = 0.0;
}

bool write_plot_picture(const std::string& path, PictureFormat format, const core::RenderSnapshot& snap,
                        const PlotSpec& spec, core::Vec2 amin, core::Vec2 amax, double dpi, std::string& error,
                        const ImageSource* images) {
    if (format == PictureFormat::Jpeg && spec.background == PlotSpec::Background::Transparent) {
        error = "a JPEG has no transparent background; use PNG";
        return false;
    }
    QSaveFile file(QString::fromStdString(path));
    file.setDirectWriteFallback(true); // a file handed over by the sandbox has no folder to write beside
    const auto failed = [&] {
        error = "could not write " + path + ": " + file.errorString().toStdString();
        file.cancelWriting();
        return false;
    };
    if (format == PictureFormat::Svg) {
        SvgDevice device(spec.paper_w_mm, spec.paper_h_mm);
        paint_plot(device, snap, spec, amin, amax, images);
        const QByteArray text = device.document();
        if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit()) {
            return failed();
        }
        return true;
    }
    const PixelSize size = picture_pixels(spec.paper_w_mm, spec.paper_h_mm, dpi);
    if (size.width > kMaxSide || size.height > kMaxSide || static_cast<double>(size.width) * size.height > kMaxPixels) {
        error = "the image would be " + std::to_string(size.width) + " x " + std::to_string(size.height) +
                " pixels, which is too large; use a smaller size or resolution";
        return false;
    }
    const bool alpha = spec.background == PlotSpec::Background::Transparent;
    QImage image(size.width, size.height, alpha ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    if (image.isNull()) {
        error = "not enough memory for an image of this size";
        return false;
    }
    image.setDotsPerMeterX(static_cast<int>(std::lround(dpi / 0.0254)));
    image.setDotsPerMeterY(static_cast<int>(std::lround(dpi / 0.0254)));
    image.fill(alpha ? Qt::transparent : Qt::white);
    paint_plot(image, snap, spec, amin, amax, images);
    if (!file.open(QIODevice::WriteOnly)) {
        return failed();
    }
    QImageWriter writer(&file, format == PictureFormat::Png ? "png" : "jpeg");
    if (format == PictureFormat::Jpeg) {
        writer.setQuality(92);
    }
    if (!writer.write(image)) {
        error = "could not write " + path + ": " + writer.errorString().toStdString();
        file.cancelWriting();
        return false;
    }
    return file.commit() || failed();
}

} // namespace musacad::ui
