// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/main_window.hpp"
#include "musacad/ui/command_icons.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/command/command_processor.hpp"
#include "musacad/ui/translate.hpp"
#include <QApplication>
#include <QDialog>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QPointer>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace musacad::ui {
namespace {

class CommandPaletteList : public QListWidget {
public:
    using QListWidget::QListWidget;
protected:
    void paintEvent(QPaintEvent* event) override {
        QListWidget::paintEvent(event);
        if (count() == 0) {
            QPainter painter(viewport());
            painter.setPen(palette().color(QPalette::Disabled, QPalette::Text));
            painter.drawText(viewport()->rect().adjusted(16, 16, -16, -16), Qt::AlignCenter | Qt::TextWordWrap,
                             Text::tr("Right-click to add commands."));
        }
    }
};

class ToolPaletteCustomization : public QObject {
public:
    ToolPaletteCustomization(QTabWidget* tabs, const command::CommandRegistry& registry,
                             std::function<void(const QString&)> run, bool persist)
        : QObject(tabs), tabs_(tabs), registry_(registry), run_(std::move(run)), persist_(persist) {
        setObjectName(QStringLiteral("ToolPaletteCustomization"));
        for (int i = 0; i < tabs_->count(); ++i) {
            if (auto* list = qobject_cast<QListWidget*>(tabs_->widget(i))) connect_menu(list);
        }
        tabs_->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(tabs_->tabBar(), &QWidget::customContextMenuRequested, this, [this](QPoint at) {
            int index = tabs_->tabBar()->tabAt(at);
            if (index < 0) index = tabs_->currentIndex();
            show_menu(qobject_cast<QListWidget*>(tabs_->widget(index)), -1, tabs_->tabBar()->mapToGlobal(at));
        });
        tabs_->setMovable(true);
        if (persist_) restore(QSettings().value(QStringLiteral("tool_palettes/customization")).toMap());
        connect(tabs_->tabBar(), &QTabBar::tabMoved, this, [this] {
            save();
            QTimer::singleShot(0, this, [this] { reveal_current_tab(); });
        });
        connect(tabs_, &QTabWidget::currentChanged, this, [this] { save(); });
    }

    bool persist() const { return persist_; }
    void set_persist(bool on) { persist_ = on; }

    /// A palette of the program by its English name, which is what the settings keep.
    QString palette_name(int index) const {
        const QWidget* list = tabs_->widget(index);
        const QVariant name = list != nullptr ? list->property("paletteName") : QVariant();
        return name.isValid() ? name.toString() : tabs_->tabText(index);
    }

    QVariantMap state() const {
        QVariantList palettes;
        QStringList order;
        for (int i = 0; i < tabs_->count(); ++i) {
            const QString name = palette_name(i);
            order << name;
            auto* list = qobject_cast<QListWidget*>(tabs_->widget(i));
            if (!is_custom(list)) continue;
            QStringList commands;
            for (int row = 0; row < list->count(); ++row) commands << list->item(row)->data(Qt::UserRole).toString();
            palettes << QVariantMap{{QStringLiteral("name"), name}, {QStringLiteral("commands"), commands}};
        }
        return {{QStringLiteral("palettes"), palettes}, {QStringLiteral("order"), order},
                {QStringLiteral("current"), palette_name(tabs_->currentIndex())}};
    }

    void restore(const QVariantMap& saved) {
        const QScopedValueRollback<bool> guard(persist_, false);
        for (int i = tabs_->count() - 1; i >= 0; --i) {
            auto* list = qobject_cast<QListWidget*>(tabs_->widget(i));
            if (is_custom(list)) { tabs_->removeTab(i); delete list; }
        }
        for (const auto& entry : saved.value(QStringLiteral("palettes")).toList()) {
            const auto palette = entry.toMap();
            if (auto* list = add_palette(palette.value(QStringLiteral("name")).toString())) {
                add_commands(list, palette.value(QStringLiteral("commands")).toStringList());
            }
        }
        int place = 0;
        for (const auto& name : saved.value(QStringLiteral("order")).toStringList()) {
            for (int i = place; i < tabs_->count(); ++i) {
                if (palette_name(i) == name) { tabs_->tabBar()->moveTab(i, place++); break; }
            }
        }
        for (int i = 0; i < tabs_->count(); ++i) {
            if (palette_name(i) == saved.value(QStringLiteral("current")).toString()) tabs_->setCurrentIndex(i);
        }
        reveal_current_tab();
    }

