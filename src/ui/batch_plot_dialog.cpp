// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/batch_plot_dialog.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <set>
#include <thread>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "musacad/core/threading/jthread.hpp"
#include "musacad/ui/plot_styles.hpp"
#include "musacad/ui/plotters.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {

constexpr int kSheet = 0;
constexpr int kDrawing = 1;
constexpr int kLayout = 2;
constexpr int kPaper = 3;
constexpr int kScale = 4;

constexpr const char* kOnePdf = "one";
constexpr const char* kEachPdf = "each";

QString scale_text(const PlotSheet& s) {
    if (s.spec.fit) {
        return Text::tr("Fit to paper");
    }
    // What the drawing's own unit is does not matter to a reader: the sheet's scale does.
    const double unit = core::units::insunits_factor(s.drawing->store().units().insunits, 4);
    double ratio = unit * s.spec.scale_den / std::max(s.spec.scale_num, 1e-12);
    if (s.space != 0) {
        ratio = 1.0;
    } else if (s.drawing->store().units().insunits == 0 && std::abs(ratio * 25.4 - std::round(ratio * 25.4)) < 1e-6 &&
               std::abs(ratio - std::round(ratio)) > 1e-6) {
        ratio *= 25.4; // a drawing without units that was matched in inches
    }
    return ratio >= 1.0 ? QStringLiteral("1:%1").arg(ratio, 0, 'g', 6) : QStringLiteral("%1:1").arg(1.0 / ratio, 0, 'g', 6);
}

} // namespace

