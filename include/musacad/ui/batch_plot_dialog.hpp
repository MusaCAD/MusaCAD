// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <QDialog>
#include <QStringList>

#include "musacad/ui/batch_plot.hpp"

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;

namespace musacad::ui {

/// PUBLISH and SMARTPLOT: the list of sheets of one or more drawings, and where they plot to.
/// SMARTPLOT is the same window with the search for title block frames turned on.
class BatchPlotDialog : public QDialog {
    Q_OBJECT

public:
    /// Runs work off the UI thread behind a progress window; false with the reason it failed.
    using Progress = std::function<bool(const QString& label, const std::function<bool(QString&)>& work, QString& error)>;

    /// `open_files`: the saved drawings of the other tabs, offered by Add Open Drawings.
    BatchPlotDialog(std::shared_ptr<PlotDrawing> drawing, const PlotSpec& base, bool smart, QStringList open_files,
                    Progress progress, QWidget* parent);

    /// The sheets ticked, in the order of the list, with the plot style and the names chosen.
    [[nodiscard]] std::vector<PlotSheet> sheets() const;
    /// Reads the drawings and lists their sheets; the ones that cannot be read are named.
    void add_drawings(const QStringList& paths);
    /// What was plotted, for the command line; "" when nothing was.
    [[nodiscard]] const std::string& report() const noexcept { return report_; }

private:
    void refresh();                    ///< the list again, by the search
    void fill_names();                 ///< the blocks or layers to choose from
    void fill_tags();                  ///< the attributes to name sheets by
    void row_of(QTreeWidgetItem* item, std::size_t sheet);
    void show_preview();
    void move(int by);
    void count();
    void publish();
    bool plot_to(const PlotJob& job, const std::vector<PlotSheet>& chosen);
    [[nodiscard]] FrameOptions frame_options() const;

    std::vector<std::shared_ptr<PlotDrawing>> drawings_;
    std::vector<PlotSheet> all_;
    PlotSpec base_;
    QStringList open_files_;
    Progress progress_;
    std::string report_;
    bool filling_ = false;

    QTreeWidget* list_ = nullptr;
    QLabel* preview_ = nullptr;
    QLabel* status_ = nullptr;
    QGroupBox* smart_ = nullptr;
    QComboBox* by_ = nullptr;
    QLabel* names_label_ = nullptr;
    QComboBox* names_ = nullptr;
    QComboBox* order_ = nullptr;
    QCheckBox* reverse_ = nullptr;
    QCheckBox* layouts_ = nullptr;
    QComboBox* paper_ = nullptr;
    QComboBox* tag_ = nullptr;
    QComboBox* target_ = nullptr;
    QComboBox* style_ = nullptr;
    QSpinBox* copies_ = nullptr;
    QPushButton* publish_ = nullptr;
};

} // namespace musacad::ui
