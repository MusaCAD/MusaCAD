// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/plot_styles.hpp"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include "musacad/core/io/dxf.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {

namespace io = core::io;

QString& folder_override() {
    static QString folder;
    return folder;
}

bool write_table(const QString& path, const io::PlotStyleTable& table) {
    const std::string bytes = io::write_plot_styles(table);
    QSaveFile f(path); // whole or not at all: a plot may be reading it
    return f.open(QIODevice::WriteOnly) && f.write(bytes.data(), static_cast<qint64>(bytes.size())) == static_cast<qint64>(bytes.size()) &&
           f.commit();
}

bool read_table(const QString& path, io::PlotStyleTable& table, std::string& error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        error = "The file cannot be opened.";
        return false;
    }
    const QByteArray bytes = f.readAll();
    return io::parse_plot_styles(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())), table, error);
}

QIcon swatch(const core::Rgb c) {
    QPixmap px(14, 14);
    px.fill(QColor(c.r, c.g, c.b));
    return {px};
}

} // namespace

void set_plot_styles_folder(const QString& folder) {
    folder_override() = folder;
}

QString plot_styles_folder() {
    const QString folder = !folder_override().isEmpty()
                               ? folder_override()
                               : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/Plot Styles");
    if (!QFileInfo::exists(folder) && QDir().mkpath(folder)) {
        for (const io::StandardPlotStyles& t : io::standard_plot_styles()) {
            (void)write_table(folder + u'/' + QString::fromLatin1(t.file), t.table);
        }
    }
    return folder;
}

std::vector<std::string> plot_style_files() {
    std::vector<std::string> names;
    const QDir dir(plot_styles_folder(), QStringLiteral("*.ctb"), QDir::Name | QDir::IgnoreCase, QDir::Files);
    for (const QString& n : dir.entryList()) {
        names.push_back(n.toStdString());
    }
    return names;
}

std::shared_ptr<const io::PlotStyleTable> find_plot_style(const std::string& name) {
    if (name.empty()) {
        return nullptr;
    }
    const QString given = QString::fromStdString(name);
    const QString in_folder = QDir(plot_styles_folder()).filePath(given);
    auto table = std::make_shared<io::PlotStyleTable>();
    std::string error;
    for (const QString& path : {in_folder, given}) {
        if (QFileInfo(path).isFile()) {
            return read_table(path, *table, error) ? table : nullptr;
        }
    }
    for (const io::StandardPlotStyles& t : io::standard_plot_styles()) {
        if (given.compare(QString::fromLatin1(t.file), Qt::CaseInsensitive) == 0) {
            *table = t.table;
            return table;
        }
    }
    return nullptr;
}