BatchPlotDialog::BatchPlotDialog(std::shared_ptr<PlotDrawing> drawing, const PlotSpec& base, bool smart,
                                 QStringList open_files, Progress progress, QWidget* parent)
    : QDialog(parent), base_(base), open_files_(std::move(open_files)), progress_(std::move(progress)) {
    if (drawing != nullptr) {
        drawings_.push_back(std::move(drawing));
    }
    setObjectName(QStringLiteral("PublishDialog"));
    setWindowTitle(smart ? Text::tr("Smart Plot") : Text::tr("Publish"));
    QSettings settings;
    settings.beginGroup(QStringLiteral("publish"));
    auto* outer = new QVBoxLayout(this);
    auto* columns = new QHBoxLayout;
    outer->addLayout(columns, 1);
    auto* left = new QVBoxLayout;
    columns->addLayout(left, 1);

    list_ = new QTreeWidget(this);
    list_->setObjectName(QStringLiteral("PublishSheets"));
    list_->setHeaderLabels({Text::tr("Sheet"), Text::tr("Drawing"), Text::tr("Layout"), Text::tr("Paper"), Text::tr("Scale")});
    list_->setRootIsDecorated(false);
    list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list_->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::DoubleClicked);
    list_->setToolTip(Text::tr("Double-click a sheet to name it. The name is its file's when each sheet has a file."));
    list_->header()->resizeSection(kSheet, 190);
    list_->header()->resizeSection(kDrawing, 130);
    left->addWidget(list_, 1);
    auto* row = new QHBoxLayout;
    left->addLayout(row);
    const auto button = [&](const QString& text, auto slot) {
        auto* b = new QPushButton(text, this);
        b->setAutoDefault(false);
        row->addWidget(b);
        connect(b, &QPushButton::clicked, this, slot);
        return b;
    };
    button(Text::tr("Add Drawings…"), [this] {
        add_drawings(QFileDialog::getOpenFileNames(this, Text::tr("Add Drawings"), {},
                                                   Text::tr("Drawings (*.musa *.dxf *.dwg *.DXF *.DWG);;All files (*)")));
    });
    if (!open_files_.isEmpty()) {
        button(Text::tr("Add Open Drawings"), [this] { add_drawings(open_files_); })
            ->setToolTip(Text::tr("The drawings of the other tabs, as they were last saved."));
    }
    button(Text::tr("Move Up"), [this] { move(-1); });
    button(Text::tr("Move Down"), [this] { move(1); });
    button(Text::tr("Tick All"), [this] {
        // All of them, or none when all are.
        bool all = true;
        for (int i = 0; i < list_->topLevelItemCount(); ++i) {
            all = all && list_->topLevelItem(i)->checkState(kSheet) == Qt::Checked;
        }
        const QSignalBlocker block(list_);
        for (int i = 0; i < list_->topLevelItemCount(); ++i) {
            list_->topLevelItem(i)->setCheckState(kSheet, all ? Qt::Unchecked : Qt::Checked);
        }
        count();
    });
    row->addStretch(1);

    auto* right = new QVBoxLayout;
    columns->addLayout(right);
    preview_ = new QLabel(this);
    preview_->setObjectName(QStringLiteral("PublishPreview"));
    preview_->setFixedSize(340, 250);
    preview_->setAlignment(Qt::AlignCenter);
    right->addWidget(preview_);

    smart_ = new QGroupBox(Text::tr("Find the sheets by their title block frames"), this);
    smart_->setObjectName(QStringLiteral("PublishSmart"));
    smart_->setCheckable(true);
    smart_->setChecked(smart);
    right->addWidget(smart_);
    auto* form = new QFormLayout(smart_);
    by_ = new QComboBox(this);
    by_->setObjectName(QStringLiteral("PublishFramesBy"));
    by_->addItems({Text::tr("Any frame shaped like paper"), Text::tr("Title blocks named"), Text::tr("Frames on the layers")});
    form->addRow(Text::tr("Look for"), by_);
    names_ = new QComboBox(this);
    names_->setObjectName(QStringLiteral("PublishFrameNames"));
    names_->setEditable(true);
    names_->setToolTip(Text::tr("One name, or several with commas between them. * and ? stand for any letters."));
    names_label_ = new QLabel(Text::tr("Name"), this);
    form->addRow(names_label_, names_);
    order_ = new QComboBox(this);
    order_->setObjectName(QStringLiteral("PublishOrder"));
    order_->addItems({Text::tr("In rows, from the top left"), Text::tr("In columns, from the top left"), Text::tr("As they were drawn")});
    order_->setCurrentIndex(std::clamp(settings.value(QStringLiteral("order"), 0).toInt(), 0, 2));
    form->addRow(Text::tr("Order"), order_);
    reverse_ = new QCheckBox(Text::tr("Last sheet first"), this);
    reverse_->setChecked(settings.value(QStringLiteral("reverse"), false).toBool());
    form->addRow(QString(), reverse_);
    paper_ = new QComboBox(this);
    paper_->setObjectName(QStringLiteral("PublishPaper"));
    paper_->addItem(Text::tr("The size of each frame"), QString());
    for (const core::PaperSize& p : papers_of("PDF")) {
        paper_->addItem(Text::tr("%1, to fit").arg(QString::fromStdString(p.name)), QString::fromStdString(p.name));
    }
    paper_->setToolTip(Text::tr("The size of each frame finds the paper and the scale the sheet was drawn for."));
    form->addRow(Text::tr("Paper size"), paper_);
    tag_ = new QComboBox(this);
    tag_->setObjectName(QStringLiteral("PublishTag"));
    form->addRow(Text::tr("Name sheets by"), tag_);
    layouts_ = new QCheckBox(Text::tr("The layouts too"), this);
    layouts_->setChecked(settings.value(QStringLiteral("layouts"), true).toBool());
    form->addRow(QString(), layouts_);

    auto* out = new QGroupBox(Text::tr("Plot"), this);
    right->addWidget(out);
    auto* out_form = new QFormLayout(out);
    target_ = new QComboBox(this);
    target_->setObjectName(QStringLiteral("PublishTo"));
    target_->addItem(Text::tr("One PDF file"), QString::fromLatin1(kOnePdf));
    target_->addItem(Text::tr("A PDF file for each sheet"), QString::fromLatin1(kEachPdf));
    for (const std::string& t : plot_targets()) {
        const auto plotter = find_plotter(t);
        if (!plotter || plotter->device != "PDF") {
            target_->addItem(QString::fromStdString(t), QStringLiteral("printer:") + QString::fromStdString(t));
        }
    }
    target_->setCurrentIndex(std::max(0, target_->findData(settings.value(QStringLiteral("to")))));
    out_form->addRow(Text::tr("To"), target_);
    style_ = new QComboBox(this);
    style_->addItems({Text::tr("None"), Text::tr("Monochrome (all black)"), Text::tr("Grayscale")});
    for (const std::string& file : plot_style_files()) {
        style_->addItem(QString::fromStdString(file), QString::fromStdString(file));
    }
    if (base_.style_table.empty()) {
        style_->setCurrentIndex(static_cast<int>(base_.style));
    } else {
        style_->setCurrentIndex(std::max(0, style_->findData(QString::fromStdString(base_.style_table))));
    }
    style_->setToolTip(Text::tr("For the sheets that have no page setup of their own."));
    out_form->addRow(Text::tr("Plot style (CTB)"), style_);
    copies_ = new QSpinBox(this);
    copies_->setRange(1, 999);
    out_form->addRow(Text::tr("Copies"), copies_);
    right->addStretch(1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("PublishStatus"));
    status_->setWordWrap(true);
    outer->addWidget(status_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    publish_ = buttons->addButton(smart ? Text::tr("Plot…") : Text::tr("Publish..."), QDialogButtonBox::AcceptRole);
    publish_->setObjectName(QStringLiteral("PublishGo"));
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, &BatchPlotDialog::publish);

    connect(smart_, &QGroupBox::toggled, this, &BatchPlotDialog::refresh);
    connect(by_, &QComboBox::currentIndexChanged, this, [this] {
        fill_names();
        refresh();
    });
    connect(names_, &QComboBox::activated, this, &BatchPlotDialog::refresh);
    connect(names_->lineEdit(), &QLineEdit::editingFinished, this, &BatchPlotDialog::refresh);
    connect(order_, &QComboBox::activated, this, &BatchPlotDialog::refresh);
    connect(reverse_, &QCheckBox::toggled, this, &BatchPlotDialog::refresh);
    connect(layouts_, &QCheckBox::toggled, this, &BatchPlotDialog::refresh);
    connect(paper_, &QComboBox::activated, this, &BatchPlotDialog::refresh);
    connect(tag_, &QComboBox::activated, this, &BatchPlotDialog::refresh);
    connect(list_, &QTreeWidget::currentItemChanged, this, &BatchPlotDialog::show_preview);
    connect(list_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (column == kSheet && !filling_) {
            const auto i = item->data(kSheet, Qt::UserRole).toULongLong();
            if (i < all_.size() && !item->text(kSheet).trimmed().isEmpty()) {
                all_[i].name = item->text(kSheet).trimmed().toStdString();
            }
            count();
        }
    });
    const auto printing = [this] { copies_->setEnabled(target_->currentIndex() > 1); };
    connect(target_, &QComboBox::currentIndexChanged, this, printing);
    printing();
    fill_names();
    refresh();
    resize(QSize(1000, 640).boundedTo(screen()->availableGeometry().size() * 0.9));
}