    QListWidget* add_palette(const QString& text) {
        const QString name = text.trimmed();
        if (!valid_name(name, nullptr)) return nullptr;
        auto* list = new CommandPaletteList(tabs_);
        list->setProperty("customPalette", true);
        list->setAccessibleName(name);
        list->setAccessibleDescription(Text::tr("Right-click to add or remove commands. Drag tools to reorder them."));
        list->setIconSize(QSize(32, 32));
        list->setSpacing(2);
        list->setUniformItemSizes(true);
        list->setDragDropMode(QAbstractItemView::InternalMove);
        list->setDefaultDropAction(Qt::MoveAction);
        list->installEventFilter(this);
        connect_menu(list);
        connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { activate(item); });
        connect(list->model(), &QAbstractItemModel::rowsMoved, this, [this] { save(); });
        tabs_->addTab(list, name);
        tabs_->setCurrentWidget(list);
        save();
        return list;
    }

    bool rename_palette(QListWidget* list, const QString& text) {
        const QString name = text.trimmed();
        if (!is_custom(list) || !valid_name(name, list)) return false;
        tabs_->setTabText(tabs_->indexOf(list), name);
        list->setAccessibleName(name);
        save();
        return true;
    }

    void add_commands(QListWidget* list, const QStringList& commands) {
        if (!is_custom(list)) return;
        for (const auto& text : commands) {
            const QString raw = text.trimmed().toUpper();
            if (raw.isEmpty()) continue;
            const auto* info = registry_.find("." + raw.toStdString());
            const QString name = info ? QString::fromStdString(info->name) : raw;
            bool exists = false;
            for (int row = 0; row < list->count(); ++row) exists |= list->item(row)->data(Qt::UserRole).toString() == name;
            if (exists) continue;
            auto* item = new QListWidgetItem(info ? ribbon_icon(QString::fromStdString(info->icon)) : QIcon(), name, list);
            item->setData(Qt::UserRole, name);
            item->setToolTip(info ? shown(info->description)
                                 : Text::tr("This command is not available in this version."));
            if (info == nullptr) item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
        }
        save();
    }

    void move_tool(QListWidget* list, int row, int delta) {
        if (!is_custom(list) || row < 0 || row + delta < 0 || row + delta >= list->count()) return;
        auto* item = list->takeItem(row);
        list->insertItem(row + delta, item);
        list->setCurrentItem(item);
        save();
    }

    void remove_tool(QListWidget* list, int row) {
        if (!is_custom(list) || row < 0 || row >= list->count()) return;
        delete list->takeItem(row);
        save();
    }

    void name_dialog(QListWidget* rename = nullptr) {
        QInputDialog dialog(tabs_);
        dialog.setObjectName(rename ? QStringLiteral("RenamePaletteDialog") : QStringLiteral("NewPaletteDialog"));
        dialog.setWindowTitle(rename ? Text::tr("Rename Palette") : Text::tr("New Palette"));
        dialog.setLabelText(Text::tr("Palette name:"));
        dialog.setTextValue(rename ? tabs_->tabText(tabs_->indexOf(rename)) : QString());
        if (dialog.exec() != QDialog::Accepted) return;
        const QString name = dialog.textValue().trimmed();
        if (!valid_name(name, rename)) {
            QMessageBox::information(tabs_, Text::tr("Tool Palettes"), name.isEmpty()
                ? Text::tr("Enter a palette name.") : Text::tr("A palette with this name already exists."));
            return;
        }
        if (rename) rename_palette(rename, name);
        else add_palette(name);
    }

    void delete_palette(QListWidget* list) {
        if (!is_custom(list)) return;
        const QString name = tabs_->tabText(tabs_->indexOf(list));
        QMessageBox dialog(QMessageBox::Question, Text::tr("Delete Palette"),
                           Text::tr("Delete palette \"%1\" and its tools?").arg(name),
                           QMessageBox::Yes | QMessageBox::No, tabs_);
        dialog.setObjectName(QStringLiteral("DeletePaletteDialog"));
        dialog.setDefaultButton(QMessageBox::No);
        if (dialog.exec() != QMessageBox::Yes) return;
        tabs_->removeTab(tabs_->indexOf(list));
        delete list;
        save();
    }

