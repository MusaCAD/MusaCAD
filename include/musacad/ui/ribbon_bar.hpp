// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <QColor>
#include <QFrame>
#include <QWidget>
#include <QVariantMap>

class QAction;
class QHBoxLayout;
class QIcon;
class QLabel;
class QMenu;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QScrollArea;
class QStackedWidget;
class QTabBar;
class QToolButton;
class QToolBar;
class QVBoxLayout;
class QWidgetAction;

namespace musacad::ui {

/// A button's importance within its panel. Drives the COMPACT state: Primary buttons stay
/// large (icon + label); Secondary buttons shrink to icon-only.
enum class RibbonTier { Primary, Secondary };

/// The three progressive display states of a panel (Office-Fluent / AutoCAD pattern).
enum class PanelState {
    Full,      ///< all buttons large (icon + label), title shown
    Compact,   ///< Primary buttons large, Secondary buttons icon-only
    Collapsed, ///< the whole panel folds to one fly-out button (icon = representative)
};

/// Plain-int view of the selection for contextual-tab predicates -- keeps RibbonBar
/// independent of core types (the predicates themselves are built in MainWindow, which
/// has core::family_of). `*_plus1` are EntityKind/EntityFamily + 1 (0 = not homogeneous).
struct RibbonSel {
    int count = 0;
    bool mixed = false;
    int kind_plus1 = 0;
    int family_plus1 = 0;
    bool block_editor = false; ///< BEDIT is open
    bool block_test = false;   ///< BTESTBLOCK is open
};

/// A labelled group of icon+label buttons inside a ribbon tab (e.g. "Draw"). Re-renders
/// itself in three states (Full/Compact/Collapsed) on the layout system's command.
class RibbonPanel : public QFrame {
    Q_OBJECT

public:
    explicit RibbonPanel(const QString& title, QWidget* parent = nullptr);
    ~RibbonPanel() override; // clean up the app-wide event filter + the window-parented popout

    /// Adds an enabled icon+label button. The caller connects its clicked() signal.
    QToolButton* add_button(const QIcon& icon, const QString& label,
                            RibbonTier tier = RibbonTier::Primary);

    /// Adds a disabled icon+label button for a not-yet-implemented feature.
    QToolButton* add_placeholder(const QIcon& icon, const QString& label,
                                 RibbonTier tier = RibbonTier::Secondary);

    /// Adds a button with a dropdown `menu` of related commands (AutoCAD-style split or
    /// instant-popup). `menu` keeps its existing parent (do NOT reparent it -- that strips
    /// its Qt::Popup flag and it renders inline).
    QToolButton* add_dropdown(const QIcon& icon, const QString& label, QMenu* menu, bool split,
                              RibbonTier tier = RibbonTier::Secondary);

    /// Adds an arbitrary widget (e.g. the current-layer combo); treated as Primary.
    void add_widget(QWidget* widget);

    /// A column of up to three SMALL buttons (16 px icon, label beside it), the way
    /// AutoCAD stacks Rectangle / Ellipse / Hatch beside the large Draw buttons or lays
    /// the whole Modify panel out. In the Compact state the labels go and the icons stay.
    /// `icon_only` keeps the labels off even in the Full state (AutoCAD shows most of Home's
    /// columns -- Rectangle / Ellipse / Hatch, Trim / Fillet / Array, the layer tools -- as
    /// bare icons; the label stays in the tooltip).
    QWidget* add_column(bool icon_only = false);
    QToolButton* add_small(QWidget* column, const QIcon& icon, const QString& label,
                           bool enabled = true);
    QToolButton* add_small_dropdown(QWidget* column, const QIcon& icon, const QString& label,
                                    QMenu* menu, bool split);

    /// The slide-out: the extra tools AutoCAD keeps behind the panel title's arrow
    /// ("Draw ▾"). Returns the row the caller fills with add_*_to(); the title becomes a
    /// button that drops the row out below the panel and a click elsewhere closes it.
    QWidget* expander();
    /// Buttons for the slide-out (or any host row): the same three shapes as above.
    QToolButton* add_button_to(QWidget* host, const QIcon& icon, const QString& label,
                               bool enabled = true, RibbonTier tier = RibbonTier::Primary);
    QToolButton* add_dropdown_to(QWidget* host, const QIcon& icon, const QString& label,
                                 QMenu* menu, bool split, RibbonTier tier = RibbonTier::Primary);
    QWidget* add_column_to(QWidget* host, bool icon_only = false);

    /// The small arrow at the right of the title that opens a dialog (AutoCAD's dialog
    /// launcher, as on Properties or Annotation).
    void set_dialog_launcher(const QString& tooltip, std::function<void()> open);

    void set_priority(int p) { priority_ = p; }
    [[nodiscard]] int priority() const { return priority_; }
    void set_representative_icon(const QIcon& icon);