bool edit_plot_style(QWidget* parent, const QString& path, const ColorPicker& pick) {
    io::PlotStyleTable table;
    std::string error;
    if (!read_table(path, table, error)) {
        QMessageBox::warning(parent, Text::tr("Plot Style Table Editor"), shown(error));
        return false;
    }
    QDialog dlg(parent);
    dlg.setObjectName(QStringLiteral("PlotStyleEditor"));
    dlg.setWindowTitle(Text::tr("Plot Style Table Editor - %1").arg(QFileInfo(path).fileName()));
    auto* outer = new QVBoxLayout(&dlg);
    auto* top = new QFormLayout;
    auto* description = new QLineEdit(QString::fromStdString(table.description), &dlg);
    top->addRow(Text::tr("Description"), description);
    outer->addLayout(top);

    auto* body = new QHBoxLayout;
    outer->addLayout(body, 1);
    auto* list = new QListWidget(&dlg);
    list->setObjectName(QStringLiteral("PlotStyleColors"));
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    for (std::size_t i = 0; i < table.styles.size(); ++i) {
        const core::Rgb c = io::dxf_aci_to_rgb(static_cast<long>(i + 1));
        new QListWidgetItem(swatch(c), Text::tr("Color %1").arg(i + 1), list);
    }
    body->addWidget(list);

    auto* side = new QVBoxLayout;
    body->addLayout(side, 1);
    auto* form = new QFormLayout;
    side->addLayout(form);
    auto* color = new QComboBox(&dlg);
    color->addItems({Text::tr("Use object color"), Text::tr("Black"), Text::tr("Select Color...")});
    form->addRow(Text::tr("Color"), color);
    auto* gray = new QCheckBox(Text::tr("Convert to grayscale"), &dlg);
    form->addRow(QString(), gray);
    auto* screen = new QSpinBox(&dlg);
    screen->setRange(0, 100);
    screen->setSuffix(QStringLiteral(" %"));
    screen->setToolTip(Text::tr("How strong the color is printed. 100 % is the full color, 0 % is white."));
    form->addRow(Text::tr("Screening"), screen);
    auto* weight = new QComboBox(&dlg);
    weight->addItem(Text::tr("Use object lineweight"), 0.0);
    for (const double w : {0.05, 0.09, 0.10, 0.13, 0.15, 0.18, 0.20, 0.25, 0.30, 0.35, 0.40, 0.45, 0.50, 0.53,
                           0.60, 0.65, 0.70, 0.80, 0.90, 1.00, 1.06, 1.20, 1.40, 1.58, 2.00, 2.11}) {
        weight->addItem(QStringLiteral("%1 mm").arg(w, 0, 'f', 2), w);
    }
    form->addRow(Text::tr("Lineweight"), weight);
    auto* ends = new QComboBox(&dlg);
    ends->addItem(Text::tr("Use object end style"), io::PlotStyle::kObjectEnd);
    ends->addItem(Text::tr("Butt"), 0);
    ends->addItem(Text::tr("Square"), 1);
    ends->addItem(Text::tr("Round"), 2);
    form->addRow(Text::tr("Line end style"), ends);
    auto* note = new QLabel(Text::tr("The settings are for all the colors selected in the list."), &dlg);
    note->setWordWrap(true);
    side->addWidget(note);
    side->addStretch(1);

    const auto selected = [list] {
        std::vector<std::size_t> rows;
        for (const QModelIndex& i : list->selectionModel()->selectedRows()) {
            rows.push_back(static_cast<std::size_t>(i.row()));
        }
        std::sort(rows.begin(), rows.end());
        return rows;
    };
    // The controls show the first colour selected.
    const auto show = [&] {
        const std::vector<std::size_t> rows = selected();
        for (QWidget* w : std::initializer_list<QWidget*>{color, gray, screen, weight, ends}) {
            w->setEnabled(!rows.empty());
        }
        if (rows.empty()) {
            return;
        }
        const io::PlotStyle& s = table.styles[rows.front()];
        const QSignalBlocker b1(color);
        const QSignalBlocker b2(gray);
        const QSignalBlocker b3(screen);
        const QSignalBlocker b4(weight);
        const QSignalBlocker b5(ends);
        const bool other = s.color && !(*s.color == core::Rgb{0, 0, 0});
        color->setItemIcon(2, other ? swatch(*s.color) : QIcon());
        color->setItemText(2, other ? Text::tr("Select Color... (%1, %2, %3)").arg(s.color->r).arg(s.color->g).arg(s.color->b)
                                    : Text::tr("Select Color..."));
        color->setCurrentIndex(!s.color ? 0 : other ? 2 : 1);
        gray->setChecked(s.grayscale);
        screen->setValue(s.screen);
        int at = 0;
        for (int i = 0; i < weight->count(); ++i) {
            at = std::abs(weight->itemData(i).toDouble() - s.lineweight) < 0.0005 ? i : at;
        }
        if (at == 0 && s.lineweight > 0.0) { // a width of the table's own
            weight->addItem(QStringLiteral("%1 mm").arg(s.lineweight, 0, 'f', 2), s.lineweight);
            at = weight->count() - 1;
        }
        weight->setCurrentIndex(at);
        const int end = ends->findData(s.end_style);
        ends->setCurrentIndex(end < 0 ? 0 : end);
    };
    const auto change = [&](auto&& f) {
        for (const std::size_t i : selected()) {
            f(table.styles[i]);
        }
    };
    QObject::connect(list, &QListWidget::itemSelectionChanged, &dlg, show);
    QObject::connect(color, &QComboBox::activated, &dlg, [&](int i) {
        const std::vector<std::size_t> rows = selected();
        if (rows.empty()) {
            return;
        }
        std::optional<core::Rgb> c;
        if (i == 1) {
            c = core::Rgb{0, 0, 0};
        } else if (i == 2) {
            core::Rgb wanted = table.styles[rows.front()].color.value_or(io::dxf_aci_to_rgb(static_cast<long>(rows.front() + 1)));
            if (!pick || !pick(&dlg, wanted)) {
                show();
                return;
            }
            c = wanted;
        }
        change([&](io::PlotStyle& s) { s.color = c; });
        show();
    });
    QObject::connect(gray, &QCheckBox::toggled, &dlg, [&](bool on) { change([&](io::PlotStyle& s) { s.grayscale = on; }); });
    QObject::connect(screen, &QSpinBox::valueChanged, &dlg, [&](int v) { change([&](io::PlotStyle& s) { s.screen = v; }); });
    QObject::connect(weight, &QComboBox::activated, &dlg, [&](int i) {
        const double w = weight->itemData(i).toDouble();
        change([&](io::PlotStyle& s) { s.lineweight = w; });
    });
    QObject::connect(ends, &QComboBox::activated, &dlg, [&](int i) {
        const int e = ends->itemData(i).toInt();
        change([&](io::PlotStyle& s) { s.end_style = e; });
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    outer->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    list->setCurrentRow(0);
    show();
    dlg.resize(560, 460);
    if (dlg.exec() != QDialog::Accepted) {
        return false;
    }
    table.description = description->text().toStdString();
    if (!write_table(path, table)) {
        QMessageBox::warning(parent, Text::tr("Plot Style Table Editor"), Text::tr("The file cannot be written."));
        return false;
    }
    return true;
}

void open_plot_style_manager(QWidget* parent, const ColorPicker& pick) {
    auto* dlg = new QDialog(parent);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setObjectName(QStringLiteral("PlotStyleManager"));
    dlg->setWindowTitle(Text::tr("Plot Style Manager"));
    auto* outer = new QVBoxLayout(dlg);
    auto* about = new QLabel(Text::tr("A plot style table says how each color plots: in which color, how strong and how wide. "
                                      "Choose one in the Plot window. AutoCAD's .ctb files can be used here too."),
                             dlg);
    about->setWordWrap(true);
    outer->addWidget(about);
    auto* body = new QHBoxLayout;
    outer->addLayout(body, 1);
    auto* list = new QListWidget(dlg);
    body->addWidget(list, 1);
    auto* side = new QVBoxLayout;
    body->addLayout(side);
    auto* status = new QLabel(dlg);
    status->setWordWrap(true);
    outer->addWidget(status);

    const auto name = [list] { return list->currentItem() == nullptr ? QString() : list->currentItem()->text(); };
    const auto path_of = [](const QString& file) { return QDir(plot_styles_folder()).filePath(file); };
    const auto refill = [list](const QString& keep) {
        list->clear();
        for (const std::string& n : plot_style_files()) {
            list->addItem(QString::fromStdString(n));
        }
        const QList<QListWidgetItem*> found = list->findItems(keep, Qt::MatchExactly);
        list->setCurrentItem(found.isEmpty() ? list->item(0) : found.front());
    };
    QObject::connect(list, &QListWidget::currentItemChanged, dlg, [status, path_of](QListWidgetItem* item) {
        io::PlotStyleTable t;
        std::string error;
        status->setText(item == nullptr ? QString()
                        : read_table(path_of(item->text()), t, error) ? QString::fromStdString(t.description)
                                                                      : shown(error));
    });
    // A name for a table that is not there yet; empty when cancelled.
    const auto new_name = [dlg, path_of](const QString& title, const QString& suggested) -> QString {
        bool ok = false;
        QString n = QInputDialog::getText(dlg, title, Text::tr("Name of the plot style table:"), QLineEdit::Normal, suggested, &ok).trimmed();
        if (!ok || n.isEmpty()) {
            return {};
        }
        if (!n.endsWith(QStringLiteral(".ctb"), Qt::CaseInsensitive)) {
            n += QStringLiteral(".ctb");
        }
        if (n.contains(u'/') || n.contains(u'\\') || n.contains(u':')) {
            QMessageBox::warning(dlg, title, Text::tr("The name cannot have / \\ or : in it."));
            return {};
        }
        if (QFileInfo::exists(path_of(n))) {
            QMessageBox::warning(dlg, title, Text::tr("There is already a plot style table named %1.").arg(n));
            return {};
        }
        return n;
    };

    const auto button = [&](const QString& text) {
        auto* b = new QPushButton(text, dlg);
        side->addWidget(b);
        return b;
    };
    auto* add = button(Text::tr("New..."));
    auto* edit = button(Text::tr("Edit..."));
    auto* copy = button(Text::tr("Copy..."));
    auto* import = button(Text::tr("Import..."));
    auto* remove = button(Text::tr("Delete"));
    auto* open = button(Text::tr("Open Folder"));
    side->addStretch(1);
    auto* close = button(Text::tr("Close"));

    QObject::connect(add, &QPushButton::clicked, dlg, [=] {
        const QString n = new_name(Text::tr("New Plot Style Table"), Text::tr("My plot styles"));
        if (n.isEmpty()) {
            return;
        }
        if (!write_table(path_of(n), io::PlotStyleTable::as_drawn())) {
            QMessageBox::warning(dlg, Text::tr("New Plot Style Table"), Text::tr("The file cannot be written."));
            return;
        }
        refill(n);
        (void)edit_plot_style(dlg, path_of(n), pick);
        refill(n);
    });
    QObject::connect(edit, &QPushButton::clicked, dlg, [=] {
        if (const QString n = name(); !n.isEmpty()) {
            (void)edit_plot_style(dlg, path_of(n), pick);
            refill(n);
        }
    });
    QObject::connect(list, &QListWidget::itemDoubleClicked, edit, &QPushButton::click);
    QObject::connect(copy, &QPushButton::clicked, dlg, [=] {
        const QString from = name();
        if (from.isEmpty()) {
            return;
        }
        const QString n = new_name(Text::tr("Copy Plot Style Table"), Text::tr("%1 copy").arg(QFileInfo(from).completeBaseName()));
        if (!n.isEmpty()) {
            (void)QFile::copy(path_of(from), path_of(n));
            refill(n);
        }
    });
    QObject::connect(import, &QPushButton::clicked, dlg, [=] {
        const QString from = QFileDialog::getOpenFileName(dlg, Text::tr("Import Plot Style Table"), {},
                                                          Text::tr("Plot style tables (*.ctb)"));
        if (from.isEmpty()) {
            return;
        }
        io::PlotStyleTable t;
        std::string error;
        if (!read_table(from, t, error)) {
            QMessageBox::warning(dlg, Text::tr("Import Plot Style Table"), shown(error));
            return;
        }
        if (t.named) {
            QMessageBox::warning(dlg, Text::tr("Import Plot Style Table"),
                                 Text::tr("This table has named plot styles (.stb). Only tables by color (.ctb) can be used."));
            return;
        }
        const QString n = QFileInfo(from).fileName();
        if (QFileInfo::exists(path_of(n))) {
            if (QMessageBox::question(dlg, Text::tr("Import Plot Style Table"),
                                      Text::tr("%1 is already there. Replace it?").arg(n)) != QMessageBox::Yes) {
                return;
            }
        }
        if (QFileInfo(from).absoluteFilePath() != QFileInfo(path_of(n)).absoluteFilePath() && !write_table(path_of(n), t)) {
            QMessageBox::warning(dlg, Text::tr("Import Plot Style Table"), Text::tr("The file cannot be written."));
        }
        refill(n);
    });
    QObject::connect(remove, &QPushButton::clicked, dlg, [=] {
        const QString n = name();
        if (!n.isEmpty() && QMessageBox::question(dlg, Text::tr("Plot Style Manager"), Text::tr("Delete %1?").arg(n)) == QMessageBox::Yes) {
            (void)QFile::remove(path_of(n));
            refill({});
        }
    });
    QObject::connect(open, &QPushButton::clicked, dlg, [] { QDesktopServices::openUrl(QUrl::fromLocalFile(plot_styles_folder())); });
    QObject::connect(close, &QPushButton::clicked, dlg, &QDialog::close);
    refill({});
    dlg->resize(460, 360);
    dlg->show();
}

} // namespace musacad::ui