    void command_dialog(QListWidget* palette) {
        if (!is_custom(palette)) return;
        QDialog dialog(tabs_);
        dialog.setObjectName(QStringLiteral("AddPaletteCommandsDialog"));
        dialog.setWindowTitle(Text::tr("Add Commands"));
        dialog.resize(520, 500);
        auto* layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(Text::tr("Choose commands to add to this palette."), &dialog));
        auto* search = new QLineEdit(&dialog);
        search->setObjectName(QStringLiteral("PaletteCommandSearch"));
        search->setPlaceholderText(Text::tr("Search commands"));
        search->setAccessibleName(Text::tr("Search commands"));
        search->setClearButtonEnabled(true);
        layout->addWidget(search);
        auto* list = new QListWidget(&dialog);
        list->setObjectName(QStringLiteral("PaletteCommandList"));
        list->setAccessibleName(Text::tr("Commands"));
        layout->addWidget(list);
        auto commands = registry_.commands();
        std::sort(commands.begin(), commands.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        for (const auto& command : commands) {
            const QString name = QString::fromStdString(command.name);
            const auto* info = registry_.find("." + command.name);
            if (info == nullptr) continue;
            auto* item = new QListWidgetItem(ribbon_icon(QString::fromStdString(info->icon)), name, list);
            item->setToolTip(shown(command.description));
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Unchecked);
            for (int row = 0; row < palette->count(); ++row) {
                if (palette->item(row)->data(Qt::UserRole).toString() == name) {
                    item->setCheckState(Qt::Checked);
                    item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
                }
            }
        }
        connect(search, &QLineEdit::textChanged, &dialog, [list](const QString& text) {
            for (int row = 0; row < list->count(); ++row) {
                auto* item = list->item(row);
                item->setHidden(!item->text().contains(text, Qt::CaseInsensitive) && !item->toolTip().contains(text, Qt::CaseInsensitive));
            }
        });
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        buttons->button(QDialogButtonBox::Ok)->setText(Text::tr("Add"));
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        search->setFocus();
        if (dialog.exec() != QDialog::Accepted) return;
        QStringList chosen;
        for (int row = 0; row < list->count(); ++row) {
            auto* item = list->item(row);
            if (item->checkState() == Qt::Checked && (item->flags() & Qt::ItemIsEnabled)) chosen << item->text();
        }
        add_commands(palette, chosen);
    }

    void save() const {
        if (persist_) QSettings().setValue(QStringLiteral("tool_palettes/customization"), state());
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        auto* list = qobject_cast<QListWidget*>(watched);
        if (list && event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
                activate(list->currentItem());
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    void reveal_current_tab() {
        auto* bar = tabs_->tabBar();
        const int current = bar->currentIndex();
        if (!bar->isVisible() || current < 0 || bar->count() < 2 || QApplication::mouseButtons() != Qt::NoButton ||
            bar->rect().contains(bar->tabRect(current))) return;
        // Qt can retain the old scroll position after moving the selected tab.
        // Reselect it without changing the page or emitting workspace changes.
        const QSignalBlocker block(bar);
        bar->setCurrentIndex((current + 1) % bar->count());
        bar->setCurrentIndex(current);
    }
    bool is_custom(QListWidget* list) const { return list && list->property("customPalette").toBool(); }
    bool valid_name(const QString& name, QWidget* except) const {
        if (name.isEmpty()) return false;
        for (int i = 0; i < tabs_->count(); ++i) {
            if (tabs_->widget(i) != except && (tabs_->tabText(i).compare(name, Qt::CaseInsensitive) == 0 ||
                                               palette_name(i).compare(name, Qt::CaseInsensitive) == 0)) return false;
        }
        return true;
    }
    void activate(QListWidgetItem* item) {
        if (item && (item->flags() & Qt::ItemIsEnabled)) run_(QStringLiteral(".") + item->data(Qt::UserRole).toString());
    }
    void connect_menu(QListWidget* list) {
        list->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(list, &QWidget::customContextMenuRequested, this, [this, list](QPoint at) {
            show_menu(list, list->row(list->itemAt(at)), list->viewport()->mapToGlobal(at));
        });
    }
    void show_menu(QListWidget* list, int row, QPoint global) {
        QMenu menu(tabs_);
        menu.setObjectName(QStringLiteral("ToolPaletteMenu"));
        menu.addAction(Text::tr("New Palette..."), this, [this] { name_dialog(); });
        if (is_custom(list)) {
            menu.addAction(Text::tr("Rename Palette..."), this, [this, list] { name_dialog(list); });
            menu.addAction(Text::tr("Delete Palette..."), this, [this, list] { delete_palette(list); });
            menu.addSeparator();
            menu.addAction(Text::tr("Add Commands..."), this, [this, list] { command_dialog(list); });
            if (row >= 0) {
                menu.addSeparator();
                menu.addAction(Text::tr("Remove Tool"), this, [this, list, row] { remove_tool(list, row); });
                auto* up = menu.addAction(Text::tr("Move Up"), this, [this, list, row] { move_tool(list, row, -1); });
                auto* down = menu.addAction(Text::tr("Move Down"), this, [this, list, row] { move_tool(list, row, 1); });
                up->setEnabled(row > 0);
                down->setEnabled(row + 1 < list->count());
            }
        }
        menu.exec(global);
    }
    QTabWidget* tabs_;
    const command::CommandRegistry& registry_;
    std::function<void(const QString&)> run_;
    bool persist_;
};

} // namespace