    void set_state(PanelState s);
    [[nodiscard]] PanelState state() const { return state_; }
    /// Collapsed as a title only (the ribbon's Minimize to Panel Titles) rather than the
    /// icon with the title under it.
    void set_title_only(bool on);
    [[nodiscard]] const QString& title() const noexcept { return title_; }
    /// What its title shows in: the label, or the slide-out's button once it has one.
    [[nodiscard]] QWidget* title_widget() const;
    void cancel_title_drag();

    /// The panel's tool buttons in the order they were added: those on the panel itself, or
    /// (`slideout`) those on its slide-out. Read by `musacad --dump-wiki-data`, which records
    /// where each command sits on the ribbon.
    [[nodiscard]] std::vector<QToolButton*> tool_buttons(bool slideout = false) const;

signals:
    /// Move a panel within the ribbon, or float it when released outside.
    void title_dragged(QPoint global, bool finished);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // click-outside dismiss, title drag

private:
    friend class RibbonBar;
    void set_floating_host(QWidget* host);
    QWidget* floating_host_ = nullptr;
    QToolButton* make_button(const QIcon& icon, const QString& label, bool enabled,
                             RibbonTier tier);
    QToolButton* make_button_in(QWidget* host, const QIcon& icon, const QString& label,
                                bool enabled, RibbonTier tier, bool small);
    void toggle_expander();
    void style_buttons(bool compact); // Full/popout = false, Compact = true
    void toggle_popout();             // show/hide the collapsed fly-out panel
    [[nodiscard]] QFrame* make_popout();
    void open_below(QFrame* popout, const QWidget* anchor);
    void close_on_use(QToolButton* button, QFrame* popout);
    void force_settle();              // make this panel's sizeHint accurate IN-LINE (see .cpp)

    QVBoxLayout* outer_ = nullptr;
    QWidget* content_widget_ = nullptr;
    QHBoxLayout* content_ = nullptr;
    QWidget* title_row_ = nullptr;
    QLabel* title_label_ = nullptr;
    QToolButton* title_button_ = nullptr;   ///< replaces the label once a slide-out exists
    QToolButton* launcher_btn_ = nullptr;
    QWidget* expander_widget_ = nullptr;    ///< the slide-out's row of tools
    QFrame* expander_popout_ = nullptr;     ///< the slide-out shown below the panel
    QString title_;
    QIcon repr_icon_;
    int priority_ = 50;
    PanelState state_ = PanelState::Full;
    bool title_only_ = false;

    struct Btn {
        QToolButton* btn;
        RibbonTier tier;
        bool small = false; ///< a column button: 16 px icon, label beside; Compact drops the label
        bool text = true;   ///< false: the label never shows (an icon-only column)
    };
    std::vector<Btn> buttons_;
    std::vector<QWidget*> columns_;           ///< the in-line columns (settled with the buttons)
    std::vector<QWidget*> icon_only_columns_; ///< columns whose small buttons stay icon-only

    // Collapsed: a fly-out button + a popup window below it that hosts the (reparented) content
    // widget. A window, for the drawing area is one too and would cover a child of the main window.
    QToolButton* flyout_btn_ = nullptr;
    QFrame* popout_ = nullptr;
    bool filter_on_ = false; // is this panel currently a qApp event filter? (popout open)
    QPoint drag_from_; // the title press that starts a reorder or floating drag
    bool title_dragging_ = false;
    bool drag_armed_ = false;
};

/// AutoCAD-style ribbon: a Quick Access Toolbar strip on top, a row of tabs, and a stacked
/// set of pages -- each page a horizontal row of RibbonPanels. Panels collapse progressively
/// when the window narrows; contextual tabs appear/disappear with the selection.
class RibbonBar : public QWidget {
    Q_OBJECT

public:
    explicit RibbonBar(QWidget* parent = nullptr);

    QPushButton* app_button() const noexcept { return app_button_; }
    QToolButton* add_qat_action(QAction* action);
    QToolButton* add_qat_command(QAction* action);
    void clear_qat_commands();
    /// The Quick Access Toolbar's own drop-down, at its end (Customize Quick Access Toolbar).
    void set_qat_menu(QMenu* menu);
    /// Show the Quick Access Toolbar below the ribbon (true) or above it, as it starts.
    void set_qat_below(bool below);
    /// A widget at the right end of the quick-access strip (the command search).
    void add_strip_widget(QWidget* widget);

    /// Minimized to tabs: the panels hidden, the tab row alone (the toggle after the tabs,
    /// or a double-click on a tab); a click on a tab brings the panels back.
    [[nodiscard]] bool minimized() const noexcept { return minimized_; }
    /// AutoCAD's ribbon right-click: Show Tabs and Show Panels, each one ticked on or off;
    /// with `persist` the choice is kept in the settings and put back by restore_shown().
    void set_persist(bool persist) { persist_ = persist; }
    void restore_shown();
    /// Fixed tabs, panel order and visibility, floating panels, and display mode.
    [[nodiscard]] QVariantMap layout_state() const;
    void restore_layout(const QVariantMap& state);
    void set_minimized(bool on);

