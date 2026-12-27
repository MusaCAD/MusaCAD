// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QString>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/plot_frames.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/ui/plot.hpp"

namespace musacad::ui {

/// A drawing as PUBLISH and SMARTPLOT plot it: a copy of an open one, or a file read for the
/// purpose. The windows and the command line use the same.
class PlotDrawing {
public:
    /// Reads a .musa or .dxf file, or a .dwg by way of the converter. Null, with `error`, when
    /// it cannot be read.
    [[nodiscard]] static std::shared_ptr<PlotDrawing> load(const QString& path, QString& error);
    /// `path` may be "" (never saved); `folder` is where its images are looked for.
    PlotDrawing(core::GeometryStore store, std::string name, std::string path, std::string folder);

    [[nodiscard]] const core::GeometryStore& store() const noexcept { return store_; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; } ///< without the extension
    [[nodiscard]] const std::string& path() const noexcept { return path_; }

    /// What the space has at `tolerance` or finer. The last one is kept: the sheets of a space
    /// plot from one.
    [[nodiscard]] const core::RenderSnapshot& snapshot(std::uint8_t space, double tolerance);
    [[nodiscard]] const ImageSource* images() const noexcept { return images_.get(); }

private:
    core::GeometryStore store_;
    std::string name_;
    std::string path_;
    core::NativeKernel2D kernel_;
    std::unique_ptr<ImageSource> images_;
    core::RenderSnapshot snapshot_;
    std::optional<std::uint8_t> space_;
    double tolerance_ = 0.0;
};

/// One page of a batch: a part of a drawing on a sheet of paper.
struct PlotSheet {
    std::shared_ptr<PlotDrawing> drawing;
    std::uint8_t space = 0;
    std::string name;      ///< of the page, and of its file when each has one
    std::string layout;    ///< "Model" or the layout's name
    PlotSpec spec;         ///< its area is a window, or Extents
    std::optional<core::PlotFrame> frame; ///< the frame it was found by
    bool matched = false;  ///< the paper and scale are the frame's own
};

/// The model (to its extents, when `model`) and every layout with something on it (its
/// sheet, 1:1).
[[nodiscard]] std::vector<PlotSheet> layout_sheets(const std::shared_ptr<PlotDrawing>& drawing, const PlotSpec& base,
                                                   bool model);

struct FrameOptions {
    core::PlotFrameSearch search;
    bool layouts = false;  ///< the layouts as well: each is a sheet, or the frames when it holds several
    std::string paper;     ///< "" for the paper and scale of each frame, else this one, to fit
    std::string name_tag;  ///< the attribute the sheets are named by; "" for the likeliest
    std::vector<core::PaperSize> papers; ///< to choose from; none: the standard ones
};
/// A sheet for each title block frame found (core::find_plot_frames).
[[nodiscard]] std::vector<PlotSheet> frame_sheets(const std::shared_ptr<PlotDrawing>& drawing, const PlotSpec& base,
                                                  const FrameOptions& options);

struct PlotJob {
    enum class To : std::uint8_t {
        OnePdf,  ///< `path` is the file
        PdfEach, ///< `path` is the folder
        Printer, ///< `printer`, of the system
    };
    To to = To::OnePdf;
    std::string path;
    std::string printer;
    int copies = 1;
};

/// The files a job of a PDF for each sheet writes: the sheets' names, made fit for a file and
/// numbered where two are the same.
[[nodiscard]] std::vector<std::string> sheet_files(const std::vector<PlotSheet>& sheets, const std::string& folder);

/// Plots the sheets in their order. `step` is told each sheet before it is plotted, and stops
/// the job by returning false. The number plotted; `error` says what went wrong. Safe off the
/// UI thread.
[[nodiscard]] int plot_sheets(const std::vector<PlotSheet>& sheets, const PlotJob& job,
                              const std::function<bool(std::size_t)>& step, QString& error);

/// The area a sheet shows; false when there is nothing.
[[nodiscard]] bool sheet_area(const PlotSheet& sheet, core::Vec2& lo, core::Vec2& hi);

} // namespace musacad::ui