FrameOptions BatchPlotDialog::frame_options() const {
    FrameOptions o;
    o.search.by = static_cast<core::PlotFrameSearch::By>(by_->currentIndex());
    o.search.names = names_->currentText().toStdString();
    o.search.order = static_cast<core::PlotFrameSearch::Order>(order_->currentIndex());
    o.search.reverse = reverse_->isChecked();
    o.layouts = layouts_->isChecked();
    o.paper = paper_->currentData().toString().toStdString();
    o.name_tag = tag_->currentData().toString().toStdString();
    o.papers = papers_of("PDF");
    return o;
}

void BatchPlotDialog::fill_names() {
    const QSignalBlocker block(names_);
    const QString before = names_->currentText();
    names_->clear();
    const bool blocks = by_->currentIndex() == 1;
    names_->setEnabled(by_->currentIndex() != 0);
    names_label_->setText(blocks ? Text::tr("Block names") : by_->currentIndex() == 2 ? Text::tr("Layer names") : Text::tr("Name"));
    if (by_->currentIndex() == 0) {
        return;
    }
    // The blocks with attributes first: a title block has them. Then by name.
    std::map<std::pair<int, QString>, QString> found;
    for (const auto& d : drawings_) {
        if (!blocks) {
            for (const core::Layer& l : d->store().layers()) {
                const QString n = QString::fromStdString(l.name);
                found[{0, n.toLower()}] = n;
            }
            continue;
        }
        for (const core::BlockDef& b : d->store().blocks()) {
            if (!b.name.empty() && b.name.front() != '*') {
                const QString n = QString::fromStdString(b.name);
                found[{-static_cast<int>(b.content.attdefs.size()), n.toLower()}] = n;
            }
        }
    }
    for (const auto& [key, name] : found) {
        names_->addItem(name);
    }
    if (const int at = names_->findText(before); at >= 0) {
        names_->setCurrentIndex(at);
    }
}