    /// Adds a fixed tab and returns its PAGE index (use it with add_panel).
    int add_tab(const QString& title);

    /// Builds a contextual tab's page (added to the stack but NOT shown until its predicate
    /// matches). `accent` colours the tab label. Returns the page index for add_panel().
    int add_contextual_tab(const QString& title, const QColor& accent,
                           std::function<bool(const RibbonSel&)> predicate);

    /// Adds a panel to the given page (fixed or contextual). `priority`: higher collapses
    /// last. Returns it so the caller fills it with buttons + a representative icon.
    RibbonPanel* add_panel(int page_index, const QString& title, int priority = 50);

    /// Re-evaluate all contextual predicates against `sel`; show/hide their tabs, auto-
    /// activate a newly shown one, and restore the last fixed tab when none match.
    void update_contextual(const RibbonSel& sel);

    /// Test/diagnostic hook: does the active page's (force-settled) panel row fit its viewport --
    /// i.e. no horizontal scroll bar, so panel titles are not clipped? The collapse fitter must
    /// guarantee this except on a genuinely too-narrow window where even all-collapsed overflows.
    [[nodiscard]] bool active_page_fits() const;

    /// Floating panels (#78): `panel` off the ribbon in a window of its own at `global`, or back
    /// where it was. A panel is floated by dragging its title away.
    void float_panel(RibbonPanel* panel, QPoint global);
    void dock_panel(RibbonPanel* panel);
    [[nodiscard]] bool is_floating(const RibbonPanel* panel) const;

    /// A tab and its panels, left to right.
    struct TabStructure {
        QString title;
        bool contextual = false; ///< shown only while its selection matches (Hatch Editor ...)
        std::vector<RibbonPanel*> panels;
    };
    /// The fixed tabs in order, then the contextual ones. Read by `musacad --dump-wiki-data`.
    [[nodiscard]] std::vector<TabStructure> structure() const;

protected:
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* event) override; // a floating panel's window closed

private:
    int create_page();                                       // page widget + scroll; -> index
    void schedule_relayout();                                // coalesced, deferred to event loop
    void relayout_page(int page_index);                      // synchronous force-settled collapse
    [[nodiscard]] std::vector<RibbonPanel*> panels_of(int page_index) const;
    [[nodiscard]] QString tab_name(int tab_index) const;     // in English, as the settings keep it
    [[nodiscard]] int page_of_tab(int tab_index) const;      // via tabData
    [[nodiscard]] int tab_for_page(int page_index) const;    // -1 if not shown
    [[nodiscard]] bool is_contextual_page(int page_index) const;

    QPushButton* app_button_ = nullptr;
    QHBoxLayout* qat_layout_ = nullptr;
    QWidget* qat_strip_ = nullptr;
    QToolButton* qat_menu_button_ = nullptr;
    QToolBar* qat_commands_bar_ = nullptr;
    QVBoxLayout* root_ = nullptr;
    QTabBar* tabs_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QToolButton* minimize_btn_ = nullptr;
    bool minimized_ = false;
    bool persist_ = false;
    void show_customize_menu(const QPoint& global);
    void save_shown() const;
    void drag_panel(RibbonPanel* panel, QPoint global, bool finished);
    void cancel_panel_drag();
    void apply_panel_order(int page);
    RibbonPanel* dragging_panel_ = nullptr;
    QFrame* panel_drop_marker_ = nullptr;
    /// AutoCAD's minimize states, the minimize button stepping through them: the full
    /// ribbon, its tabs only, the panels as titles, the panels as buttons.
    enum class MinimizeMode : std::uint8_t { Full, Tabs, PanelTitles, PanelButtons };
    MinimizeMode mode_ = MinimizeMode::Full;
    void set_mode(MinimizeMode m);
    bool just_restored_ = false; ///< a click just brought the panels back (its double-click is not a toggle)
    std::vector<std::vector<RibbonPanel*>> panel_order_; // includes floating and hidden panels
    std::vector<QHBoxLayout*> page_layouts_; // indexed by page index
    std::vector<QScrollArea*> page_scrolls_; // indexed by page index

    struct Contextual {
        int page_index = -1;
        QString title;
        QColor accent;
        std::function<bool(const RibbonSel&)> predicate;
        bool shown = false;
    };
    std::vector<Contextual> contextual_;
    int last_fixed_page_ = 0;        // page to restore when contextual tabs vanish
    bool relayout_pending_ = false;  // coalesces deferred relayout requests
    int fit_generation_ = 0;         // bumped per relayout; gates the one-shot ground-truth re-check
    bool in_fit_ = false;            // re-entrancy latch: an activate()-induced resize must not re-enter
    bool did_recheck_ = false;       // one-shot ground-truth re-check fired this request (reset on a new one)
    struct Floating {
        RibbonPanel* panel = nullptr;
        int page = -1;
        QWidget* window = nullptr;
    };
    std::vector<Floating> floating_;
};

} // namespace musacad::ui