void MainWindow::init_custom_tool_palettes(QTabWidget* tabs, bool persist) {
    new ToolPaletteCustomization(tabs, processor_->registry(), [this](const QString& command) {
        command_widget_->focus_input();
        processor_->start_command(command.toStdString());
    }, persist);
}

bool MainWindow::selftest_tool_palettes() {
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] tool palettes %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const auto pump = [](auto predicate) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 1500) {
            QCoreApplication::processEvents();
            if (predicate()) return true;
            QThread::msleep(2);
        }
        return false;
    };
    auto* tabs = qobject_cast<QTabWidget*>(tool_palettes_dock_->widget());
    auto* editor = dynamic_cast<ToolPaletteCustomization*>(tabs->findChild<QObject*>(QStringLiteral("ToolPaletteCustomization")));
    if (!editor) { check(false, "customization is available"); return false; }
    const auto original = editor->state();
    const bool persist = editor->persist();
    const bool visible = tool_palettes_dock_->isVisible();
    const int initial_count = tabs->count();
    QSettings settings;
    const QString key = QStringLiteral("tool_palettes/customization");
    const bool had_settings = settings.contains(key);
    const auto original_settings = settings.value(key);
    const auto restore_original = [&] {
        editor->set_persist(false);
        editor->restore(original);
        editor->set_persist(persist);
        if (had_settings) settings.setValue(key, original_settings); else settings.remove(key);
        settings.sync();
        show_tool_palettes(visible);
        processor_->cancel();
    };
    editor->set_persist(true);
    show_tool_palettes(true);
    activateWindow();
    pump([this] { return isActiveWindow(); });

    class DialogDriver : public QObject {
    public:
        QString name;
        std::function<void(QDialog*)> edit;
        bool used = false;
        bool eventFilter(QObject* watched, QEvent* event) override {
            if (!used && event->type() == QEvent::Show) {
                auto* dialog = qobject_cast<QDialog*>(watched);
                if (dialog && dialog->objectName() == name) {
                    used = true;
                    QTimer::singleShot(0, dialog, [this, dialog] { edit(dialog); });
                }
            }
            return false;
        }
    };
    const auto drive = [](const QString& name, std::function<void(QDialog*)> edit, auto open) {
        DialogDriver driver;
        driver.name = name;
        driver.edit = std::move(edit);
        qApp->installEventFilter(&driver);
        open();
        qApp->removeEventFilter(&driver);
        return driver.used;
    };
    class MenuDriver : public QObject {
    public:
        bool used = false;
        bool eventFilter(QObject* watched, QEvent* event) override {
            if (!used && event->type() == QEvent::Show) {
                auto* menu = qobject_cast<QMenu*>(watched);
                if (menu && menu->objectName() == QStringLiteral("ToolPaletteMenu")) {
                    used = true;
                    QTimer::singleShot(0, menu, [menu] {
                        menu->close();
                        for (auto* action : menu->actions()) {
                            if (action->text() == Text::tr("New Palette...")) { action->trigger(); break; }
                        }
                    });
                }
            }
            return false;
        }
    };
    const auto find = [tabs, editor](const QString& name) -> QListWidget* {
        for (int i = 0; i < tabs->count(); ++i) if (editor->palette_name(i) == name) return qobject_cast<QListWidget*>(tabs->widget(i));
        return nullptr;
    };
    check(drive(QStringLiteral("NewPaletteDialog"), [](QDialog* dialog) {
        static_cast<QInputDialog*>(dialog)->setTextValue(QStringLiteral("Cancelled palette")); dialog->reject();
    }, [&] { editor->name_dialog(); }) && editor->state() == original, "cancelling New Palette keeps the current palettes");
    MenuDriver menu_driver;
    qApp->installEventFilter(&menu_driver);
    const bool created = drive(QStringLiteral("NewPaletteDialog"), [](QDialog* dialog) {
        static_cast<QInputDialog*>(dialog)->setTextValue(QStringLiteral("  My tools  ")); dialog->accept();
    }, [&] {
        QMetaObject::invokeMethod(find(QStringLiteral("Draw")), "customContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, QPoint(12, 12)));
    });
    qApp->removeEventFilter(&menu_driver);
    check(menu_driver.used && created && tabs->count() == initial_count + 1 && find(QStringLiteral("My tools")),
          "New Palette from the shortcut menu creates a named tab");
    auto* tools = find(QStringLiteral("My tools"));
    if (!tools) { restore_original(); return false; }
    check(editor->add_palette(QStringLiteral("my TOOLS")) == nullptr && editor->add_palette(QStringLiteral("Draw")) == nullptr &&
          editor->add_palette(QStringLiteral("  ")) == nullptr, "duplicate and blank names are rejected");
    editor->add_commands(tools, {QStringLiteral("LINE"), QStringLiteral("CIRCLE"), QStringLiteral("L")});
    check(tools->count() == 2 && tools->item(0)->text() == QStringLiteral("LINE"), "command aliases normalize without duplicate tools");
    tools->setCurrentRow(1);
    processor_->start_command("LINE");
    tools->setFocus(Qt::OtherFocusReason);
    pump([tools] { return tools->hasFocus(); });
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
    QApplication::sendEvent(tools, &enter);
    check(processor_->has_active_command() && processor_->current_prompt().find("center point for circle") != std::string::npos, "Enter starts a palette tool during another command");
    processor_->cancel();
    QMetaObject::invokeMethod(tools, "itemClicked", Qt::DirectConnection, Q_ARG(QListWidgetItem*, tools->item(0)));
    check(processor_->has_active_command() && processor_->current_prompt().find("first point") != std::string::npos, "clicking a tool starts its command");
    processor_->cancel();
    editor->move_tool(tools, 0, 1);
    check(tools->item(0)->text() == QStringLiteral("CIRCLE"), "tools can move up and down");
    const bool moved = tools->model()->moveRows({}, 0, 1, {}, tools->count());
    check(moved && tools->item(0)->text() == QStringLiteral("LINE") &&
          settings.value(key).toMap() == editor->state(), "drag reordering saves the new tool order");

    const auto before_add = editor->state();
    const auto choose = [&](bool accept) {
        return drive(QStringLiteral("AddPaletteCommandsDialog"), [&, accept](QDialog* dialog) {
            auto* search = dialog->findChild<QLineEdit*>(QStringLiteral("PaletteCommandSearch"));
            auto* list = dialog->findChild<QListWidget*>(QStringLiteral("PaletteCommandList"));
            search->setText(QStringLiteral("OFFSET"));
            bool selected = false;
            bool hidden = false;
            for (int row = 0; row < list->count(); ++row) {
                auto* item = list->item(row);
                if (item->text() == QStringLiteral("OFFSET") && !item->isHidden()) { item->setCheckState(Qt::Checked); selected = true; }
                if (item->text() == QStringLiteral("CIRCLE")) hidden = item->isHidden();
            }
            check(selected && hidden, "the command picker searches available tools");
            if (accept) dialog->accept(); else dialog->reject();
        }, [&] { editor->command_dialog(tools); });
    };
    check(choose(false) && editor->state() == before_add, "cancelling Add Commands changes nothing");
    check(choose(true) && tools->count() == 3 && tools->item(2)->text() == QStringLiteral("OFFSET"), "Add Commands appends selected tools");
    check(drive(QStringLiteral("RenamePaletteDialog"), [](QDialog* dialog) {
        static_cast<QInputDialog*>(dialog)->setTextValue(QStringLiteral("Sketching")); dialog->accept();
    }, [&] { editor->name_dialog(tools); }) && find(QStringLiteral("Sketching")) == tools, "Rename Palette keeps its tools");
    tabs->tabBar()->moveTab(tabs->indexOf(tools), 0);
    check(tabs->tabText(0) == QStringLiteral("Sketching") && settings.value(key).toMap() == editor->state(),
          "palette tab order is saved");
    check(pump([tabs] { return tabs->tabBar()->rect().contains(tabs->tabBar()->tabRect(tabs->currentIndex()).center()); }),
          "the selected palette tab stays visible after moving it");
    const auto saved = editor->state();
    QTemporaryDir directory;
    {
        QSettings file(directory.filePath(QStringLiteral("palettes.ini")), QSettings::IniFormat);
        file.setValue(key, saved); file.sync();
        check(file.status() == QSettings::NoError, "palette settings are written");
    }
    editor->restore(original);
    {
        QSettings file(directory.filePath(QStringLiteral("palettes.ini")), QSettings::IniFormat);
        editor->restore(file.value(key).toMap());
    }
    tools = find(QStringLiteral("Sketching"));
    check(tools && editor->state() == saved, "palettes, tools, order, and current tab reopen from saved settings");
    check(pump([tabs] { return tabs->tabBar()->rect().contains(tabs->tabBar()->tabRect(tabs->currentIndex()).center()); }),
          "the restored current palette tab is visible");
    {
        QTabWidget reopened;
        for (const auto& name : {"Draw", "Modify", "Annotation", "Hatches and Fills", "Blocks"}) {
            reopened.addTab(new QListWidget(&reopened), QString::fromLatin1(name));
        }
        auto* loaded = new ToolPaletteCustomization(&reopened, processor_->registry(), [](const QString&) {}, true);
        check(loaded->state() == saved, "a new palette window restores the saved user profile");
    }
    if (tools) {
        editor->add_commands(tools, {QStringLiteral("FUTURECOMMAND")});
        check(tools->count() == 4 && !(tools->item(3)->flags() & Qt::ItemIsEnabled), "unavailable saved commands remain visible and disabled");
        QMetaObject::invokeMethod(tools, "itemClicked", Qt::DirectConnection, Q_ARG(QListWidgetItem*, tools->item(3)));
        check(!processor_->has_active_command(), "an unavailable tool cannot start a command");
        editor->remove_tool(tools, 3);
        check(tools->count() == 3, "tools can be removed");
        const auto before_delete = editor->state();
        check(drive(QStringLiteral("DeletePaletteDialog"), [](QDialog* dialog) {
            static_cast<QMessageBox*>(dialog)->button(QMessageBox::No)->click();
        }, [&] { editor->delete_palette(tools); }) && editor->state() == before_delete, "declining Delete Palette keeps all tools");
        if (qEnvironmentVariableIsSet("MUSACAD_TOOL_PALETTES_SHOT")) {
            QCoreApplication::processEvents();
            tool_palettes_dock_->grab().save(qEnvironmentVariable("MUSACAD_TOOL_PALETTES_SHOT"));
        }
        QPointer<QListWidget> removed = tools;
        check(drive(QStringLiteral("DeletePaletteDialog"), [](QDialog* dialog) {
            static_cast<QMessageBox*>(dialog)->button(QMessageBox::Yes)->click();
        }, [&] { editor->delete_palette(tools); }) && removed.isNull() && tabs->count() == initial_count,
              "confirming Delete Palette removes only the custom palette");
    }
    check(find(QStringLiteral("Draw")) && find(QStringLiteral("Blocks")), "the built-in palettes remain available");
    restore_original();
    return all;
}

} // namespace musacad::ui