void BatchPlotDialog::fill_tags() {
    const QSignalBlocker block(tag_);
    const QString before = tag_->currentData().toString();
    std::set<QString> tags;
    for (const PlotSheet& s : all_) {
        if (s.frame) {
            for (const auto& [tag, value] : s.frame->attributes) {
                tags.insert(QString::fromStdString(tag));
            }
        }
    }
    tag_->clear();
    tag_->addItem(Text::tr("Number or title found in the frame"), QString());
    for (const QString& t : tags) {
        tag_->addItem(t, t);
    }
    tag_->setCurrentIndex(std::max(0, tag_->findData(before)));
    tag_->setEnabled(!tags.empty());
}

void BatchPlotDialog::refresh() {
    QApplication::setOverrideCursor(Qt::WaitCursor);
    all_.clear();
    for (const auto& d : drawings_) {
        std::vector<PlotSheet> some = smart_->isChecked() ? frame_sheets(d, base_, frame_options()) : layout_sheets(d, base_, true);
        std::move(some.begin(), some.end(), std::back_inserter(all_));
    }
    fill_tags();
    filling_ = true;
    list_->clear();
    for (std::size_t i = 0; i < all_.size(); ++i) {
        row_of(new QTreeWidgetItem(list_), i);
    }
    filling_ = false;
    list_->setCurrentItem(list_->topLevelItem(0));
    QApplication::restoreOverrideCursor();
    show_preview();
    count();
}

void BatchPlotDialog::row_of(QTreeWidgetItem* item, std::size_t i) {
    const PlotSheet& s = all_[i];
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
    item->setData(kSheet, Qt::UserRole, QVariant::fromValue<qulonglong>(i));
    item->setCheckState(kSheet, Qt::Checked);
    item->setText(kSheet, QString::fromStdString(s.name));
    item->setText(kDrawing, QString::fromStdString(s.drawing->name()));
    item->setText(kLayout, QString::fromStdString(s.layout));
    item->setText(kPaper, QStringLiteral("%1 %2").arg(QString::fromStdString(s.spec.paper),
                                                      s.spec.landscape ? Text::tr("Landscape") : Text::tr("Portrait")));
    item->setText(kScale, scale_text(s));
}

void BatchPlotDialog::count() {
    int ticked = 0;
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        ticked += list_->topLevelItem(i)->checkState(kSheet) == Qt::Checked ? 1 : 0;
    }
    publish_->setEnabled(ticked > 0);
    if (list_->topLevelItemCount() == 0) {
        status_->setText(!smart_->isChecked() ? Text::tr("Nothing to plot.")
                         : by_->currentIndex() == 0
                             ? Text::tr("No frame shaped like a sheet of paper was found. Name the title block, or the layer "
                                        "the frames are on, under Look for.")
                             : Text::tr("No frame was found by that name."));
    } else {
        status_->setText(Text::tr("%1 of %2 sheets").arg(ticked).arg(list_->topLevelItemCount()));
    }
}

void BatchPlotDialog::show_preview() {
    const QTreeWidgetItem* item = list_->currentItem();
    const std::size_t i = item == nullptr ? all_.size() : item->data(kSheet, Qt::UserRole).toULongLong();
    core::Vec2 lo;
    core::Vec2 hi;
    if (i >= all_.size() || !sheet_area(all_[i], lo, hi)) {
        preview_->clear();
        return;
    }
    const PlotSheet& s = all_[i];
    const double ratio = devicePixelRatioF();
    const QSizeF room(preview_->width() * ratio, preview_->height() * ratio);
    const double k = std::min(room.width() / s.spec.paper_w_mm, room.height() / s.spec.paper_h_mm);
    QImage img(std::max(1, static_cast<int>(s.spec.paper_w_mm * k)), std::max(1, static_cast<int>(s.spec.paper_h_mm * k)),
               QImage::Format_RGB32);
    img.fill(Qt::white);
    // The device's resolution is the paper's, so that a scale and the lineweights come out right.
    img.setDotsPerMeterX(static_cast<int>(k * 1000.0));
    img.setDotsPerMeterY(static_cast<int>(k * 1000.0));
    // One coarse tolerance for all the sheets of a size, so that one snapshot serves them.
    const double tolerance = std::max(core::length(hi - lo) / std::hypot(room.width(), room.height()) * 0.5, 1e-9);
    paint_plot(img, s.drawing->snapshot(s.space, tolerance), s.spec, lo, hi, s.drawing->images());
    QPixmap shown_sheet = QPixmap::fromImage(img);
    shown_sheet.setDevicePixelRatio(ratio);
    preview_->setPixmap(shown_sheet);
}

void BatchPlotDialog::move(int by) {
    QList<QTreeWidgetItem*> chosen = list_->selectedItems();
    std::vector<int> rows;
    for (QTreeWidgetItem* item : chosen) {
        rows.push_back(list_->indexOfTopLevelItem(item));
    }
    std::sort(rows.begin(), rows.end());
    if (by > 0) {
        std::reverse(rows.begin(), rows.end());
    }
    if (rows.empty() || rows.front() + by < 0 || rows.front() + by >= list_->topLevelItemCount()) {
        return;
    }
    QTreeWidgetItem* current = list_->currentItem();
    filling_ = true;
    const QSignalBlocker block(list_);
    for (const int r : rows) {
        QTreeWidgetItem* item = list_->takeTopLevelItem(r);
        list_->insertTopLevelItem(r + by, item);
    }
    list_->setCurrentItem(current);
    for (QTreeWidgetItem* item : chosen) {
        item->setSelected(true);
    }
    filling_ = false;
}

void BatchPlotDialog::add_drawings(const QStringList& paths) {
    QStringList failed;
    for (const QString& path : paths) {
        const std::string file = path.toStdString();
        if (std::any_of(drawings_.begin(), drawings_.end(), [&](const auto& d) { return d->path() == file; })) {
            continue; // in the list already
        }
        std::shared_ptr<PlotDrawing> d;
        QString error;
        (void)progress_(Text::tr("Reading %1…").arg(QFileInfo(path).fileName()),
                        [&](QString& e) {
                            d = PlotDrawing::load(path, e);
                            return d != nullptr;
                        },
                        error);
        if (d == nullptr) {
            failed << QFileInfo(path).fileName() + QStringLiteral(": ") + error;
        } else {
            drawings_.push_back(std::move(d));
        }
    }
    if (paths.isEmpty()) {
        return;
    }
    fill_names();
    refresh();
    if (!failed.isEmpty()) {
        QMessageBox box(QMessageBox::Warning, windowTitle(), Text::tr("These drawings could not be read:"), QMessageBox::Ok, this);
        box.setTextFormat(Qt::PlainText);
        box.setInformativeText(failed.join(QLatin1Char('\n')));
        box.exec();
    }
}

std::vector<PlotSheet> BatchPlotDialog::sheets() const {
    std::vector<PlotSheet> out;
    const std::string table = style_->currentData().toString().toStdString();
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        const QTreeWidgetItem* item = list_->topLevelItem(i);
        const auto at = item->data(kSheet, Qt::UserRole).toULongLong();
        if (item->checkState(kSheet) != Qt::Checked || at >= all_.size()) {
            continue;
        }
        PlotSheet s = all_[at];
        const core::Layout* layout = nullptr;
        for (const core::Layout& l : s.drawing->store().layouts()) {
            layout = l.id == s.space ? &l : layout;
        }
        if (layout == nullptr || layout->page.name.empty()) { // no page setup says otherwise
            s.spec.style_table = table;
            s.spec.style = table.empty() ? static_cast<PlotSpec::Style>(style_->currentIndex()) : PlotSpec::Style::None;
        }
        out.push_back(std::move(s));
    }
    return out;
}

void BatchPlotDialog::publish() {
    std::vector<PlotSheet> chosen = sheets();
    if (chosen.empty()) {
        return;
    }
    QSettings settings;
    settings.beginGroup(QStringLiteral("publish"));
    const QString folder = [&] {
        const QString last = settings.value(QStringLiteral("folder")).toString();
        if (!last.isEmpty() && QFileInfo(last).isDir()) {
            return last;
        }
        const std::string& path = chosen.front().drawing->path();
        return path.empty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                            : QFileInfo(QString::fromStdString(path)).absolutePath();
    }();
    PlotJob job;
    job.copies = copies_->value();
    const QString to = target_->currentData().toString();
    if (to == QLatin1String(kOnePdf)) {
        QString path = QFileDialog::getSaveFileName(
            this, Text::tr("Publish to PDF"),
            QDir(folder).filePath(QString::fromStdString(chosen.front().drawing->name()) + QStringLiteral(".pdf")),
            Text::tr("PDF (*.pdf)"));
        if (path.isEmpty()) {
            return;
        }
        if (QFileInfo(path).suffix().isEmpty()) {
            path += QStringLiteral(".pdf");
        }
        job.to = PlotJob::To::OnePdf;
        job.path = path.toStdString();
        settings.setValue(QStringLiteral("folder"), QFileInfo(path).absolutePath());
    } else if (to == QLatin1String(kEachPdf)) {
        const QString path = QFileDialog::getExistingDirectory(this, Text::tr("Folder for the PDF files"), folder);
        if (path.isEmpty()) {
            return;
        }
        job.to = PlotJob::To::PdfEach;
        job.path = path.toStdString();
        QStringList there;
        for (const std::string& f : sheet_files(chosen, job.path)) {
            if (QFileInfo::exists(QString::fromStdString(f))) {
                there << QFileInfo(QString::fromStdString(f)).fileName();
            }
        }
        if (!there.isEmpty()) {
            const auto more = there.size() - 10;
            there = there.mid(0, 10);
            if (more > 0) {
                there << Text::tr("and %1 more").arg(more);
            }
            QMessageBox box(QMessageBox::Question, windowTitle(), Text::tr("These files are there already. Replace them?"),
                            QMessageBox::Yes | QMessageBox::Cancel, this);
            box.setObjectName(QStringLiteral("PublishReplace"));
            box.setTextFormat(Qt::PlainText);
            box.setInformativeText(there.join(QLatin1Char('\n')));
            box.button(QMessageBox::Yes)->setText(Text::tr("Replace"));
            if (box.exec() != QMessageBox::Yes) {
                return;
            }
        }
        settings.setValue(QStringLiteral("folder"), path);
    } else {
        job.to = PlotJob::To::Printer;
        const std::string name = to.mid(8).toStdString();
        job.printer = name;
        if (const auto plotter = find_plotter(name)) {
            job.printer = plotter->device;
            for (PlotSheet& s : chosen) {
                s.spec.correct_x = plotter->scale_x;
                s.spec.correct_y = plotter->scale_y;
            }
        }
    }
    settings.setValue(QStringLiteral("to"), to);
    settings.setValue(QStringLiteral("order"), order_->currentIndex());
    settings.setValue(QStringLiteral("reverse"), reverse_->isChecked());
    settings.setValue(QStringLiteral("layouts"), layouts_->isChecked());
    if (plot_to(job, chosen)) {
        accept();
    }
}

bool BatchPlotDialog::plot_to(const PlotJob& job, const std::vector<PlotSheet>& chosen) {
    QProgressDialog progress(Text::tr("Publishing…"), Text::tr("Cancel"), 0, static_cast<int>(chosen.size()), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    std::atomic<std::size_t> at{0};
    std::atomic<bool> stop{false};
    std::atomic<bool> finished{false};
    int done = 0;
    QString error;
    core::threading::jthread worker([&] {
        done = plot_sheets(chosen, job, [&](std::size_t i) {
            at.store(i);
            return !stop.load();
        }, error);
        finished.store(true);
    });
    while (!finished.load()) {
        const std::size_t i = std::min(at.load(), chosen.size() - 1);
        progress.setValue(static_cast<int>(i));
        progress.setLabelText(Text::tr("Sheet %1 of %2: %3").arg(i + 1).arg(chosen.size()).arg(QString::fromStdString(chosen[i].name)));
        if (progress.wasCanceled()) {
            stop.store(true);
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    worker.join();
    progress.close();
    if (!error.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), Text::tr("Publish: %1").arg(error));
        return false;
    }
    report_ = "Published " + std::to_string(done) + (done == 1 ? " sheet to " : " sheets to ") +
              (job.to == PlotJob::To::Printer ? job.printer : job.path) + ".";
    if (stop.load()) {
        report_ += " Stopped before the end.";
    }
    return true;
}

} // namespace musacad::ui
