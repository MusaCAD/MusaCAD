// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/ribbon_bar.hpp"

#include <algorithm>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QColor>
#include <QEvent>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QLabel>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScreen>
#include <QScopedValueRollback>
#include <QSettings>
#include <QStringList>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QToolBar>
#include <QVBoxLayout>

#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {
constexpr int kFullIcon = 24;
constexpr int kCompactIcon = 18;
constexpr int kSmallIcon = 16;
constexpr int kFullMinW = 52;

/// A ribbon button with AutoCAD's two split shapes. A large split button (icon over its
/// label) runs its command from the icon and opens its menu from the label, with the chevron
/// centred under the label; a small one (icon, label beside) keeps the chevron at the right
/// with the icon and label as the command zone. Qt's own split button is a right-hand strip
/// with the arrow inside it, which is the wrong shape for both, so this paints the plain
/// button and places the chevron itself; the click zones follow the same geometry.
class RibbonButton : public QToolButton {
public:
    explicit RibbonButton(QWidget* parent) : QToolButton(parent) {}
    /// Paint the chevron although no menu is attached (a collapsed panel's button, which
    /// opens its fly-out rather than a QMenu).
    void set_always_arrow(bool on) {
        always_arrow_ = on;
        updateGeometry();
        update();
    }

    [[nodiscard]] QSize sizeHint() const override {
        QSize s = QToolButton::sizeHint();
        if (has_arrow() && popupMode() == QToolButton::MenuButtonPopup && menu() != nullptr) {
            QStyleOptionToolButton opt;
            initStyleOption(&opt);
            s.rwidth() -= style()->pixelMetric(QStyle::PM_MenuButtonIndicator, &opt, this);
        }
        // Every large button keeps the band under its label, so the labels of a row line up
        // whether or not a chevron sits in it (AutoCAD's large buttons share one height).
        if (arrow_under_label()) {
            s.rheight() += kArrowBand;
        } else if (has_arrow()) {
            s.rwidth() += kArrowBand;
        }
        return s;
    }
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void initStyleOption(QStyleOptionToolButton* option) const override {
        QToolButton::initStyleOption(option);
        if (toolButtonStyle() == Qt::ToolButtonTextBesideIcon) {
            option->text.prepend(QLatin1Char(' ')); // the style puts the label hard against the icon
        }
    }

    static constexpr int kArrowBand = 11; // room for the 9 px chevron and a gap
    static constexpr int kArrow = 9;

    [[nodiscard]] bool arrow_under_label() const {
        return toolButtonStyle() == Qt::ToolButtonTextUnderIcon;
    }
    [[nodiscard]] bool has_arrow() const { return always_arrow_ || menu() != nullptr; }
    /// The part of the button that opens the menu: under a large button's icon (the label and
    /// the chevron), the chevron's band at the right of a small one.
    [[nodiscard]] bool in_menu_zone(const QPoint& pos) const {
        if (arrow_under_label()) {
            const int lines = static_cast<int>(text().count(QLatin1Char('\n'))) + 1;
            return pos.y() >= height() - (fontMetrics().height() * lines + kArrowBand + 2);
        }
        return pos.x() >= width() - kArrowBand - 3;
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (menu() != nullptr && popupMode() == QToolButton::MenuButtonPopup &&
            e->button() == Qt::LeftButton) {
            if (in_menu_zone(e->position().toPoint())) {
                showMenu();
                return;
            }
            // Skip QToolButton's own zone test (Qt's right-hand strip), which would open the
            // menu from the right edge of the icon.
            QAbstractButton::mousePressEvent(e);
            return;
        }
        QToolButton::mousePressEvent(e);
    }

    void paintEvent(QPaintEvent* e) override {
        const bool has_menu = has_arrow();
        if (!has_menu && !arrow_under_label()) {
            QToolButton::paintEvent(e);
            return;
        }
        QStylePainter p(this);
        QStyleOptionToolButton opt;
        initStyleOption(&opt);
        opt.features &= ~(QStyleOptionToolButton::MenuButtonPopup | QStyleOptionToolButton::HasMenu);
        opt.subControls = QStyle::SC_ToolButton;
        opt.activeSubControls &= QStyle::SC_ToolButton;
        // The frame over the whole button, then the icon and label in the part left beside
        // (or above) the chevron.
        QStyleOptionToolButton frame = opt;
        frame.icon = QIcon();
        frame.text.clear();
        frame.toolButtonStyle = Qt::ToolButtonIconOnly;
        p.drawComplexControl(QStyle::CC_ToolButton, frame);
        QStyleOptionToolButton label = opt;
        QRect arrow_rect;
        if (arrow_under_label()) {
            label.rect.setBottom(label.rect.bottom() - kArrowBand);
            arrow_rect = QRect(opt.rect.center().x() - kArrow / 2, opt.rect.bottom() - kArrow, kArrow, kArrow);
        } else {
            label.rect.setRight(label.rect.right() - kArrowBand);
            arrow_rect = QRect(opt.rect.right() - kArrow - 2, opt.rect.center().y() - kArrow / 2 + 1, kArrow, kArrow);
        }
        p.drawControl(QStyle::CE_ToolButtonLabel, label);
        if (has_menu) {
            static const QIcon chevron(QStringLiteral(":/ribbon/chevron-down.svg"));
            p.drawPixmap(arrow_rect, chevron.pixmap(QSize(kArrow, kArrow),
                                                    isEnabled() ? QIcon::Normal : QIcon::Disabled));
        }
    }

private:
    bool always_arrow_ = false;
};

/// A QTabBar that paints a coloured accent stripe along the top edge of contextual tabs
/// (keyed by their stable page index). QSS `:selected` overrides setTabTextColor, so the
/// stripe is what keeps the accent visible whether the tab is active or not.
class RibbonTabBar : public QTabBar {
public:
    using QTabBar::QTabBar;
    void set_accent(int page_index, const QColor& c) {
        accent_[page_index] = c;
        update();
    }

protected:
    void paintEvent(QPaintEvent* e) override {
        QTabBar::paintEvent(e);
        QPainter p(this);
        for (int i = 0; i < count(); ++i) {
            const QVariant v = tabData(i);
            if (!v.isValid()) {
                continue;
            }
            const auto it = accent_.constFind(v.toInt());
            if (it == accent_.constEnd()) {
                continue;
            }
            const QRect r = tabRect(i);
            p.fillRect(QRect(r.left() + 1, r.top(), r.width() - 2, 3), it.value());
        }
    }

private:
    QHash<int, QColor> accent_;
};
} // namespace

// ---------------------------------------------------------------------------
// RibbonPanel
// ---------------------------------------------------------------------------
RibbonPanel::RibbonPanel(const QString& title, QWidget* parent) : QFrame(parent), title_(title) {
    setObjectName(QStringLiteral("RibbonPanel"));
    // Never shrink a panel below the natural width of its buttons -- the collapse algorithm
    // (RibbonBar::relayout_page) changes the panel STATE to free space instead, and only
    // when even all-collapsed doesn't fit does the page's scroll bar engage.
    setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);

    outer_ = new QVBoxLayout(this);
    outer_->setContentsMargins(4, 4, 4, 2);
    outer_->setSpacing(2);

    content_widget_ = new QWidget(this);
    content_ = new QHBoxLayout(content_widget_);
    content_->setContentsMargins(2, 2, 2, 2); // breathing room (counted in sizeHint, unlike QSS padding)
    content_->setSpacing(5);
    outer_->addWidget(content_widget_, 1);

    // The title row: the title (a button once the panel has a slide-out) and, at the
    // right, the dialog launcher when one is set.
    title_row_ = new QWidget(this);
    auto* tl = new QHBoxLayout(title_row_);
    tl->setContentsMargins(0, 0, 0, 0);
    tl->setSpacing(0);
    title_label_ = new QLabel(shown(title), title_row_);
    title_label_->setObjectName(QStringLiteral("RibbonPanelTitle"));
    title_label_->setAlignment(Qt::AlignHCenter);
    title_label_->installEventFilter(this); // dragging the title floats the panel
    title_label_->setToolTip(Text::tr("Drag the title away to float the panel."));
    tl->addWidget(title_label_, 1);
    outer_->addWidget(title_row_);
}

RibbonPanel::~RibbonPanel() {
    // The popouts are parented to the top-level window (so they can overlay below the tab
    // strip), and the click-outside dismiss installs an app-wide event filter -- neither is
    // owned by this widget's parent chain, so release them here to avoid a leak / use-after-free.
    if (filter_on_) {
        qApp->removeEventFilter(this);
        filter_on_ = false;
    }
    delete popout_;
    popout_ = nullptr;
    delete expander_popout_;
    expander_popout_ = nullptr;
}

void RibbonPanel::set_representative_icon(const QIcon& icon) { repr_icon_ = icon; }

QToolButton* RibbonPanel::make_button_in(QWidget* host, const QIcon& icon, const QString& label,
                                         bool enabled, RibbonTier tier, bool small) {
    auto* btn = new RibbonButton(host);
    const bool text = !small || std::find(icon_only_columns_.begin(), icon_only_columns_.end(), host) ==
                                    icon_only_columns_.end();
    btn->setToolButtonStyle(!small ? Qt::ToolButtonTextUnderIcon
                            : text ? Qt::ToolButtonTextBesideIcon
                                   : Qt::ToolButtonIconOnly);
    btn->setIcon(icon);
    btn->setIconSize(QSize(small ? kSmallIcon : kFullIcon, small ? kSmallIcon : kFullIcon));
    btn->setText(shown(label));
    btn->setAutoRaise(true);
    btn->setEnabled(enabled);
    btn->setMinimumWidth(small ? 0 : kFullMinW);
    if (!enabled) {
        btn->setToolTip(Text::tr("%1 (coming soon)").arg(shown(label)));
    } else if (!text) {
        btn->setToolTip(shown(label)); // the label lives in the tooltip; bind() may replace it
    }
    if (QLayout* lay = host->layout(); lay != nullptr) {
        lay->addWidget(btn);
    }
    buttons_.push_back({btn, tier, small, text});
    return btn;
}

QToolButton* RibbonPanel::make_button(const QIcon& icon, const QString& label, bool enabled,
                                      RibbonTier tier) {
    return make_button_in(content_widget_, icon, label, enabled, tier, false);
}

QWidget* RibbonPanel::add_column_to(QWidget* host, bool icon_only) {
    auto* col = new QWidget(host);
    col->setObjectName(QStringLiteral("RibbonColumn"));
    auto* vl = new QVBoxLayout(col);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(1);
    vl->setAlignment(Qt::AlignTop);
    if (QLayout* lay = host->layout(); lay != nullptr) {
        lay->addWidget(col);
    }
    if (host == content_widget_) {
        columns_.push_back(col);
    }
    if (icon_only) {
        icon_only_columns_.push_back(col);
    }
    return col;
}

QWidget* RibbonPanel::add_column(bool icon_only) { return add_column_to(content_widget_, icon_only); }

QToolButton* RibbonPanel::add_small(QWidget* column, const QIcon& icon, const QString& label,
                                    bool enabled) {
    QToolButton* b = make_button_in(column, icon, label, enabled, RibbonTier::Secondary, true);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); // the column's buttons line up
    return b;
}

QToolButton* RibbonPanel::add_small_dropdown(QWidget* column, const QIcon& icon, const QString& label,
                                             QMenu* menu, bool split) {
    QToolButton* b = add_small(column, icon, label, true);
    b->setMenu(menu);
    b->setPopupMode(split ? QToolButton::MenuButtonPopup : QToolButton::InstantPopup);
    return b;
}

QToolButton* RibbonPanel::add_button_to(QWidget* host, const QIcon& icon, const QString& label,
                                        bool enabled, RibbonTier tier) {
    return make_button_in(host, icon, label, enabled, tier, false);
}

QToolButton* RibbonPanel::add_dropdown_to(QWidget* host, const QIcon& icon, const QString& label,
                                          QMenu* menu, bool split, RibbonTier tier) {
    QToolButton* b = make_button_in(host, icon, label, true, tier, false);
    b->setMenu(menu);
    b->setPopupMode(split ? QToolButton::MenuButtonPopup : QToolButton::InstantPopup);
    return b;
}

QFrame* RibbonPanel::make_popout() {
    auto* frame = new QFrame(window(), Qt::Popup);
    frame->setObjectName(QStringLiteral("RibbonPopout"));
    frame->setFrameShape(QFrame::StyledPanel);
    frame->installEventFilter(this); // the press that closes it, see eventFilter()
    frame->hide();
    return frame;
}

void RibbonPanel::open_below(QFrame* popout, const QWidget* anchor) {
    popout->ensurePolished();
    popout->adjustSize();
    QPoint at = anchor->mapToGlobal(QPoint(0, anchor->height() + 1));
    if (const QScreen* on = anchor->screen(); on != nullptr) {
        const QRect room = on->availableGeometry();
        at.setX(std::max(std::min(at.x(), room.right() - popout->width() - 1), room.left() + 2));
    }
    popout->move(at);
    popout->show();
}

void RibbonPanel::close_on_use(QToolButton* button, QFrame* popout) {
    // Before the command starts: it may open a window of its own, which must not find the popup
    // still holding the mouse. A menu's command starts after the menu has hidden.
    connect(button, &QToolButton::released, popout, &QFrame::hide, Qt::UniqueConnection);
    if (button->menu() != nullptr) {
        connect(button->menu(), &QMenu::aboutToHide, popout, &QFrame::hide, Qt::UniqueConnection);
    }
}

QWidget* RibbonPanel::expander() {
    if (expander_widget_ != nullptr) {
        return expander_widget_;
    }
    // The slide-out's own row of tools; shown in a frame below the panel on demand.
    expander_popout_ = make_popout();
    auto* pl = new QVBoxLayout(expander_popout_);
    pl->setContentsMargins(6, 6, 6, 4);
    pl->setSpacing(2);
    expander_widget_ = new QWidget(expander_popout_);
    auto* row = new QHBoxLayout(expander_widget_);
    row->setContentsMargins(2, 2, 2, 2);
    row->setSpacing(5);
    pl->addWidget(expander_widget_);
    auto* foot = new QLabel(shown(title_), expander_popout_);
    foot->setObjectName(QStringLiteral("RibbonPanelTitle"));
    foot->setAlignment(Qt::AlignHCenter);
    pl->addWidget(foot);
    expander_popout_->hide();
    // The title turns into the arrowed button that opens it.
    title_button_ = new QToolButton(title_row_);
    title_button_->setObjectName(QStringLiteral("RibbonPanelTitleButton"));
    title_button_->setText(shown(title_) + QStringLiteral("  \u25BE"));
    title_button_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    title_button_->setAutoRaise(true);
    title_button_->setToolTip(Text::tr("More %1 tools").arg(shown(title_)));
    connect(title_button_, &QToolButton::clicked, this, [this] { toggle_expander(); });
    title_button_->installEventFilter(this); // dragging the title floats the panel
    auto* tl = static_cast<QHBoxLayout*>(title_row_->layout());
    delete tl->replaceWidget(title_label_, title_button_); // the old item is the caller's to free
    title_label_->hide();
    if (floating_host_ != nullptr) set_floating_host(floating_host_);
    return expander_widget_;
}

void RibbonPanel::set_floating_host(QWidget* host) {
    // A floating panel expands inside its own window. A docked one opens its popouts over the
    // drawing area, which is a native window: only a window of their own shows above it.
    for (QFrame* popup : {popout_, expander_popout_}) {
        if (popup == nullptr) continue;
        popup->hide();
        if (popup->parentWidget() != nullptr && popup->parentWidget()->layout() != nullptr) {
            popup->parentWidget()->layout()->removeWidget(popup);
        }
        if (host != nullptr) {
            popup->setParent(host);
        } else {
            popup->setParent(window(), Qt::Popup);
        }
    }
    floating_host_ = host;
    if (host != nullptr && expander_popout_ != nullptr) {
        host->layout()->addWidget(expander_popout_);
    }
}

void RibbonPanel::toggle_expander() {
    if (expander_popout_ == nullptr) {
        return;
    }
    if (expander_popout_->isVisible()) {
        expander_popout_->hide();
        return;
    }
    if (popout_ != nullptr && popout_->isVisible()) {
        popout_->hide();
    }
    if (floating_host_ != nullptr) {
        expander_popout_->show();
        floating_host_->adjustSize();
    } else {
        // Below the docked panel, or its fly-out button.
        open_below(expander_popout_, state_ == PanelState::Collapsed && flyout_btn_ != nullptr
                                         ? static_cast<const QWidget*>(flyout_btn_)
                                         : static_cast<const QWidget*>(this));
    }
    for (const Btn& b : buttons_) { // a tool used from the slide-out closes it
        if (b.btn->parentWidget() != nullptr && expander_widget_ != nullptr &&
            (b.btn->parentWidget() == expander_widget_ || expander_widget_->isAncestorOf(b.btn))) {
            close_on_use(b.btn, expander_popout_);
        }
    }
    if (!filter_on_) {
        qApp->installEventFilter(this);
        filter_on_ = true;
    }
}

void RibbonPanel::set_dialog_launcher(const QString& tooltip, std::function<void()> open) {
    if (launcher_btn_ == nullptr) {
        launcher_btn_ = new QToolButton(title_row_);
        launcher_btn_->setObjectName(QStringLiteral("RibbonLauncher"));
        launcher_btn_->setAutoRaise(true);
        launcher_btn_->setIcon(QIcon(QStringLiteral(":/ribbon/launcher.svg")));
        launcher_btn_->setIconSize(QSize(9, 9));
        launcher_btn_->setFixedSize(13, 13);
        static_cast<QHBoxLayout*>(title_row_->layout())->addWidget(launcher_btn_, 0, Qt::AlignVCenter);
    }
    launcher_btn_->setToolTip(tooltip);
    connect(launcher_btn_, &QToolButton::clicked, this, [open = std::move(open)] { open(); });
}

QToolButton* RibbonPanel::add_button(const QIcon& icon, const QString& label, RibbonTier tier) {
    return make_button(icon, label, true, tier);
}

QToolButton* RibbonPanel::add_placeholder(const QIcon& icon, const QString& label,
                                          RibbonTier tier) {
    QToolButton* b = make_button(icon, label, false, tier);
    b->setProperty("musacadPlaceholder", true); // a tool Musa CAD does not have yet
    return b;
}

std::vector<QToolButton*> RibbonPanel::tool_buttons(bool slideout) const {
    std::vector<QToolButton*> out;
    QWidget* host = slideout ? expander_widget_ : content_widget_;
    if (host == nullptr) {
        return out;
    }
    for (QToolButton* b : host->findChildren<QToolButton*>()) {
        out.push_back(b);
    }
    return out;
}

QToolButton* RibbonPanel::add_dropdown(const QIcon& icon, const QString& label, QMenu* menu,
                                       bool split, RibbonTier tier) {
    QToolButton* btn = make_button(icon, label, true, tier);
    btn->setMenu(menu); // menu keeps its own parent (see header)
    btn->setPopupMode(split ? QToolButton::MenuButtonPopup : QToolButton::InstantPopup);
    return btn;
}

void RibbonPanel::add_widget(QWidget* widget) { content_->addWidget(widget); }

void RibbonPanel::style_buttons(bool compact) {
    for (const Btn& b : buttons_) {
        if (b.small) {
            // A column button: the label goes in the Compact state, the 16 px icon stays.
            b.btn->setToolButtonStyle(compact || !b.text ? Qt::ToolButtonIconOnly
                                                          : Qt::ToolButtonTextBesideIcon);
            b.btn->setIconSize(QSize(kSmallIcon, kSmallIcon));
            b.btn->setMinimumWidth(0);
            continue;
        }
        const bool shrink = compact && b.tier == RibbonTier::Secondary;
        b.btn->setToolButtonStyle(shrink ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextUnderIcon);
        b.btn->setIconSize(QSize(shrink ? kCompactIcon : kFullIcon, shrink ? kCompactIcon : kFullIcon));
        b.btn->setMinimumWidth(shrink ? 0 : kFullMinW);
    }
}

void RibbonPanel::set_title_only(bool on) {
    title_only_ = on;
    if (flyout_btn_ != nullptr) {
        flyout_btn_->setToolButtonStyle(on ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextUnderIcon);
    }
}

void RibbonPanel::set_state(PanelState s) {
    if (s == state_ && s != PanelState::Full) {
        return; // Full is idempotent-safe to re-apply (re-styles after un-collapse)
    }
    // Leaving Collapsed: hide the popout and reclaim the content widget back inline.
    if (state_ == PanelState::Collapsed && s != PanelState::Collapsed) {
        if (popout_ != nullptr) {
            popout_->hide();
            popout_->layout()->removeWidget(content_widget_); // drop the stale layout item
        }
        content_widget_->setParent(this);
        outer_->insertWidget(0, content_widget_, 1);
        content_widget_->show();
        title_row_->show();
        if (flyout_btn_ != nullptr) {
            flyout_btn_->hide();
        }
    }

    state_ = s;

    if (s == PanelState::Collapsed) {
        title_row_->hide();
        if (expander_popout_ != nullptr) {
            expander_popout_->hide();
        }
        if (flyout_btn_ == nullptr) {
            auto* fly = new RibbonButton(this);
            fly->set_always_arrow(true); // AutoCAD's collapsed panel shows the chevron too
            flyout_btn_ = fly;
            flyout_btn_->setObjectName(QStringLiteral("RibbonFlyout"));
            flyout_btn_->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            flyout_btn_->setIconSize(QSize(kFullIcon, kFullIcon));
            flyout_btn_->setAutoRaise(true);
            flyout_btn_->setMinimumWidth(kFullMinW);
            connect(flyout_btn_, &QToolButton::clicked, this, [this] { toggle_popout(); });
            outer_->insertWidget(0, flyout_btn_);
        }
        flyout_btn_->setIcon(repr_icon_);
        flyout_btn_->setText(shown(title_));
        flyout_btn_->setToolTip(shown(title_));
        flyout_btn_->setToolButtonStyle(title_only_ ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextUnderIcon);
        if (popout_ == nullptr) {
            popout_ = make_popout();
            auto* pl = new QHBoxLayout(popout_);
            pl->setContentsMargins(6, 6, 6, 6);
            pl->setSpacing(2);
        }
        style_buttons(false); // the popout shows full-size buttons
        content_widget_->setParent(popout_);
        popout_->layout()->addWidget(content_widget_);
        content_widget_->show();
        // Clicking any button inside the popout dismisses it (AutoCAD behaviour).
        for (const Btn& b : buttons_) {
            close_on_use(b.btn, popout_);
        }
        flyout_btn_->show();
    } else {
        style_buttons(s == PanelState::Compact);
    }
    updateGeometry();
    // Make this panel's sizeHint accurate IN-LINE, so the (synchronous) collapse fitter can trust
    // a measurement taken on the SAME tick -- see force_settle().
    force_settle();
}

// Force this panel's sizeHint to reflect its CURRENT state synchronously, without waiting for the
// deferred QEvent::Polish. After a Collapsed->Full transition the content widget is reparented back
// (RibbonPopout -> RibbonPanel), which queues a StyleChange/Polish that, until processed, leaves the
// QToolButtons' cached sizeHints ~170px short -- the stale read that made the fitter under-collapse
// (clipped titles + a spurious scroll bar) on the first maximize. The "triple" below flushes it:
//   ensurePolished() forces synchronous QStyleSheetStyle re-resolution (the new ancestor selector),
//   updateGeometry() drops the cached sizeHint that the posted StyleChange invalidated (ensurePolished
//   alone does NOT), and content_->activate() recomputes the panel sizeHint from the now-polished
//   metrics. Enumerated through the panel's OWN widgets (never page->findChildren), so a panel whose
//   content is still parented to the window-level popout_ is settled correctly all the same.
void RibbonPanel::force_settle() {
    content_widget_->ensurePolished();
    for (const Btn& b : buttons_) {
        b.btn->ensurePolished();
        b.btn->updateGeometry();
    }
    if (flyout_btn_ != nullptr) {
        flyout_btn_->ensurePolished();
        flyout_btn_->updateGeometry();
    }
    title_label_->ensurePolished();
    // A column is a widget with its own layout: its cached size in the content row only refreshes
    // when the column's geometry is updated, so activate each column's layout in-line too --
    // otherwise the width measured for a Full panel is the one from before the labels came back.
    const auto settle = [](QWidget* w) {
        w->ensurePolished();
        if (QLayout* wl = w->layout(); wl != nullptr) {
            wl->invalidate();
            wl->activate();
        }
        w->updateGeometry();
    };
    for (QWidget* col : columns_) {
        // Deepest first: a nested row (the layer tools) must be fresh before its column reads it.
        const QList<QWidget*> nested = col->findChildren<QWidget*>();
        for (auto it = nested.rbegin(); it != nested.rend(); ++it) {
            if ((*it)->layout() != nullptr) {
                settle(*it);
            }
        }
        settle(col);
    }
    content_widget_->updateGeometry();
    if (content_ != nullptr) {
        content_->invalidate();
        content_->activate();
    }
}

void RibbonPanel::toggle_popout() {
    if (popout_ == nullptr || flyout_btn_ == nullptr) {
        return;
    }
    if (popout_->isVisible()) {
        popout_->hide();
        return;
    }
    open_below(popout_, flyout_btn_);
    if (!filter_on_) { // install exactly once -- Qt does not de-dup event filters
        qApp->installEventFilter(this); // dismiss on a click outside
        filter_on_ = true;
    }
}

QWidget* RibbonPanel::title_widget() const {
    if (title_button_ != nullptr) {
        return title_button_;
    }
    return title_label_;
}

void RibbonPanel::cancel_title_drag() {
    // Only after a drag: a plain click must find its button still down, or it is no click.
    if (title_dragging_ && title_button_ != nullptr) title_button_->setDown(false);
    drag_armed_ = false;
    title_dragging_ = false;
    if (auto* title = title_widget()) title->unsetCursor();
}

bool RibbonPanel::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress && watched != nullptr && (watched == popout_ || watched == expander_popout_)) {
        // The press that closes a popup goes on to what is under it. On the button that opened this
        // one it would open it again.
        const QPoint gp = static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
        const auto on = [&](const QWidget* w) { return w != nullptr && w->isVisible() && w->rect().contains(w->mapFromGlobal(gp)); };
        static_cast<QWidget*>(watched)->setAttribute(Qt::WA_NoMouseReplay, on(flyout_btn_) || on(title_button_));
    }
    if (watched == expander_popout_ && event->type() == QEvent::Hide && floating_host_ != nullptr) {
        QTimer::singleShot(0, floating_host_, [host = floating_host_] { host->adjustSize(); });
    }
    if (watched == title_label_ || watched == title_button_) {
        if (event->type() == QEvent::MouseButtonPress) {
            const auto* me = static_cast<QMouseEvent*>(event);
            drag_armed_ = me->button() == Qt::LeftButton;
            drag_from_ = me->globalPosition().toPoint();
            if (drag_armed_ && watched == title_label_) {
                event->accept();
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            cancel_title_drag();
        } else if (event->type() == QEvent::MouseMove && drag_armed_) {
            const auto* me = static_cast<QMouseEvent*>(event);
            const QPoint gp = me->globalPosition().toPoint();
            if ((me->buttons() & Qt::LeftButton) != 0 &&
                (title_dragging_ || (gp - drag_from_).manhattanLength() > QApplication::startDragDistance())) {
                if (!title_dragging_) {
                    if (popout_ != nullptr) popout_->hide();
                    if (expander_popout_ != nullptr) expander_popout_->hide();
                }
                title_dragging_ = true;
                title_widget()->setCursor(Qt::ClosedHandCursor);
                if (title_button_ != nullptr) title_button_->setDown(false);
                emit title_dragged(gp, false);
                return true;
            }
        }
    }
    // A click elsewhere closes a popup by itself; the slide-out of a floating panel is no popup.
    if (event->type() == QEvent::MouseButtonPress && QApplication::activePopupWidget() == nullptr) {
        const auto* me = static_cast<QMouseEvent*>(event);
        const QPoint gp = me->globalPosition().toPoint();
        const auto inside = [&](const QWidget* w) {
            return w != nullptr && w->isVisible() && w->rect().contains(w->mapFromGlobal(gp));
        };
        const bool on_flyout = flyout_btn_ != nullptr && flyout_btn_->isVisible() &&
                               flyout_btn_->rect().contains(flyout_btn_->mapFromGlobal(gp));
        const bool on_title = title_button_ != nullptr && title_button_->isVisible() &&
                              title_button_->rect().contains(title_button_->mapFromGlobal(gp));
        if (popout_ != nullptr && popout_->isVisible() && !inside(popout_) && !on_flyout &&
            !inside(expander_popout_)) {
            popout_->hide();
        }
        if (expander_popout_ != nullptr && expander_popout_->isVisible() && !inside(expander_popout_) &&
            !on_title) {
            expander_popout_->hide();
        }
    }
    if (event->type() == QEvent::Hide && (watched == popout_ || watched == expander_popout_) && filter_on_) {
        const bool any_open = (popout_ != nullptr && popout_->isVisible() && watched != popout_) ||
                              (expander_popout_ != nullptr && expander_popout_->isVisible() &&
                               watched != expander_popout_);
        if (!any_open) {
            qApp->removeEventFilter(this);
            filter_on_ = false;
        }
    }
    return QFrame::eventFilter(watched, event);
}

// ---------------------------------------------------------------------------
// RibbonBar
// ---------------------------------------------------------------------------
RibbonBar::RibbonBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("Ribbon"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* root = new QVBoxLayout(this);
    root_ = root;
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* qat = new QWidget(this);
    qat_strip_ = qat;
    qat->setObjectName(QStringLiteral("QatStrip"));
    qat->setAttribute(Qt::WA_StyledBackground, true);
    qat_layout_ = new QHBoxLayout(qat);
    qat_layout_->setContentsMargins(2, 2, 2, 2);
    qat_layout_->setSpacing(2);

    // The application button sits at the left with the quick-access tools right after it, as
    // AutoCAD's strip has them; the stretch keeps everything at the left edge when the window is
    // wide (a button with no fixed policy would otherwise grow across the row).
    app_button_ = new QPushButton(Text::tr("File"), qat);
    app_button_->setObjectName(QStringLiteral("AppButton"));
    app_button_->setToolTip(Text::tr("Application menu"));
    app_button_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    app_button_->setCursor(Qt::PointingHandCursor);
    qat_layout_->addWidget(app_button_);
    qat_layout_->addSpacing(8);
    qat_layout_->addStretch(1); // quick-access buttons are inserted before this
    root->addWidget(qat);

    // The tab row, with AutoCAD's minimize toggle right after the last tab.
    auto* tab_row = new QWidget(this);
    auto* tab_layout = new QHBoxLayout(tab_row);
    tab_layout->setContentsMargins(0, 0, 0, 0);
    tab_layout->setSpacing(2);
    tabs_ = new RibbonTabBar(tab_row);
    tabs_->setObjectName(QStringLiteral("RibbonTabs"));
    tabs_->setExpanding(false);
    tabs_->setDrawBase(false); // no full-width base line under the tab row
    tabs_->setMovable(true);   // tabs dragged into the order wanted (kept, see save_shown)
    tab_layout->addWidget(tabs_);
    minimize_btn_ = new QToolButton(tab_row);
    minimize_btn_->setObjectName(QStringLiteral("RibbonMinimize"));
    minimize_btn_->setAutoRaise(true);
    minimize_btn_->setText(QStringLiteral("\u25B4")); // a small up-pointing triangle
    minimize_btn_->setToolTip(Text::tr("Minimize the ribbon to its tabs (or double-click a tab)."));
    tab_layout->addWidget(minimize_btn_);
    tab_layout->addStretch(1);
    root->addWidget(tab_row);
    connect(minimize_btn_, &QToolButton::clicked, this, [this] {
        // AutoCAD's cycle: tabs, panel titles, panel buttons, then the full ribbon again.
        static constexpr MinimizeMode kNext[] = {MinimizeMode::Tabs, MinimizeMode::PanelTitles,
                                                 MinimizeMode::PanelButtons, MinimizeMode::Full};
        set_mode(kNext[static_cast<int>(mode_)]);
    });
    connect(tabs_, &QTabBar::tabBarDoubleClicked, this, [this](int) {
        if (!just_restored_) { // not the second click of the one that brought the panels back
            set_minimized(!minimized_);
        }
    });
    connect(tabs_, &QTabBar::tabBarClicked, this, [this](int) {
        if (minimized_) {
            set_minimized(false); // a tab clicked: its panels back
            just_restored_ = true;
            QTimer::singleShot(QApplication::doubleClickInterval(), this, [this] { just_restored_ = false; });
        }
    });

    pages_ = new QStackedWidget(this);
    pages_->setObjectName(QStringLiteral("RibbonPages"));
    // Reserve enough height for a big button (icon + label) plus the panel title beneath it,
    // with breathing room, so the titles are never clipped and the ribbon doesn't crowd the
    // document tab strip below. (Collapse keeps the row within width, so the horizontal scroll
    // bar -- which would otherwise eat into this height -- only appears when fully collapsed.)
    pages_->setMinimumHeight(94); // three small rows (or a large button) plus the title row
    root->addWidget(pages_);

    connect(tabs_, &QTabBar::tabMoved, this, [this](int, int) { save_shown(); });
    // A right-click on the tabs or the panels: Show Tabs and Show Panels.
    tabs_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tabs_, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& at) { show_customize_menu(tabs_->mapToGlobal(at)); });
    pages_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(pages_, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& at) { show_customize_menu(pages_->mapToGlobal(at)); });

    // Tab index is decoupled from page (stack) index via tabData -- contextual tabs can
    // appear/disappear without renumbering the stable pages behind them.
    connect(tabs_, &QTabBar::currentChanged, this, [this](int tab) {
        if (tab < 0) {
            return;
        }
        const int page = page_of_tab(tab);
        if (page >= 0) {
            pages_->setCurrentIndex(page);
            if (!is_contextual_page(page)) {
                last_fixed_page_ = page;
            }
            schedule_relayout();
        }
    });
}

QToolButton* RibbonBar::add_qat_action(QAction* action) {
    auto* btn = new QToolButton(this);
    btn->setDefaultAction(action);
    btn->setAutoRaise(true);
    const int index = qat_menu_button_ != nullptr ? qat_layout_->indexOf(qat_menu_button_)
                                                   : qat_layout_->count() - 1;
    qat_layout_->insertWidget(index, btn);
    return btn;
}

QToolButton* RibbonBar::add_qat_command(QAction* action) {
    if (qat_commands_bar_ == nullptr) {
        qat_commands_bar_ = new QToolBar(qat_strip_);
        qat_commands_bar_->setObjectName(QStringLiteral("QatCommands"));
        qat_commands_bar_->setMovable(false);
        qat_commands_bar_->setFloatable(false);
        qat_commands_bar_->setIconSize(QSize(16, 16));
        qat_commands_bar_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        const int index = qat_menu_button_ != nullptr ? qat_layout_->indexOf(qat_menu_button_)
                                                       : qat_layout_->count() - 1;
        qat_layout_->insertWidget(index, qat_commands_bar_);
    }
    action->setParent(qat_commands_bar_);
    qat_commands_bar_->addAction(action);
    return qobject_cast<QToolButton*>(qat_commands_bar_->widgetForAction(action));
}

void RibbonBar::clear_qat_commands() {
    delete qat_commands_bar_;
    qat_commands_bar_ = nullptr;
}

void RibbonBar::set_qat_menu(QMenu* menu) {
    auto* btn = new QToolButton(this);
    qat_menu_button_ = btn;
    btn->setObjectName(QStringLiteral("QatCustomize"));
    btn->setAutoRaise(true);
    btn->setText(QStringLiteral("\u25BE"));
    btn->setToolTip(Text::tr("Customize Quick Access Toolbar"));
    btn->setMenu(menu);
    btn->setPopupMode(QToolButton::InstantPopup);
    qat_layout_->insertWidget(qat_layout_->count() - 1, btn); // the last thing before the stretch
}

void RibbonBar::set_qat_below(bool below) {
    root_->removeWidget(qat_strip_);
    root_->insertWidget(below ? root_->count() : 0, qat_strip_);
}

void RibbonBar::show_customize_menu(const QPoint& global) {
    QMenu menu(this);
    QMenu* tabs_menu = menu.addMenu(Text::tr("Show Tabs"));
    int shown = 0;
    for (int i = 0; i < tabs_->count(); ++i) {
        shown += tabs_->isTabVisible(i) ? 1 : 0;
    }
    for (int i = 0; i < tabs_->count(); ++i) {
        const int page = page_of_tab(i);
        if (page < 0 || is_contextual_page(page)) {
            continue; // contextual tabs come and go with the selection
        }
        QAction* a = tabs_menu->addAction(tabs_->tabText(i));
        a->setCheckable(true);
        a->setChecked(tabs_->isTabVisible(i));
        a->setEnabled(!(tabs_->isTabVisible(i) && shown <= 1)); // one tab always stays
        connect(a, &QAction::toggled, this, [this, i](bool on) {
            tabs_->setTabVisible(i, on);
            save_shown();
        });
    }
    QMenu* panels_menu = menu.addMenu(Text::tr("Show Panels"));
    for (RibbonPanel* p : panels_of(pages_->currentIndex())) {
        QAction* a = panels_menu->addAction(ui::shown(p->title()));
        a->setCheckable(true);
        a->setChecked(!p->isHidden());
        connect(a, &QAction::toggled, this, [this, p](bool on) {
            p->setVisible(on);
            schedule_relayout();
            save_shown();
        });
    }
    menu.exec(global);
}

QVariantMap RibbonBar::layout_state() const {
    QStringList tabs;
    QStringList panels;
    QVariantMap panel_order;
    for (int i = 0; i < tabs_->count(); ++i) {
        const int page = page_of_tab(i);
        if (page < 0 || is_contextual_page(page)) {
            continue;
        }
        if (!tabs_->isTabVisible(i)) {
            tabs << tab_name(i);
        }
        QStringList names;
        for (RibbonPanel* p : panel_order_.at(static_cast<std::size_t>(page))) {
            names << p->title();
            if (p->isHidden()) panels << tab_name(i) + QLatin1Char('/') + p->title();
        }
        panel_order.insert(tab_name(i), names);
    }
    QStringList order; // the fixed tabs as the user has arranged them
    for (int i = 0; i < tabs_->count(); ++i) {
        const int page = page_of_tab(i);
        if (page >= 0 && !is_contextual_page(page)) {
            order << tab_name(i);
        }
    }
    QVariantList floating;
    for (const auto& f : floating_) {
        const int tab = tab_for_page(f.page);
        if (tab >= 0) {
            floating << QVariantMap{{QStringLiteral("tab"), tab_name(tab)},
                                    {QStringLiteral("panel"), f.panel->title()},
                                    {QStringLiteral("position"), f.window->pos()}};
        }
    }
    const int current = tab_for_page(last_fixed_page_);
    return {{QStringLiteral("hidden_tabs"), tabs}, {QStringLiteral("hidden_panels"), panels},
            {QStringLiteral("tab_order"), order}, {QStringLiteral("panel_order"), panel_order},
            {QStringLiteral("floating"), floating}, {QStringLiteral("mode"), static_cast<int>(mode_)},
            {QStringLiteral("current_tab"), current >= 0 ? tab_name(current) : QString()}};
}

void RibbonBar::save_shown() const {
    if (!persist_) return;
    const auto state = layout_state();
    QSettings s;
    for (const auto& key : {"hidden_tabs", "hidden_panels", "tab_order", "panel_order"}) {
        s.setValue(QStringLiteral("ribbon/") + QLatin1String(key), state.value(QLatin1String(key)));
    }
}

void RibbonBar::restore_shown() {
    if (!persist_) return;
    const QSettings s;
    QVariantMap state;
    for (const auto& key : {"hidden_tabs", "hidden_panels", "tab_order", "panel_order"}) {
        state.insert(QLatin1String(key), s.value(QStringLiteral("ribbon/") + QLatin1String(key)));
    }
    restore_layout(state);
}

void RibbonBar::restore_layout(const QVariantMap& state) {
    cancel_panel_drag();
    {
        const QScopedValueRollback<bool> persistence(persist_, false);
        const QSignalBlocker block(tabs_);
        const int previous_page = pages_->currentIndex();
        if (state.contains(QStringLiteral("floating"))) {
            while (!floating_.empty()) dock_panel(floating_.back().panel);
        }
        const QStringList tabs = state.value(QStringLiteral("hidden_tabs")).toStringList();
        const QStringList panels = state.value(QStringLiteral("hidden_panels")).toStringList();
        const QVariantMap panel_order = state.value(QStringLiteral("panel_order")).toMap();
        // The order the tabs were dragged into: each named one moved to its place in turn (a tab
        // this version does not have is passed over; a new one stays where it is).
        const QStringList order = state.value(QStringLiteral("tab_order")).toStringList();
        {
            int place = 0;
            for (const QString& name : order) {
                for (int i = place; i < tabs_->count(); ++i) {
                    const int page = page_of_tab(i);
                    if (page >= 0 && !is_contextual_page(page) && tab_name(i) == name) {
                        tabs_->moveTab(i, place);
                        ++place;
                        break;
                    }
                }
            }
        }
        for (int i = 0; i < tabs_->count(); ++i) {
            const int page = page_of_tab(i);
            if (page < 0 || is_contextual_page(page)) {
                continue;
            }
            tabs_->setTabVisible(i, !tabs.contains(tab_name(i)));
            auto& existing = panel_order_.at(static_cast<std::size_t>(page));
            QStringList wanted = panel_order.value(tab_name(i)).toStringList();
            wanted.removeDuplicates();
            std::vector<RibbonPanel*> ordered;
            for (const auto& name : wanted) {
                const auto found = std::find_if(existing.begin(), existing.end(), [&](auto* p) { return p->title() == name; });
                if (found != existing.end()) ordered.push_back(*found);
            }
            // Most of the panels are gone: the tab was put together anew since, in an order of its own.
            if (ordered.size() * 2 < static_cast<std::size_t>(wanted.size())) ordered.clear();
            // A panel that is new since then goes behind the one it follows in the tab.
            for (std::size_t k = 0; k < existing.size(); ++k) {
                if (std::find(ordered.begin(), ordered.end(), existing[k]) != ordered.end()) continue;
                const auto before = k == 0 ? ordered.end() : std::find(ordered.begin(), ordered.end(), existing[k - 1]);
                ordered.insert(before == ordered.end() ? ordered.begin() : before + 1, existing[k]);
            }
            existing = std::move(ordered);
            apply_panel_order(page);
        }
        int first_visible = -1;
        int first_fixed = -1;
        for (int i = 0; i < tabs_->count(); ++i) {
            if (is_contextual_page(page_of_tab(i))) continue;
            if (first_fixed < 0) first_fixed = i;
            if (tabs_->isTabVisible(i) && first_visible < 0) first_visible = i;
        }
        if (first_visible < 0 && first_fixed >= 0) {
            tabs_->setTabVisible(first_fixed, true);
            first_visible = first_fixed;
        }
        int current = first_visible;
        const QString selected = state.value(QStringLiteral("current_tab"),
            tab_name(tab_for_page(last_fixed_page_))).toString();
        for (int i = 0; i < tabs_->count(); ++i) {
            if (!is_contextual_page(page_of_tab(i)) && tabs_->isTabVisible(i) && tab_name(i) == selected) current = i;
        }
        if (current >= 0) last_fixed_page_ = page_of_tab(current);
        // Selection-driven tabs remain active until the drawing selection changes.
        const int contextual = tab_for_page(previous_page);
        if (is_contextual_page(previous_page) && contextual >= 0 && tabs_->isTabVisible(contextual)) current = contextual;
        if (current >= 0) {
            tabs_->setCurrentIndex(current);
            pages_->setCurrentIndex(page_of_tab(current));
        }
        for (const auto& entry : state.value(QStringLiteral("floating")).toList()) {
            const auto saved = entry.toMap();
            for (int i = 0; i < tabs_->count(); ++i) {
                const int page = page_of_tab(i);
                if (page < 0 || is_contextual_page(page) || tab_name(i) != saved.value(QStringLiteral("tab")).toString()) continue;
                for (auto* panel : panel_order_.at(static_cast<std::size_t>(page))) {
                    if (panel->title() != saved.value(QStringLiteral("panel")).toString() || is_floating(panel)) continue;
                    const auto position = saved.value(QStringLiteral("position"));
                    QPoint at = position.canConvert<QPoint>() ? position.toPoint() : window()->mapToGlobal(QPoint(40, 100));
                    float_panel(panel, at);
                    auto* win = floating_.back().window;
                    QScreen* screen = QGuiApplication::screenAt(at);
                    if (screen == nullptr) screen = window()->screen();
                    if (screen != nullptr) {
                        const QRect bounds = screen->availableGeometry();
                        at.setX(std::clamp(at.x(), bounds.left(), std::max(bounds.left(), bounds.right() - win->width() + 1)));
                        at.setY(std::clamp(at.y(), bounds.top(), std::max(bounds.top(), bounds.bottom() - win->height() + 1)));
                    }
                    win->move(at);
                }
            }
        }
        for (int i = 0; i < tabs_->count(); ++i) {
            const int page = page_of_tab(i);
            if (page < 0 || is_contextual_page(page)) continue;
            for (auto* panel : panel_order_.at(static_cast<std::size_t>(page))) {
                const bool visible = !panels.contains(tab_name(i) + QLatin1Char('/') + panel->title());
                panel->setVisible(visible);
                if (is_floating(panel)) panel->window()->setVisible(visible);
            }
        }
        if (state.contains(QStringLiteral("mode"))) {
            const int mode = state.value(QStringLiteral("mode")).toInt();
            if (mode >= 0 && mode <= static_cast<int>(MinimizeMode::PanelButtons)) set_mode(static_cast<MinimizeMode>(mode));
        }
    }
    save_shown();
    schedule_relayout();
}

void RibbonBar::set_mode(MinimizeMode m) {
    const bool was_panels = mode_ == MinimizeMode::PanelTitles || mode_ == MinimizeMode::PanelButtons;
    mode_ = m;
    if (m == MinimizeMode::Tabs || m == MinimizeMode::Full) {
        set_minimized(m == MinimizeMode::Tabs);
    } else {
        set_minimized(false);
        mode_ = m; // set_minimized(false) reads it as the full ribbon
    }
    const bool panels = m == MinimizeMode::PanelTitles || m == MinimizeMode::PanelButtons;
    minimize_btn_->setToolTip(m == MinimizeMode::Full           ? Text::tr("Minimize to tabs.")
                              : m == MinimizeMode::Tabs         ? Text::tr("Minimize to panel titles.")
                              : m == MinimizeMode::PanelTitles  ? Text::tr("Minimize to panel buttons.")
                                                                : Text::tr("Show the full ribbon."));
    if (panels || was_panels) {
        schedule_relayout();
    }
}

void RibbonBar::set_minimized(bool on) {
    if (!on && mode_ == MinimizeMode::Tabs) {
        mode_ = MinimizeMode::Full;
    } else if (on) {
        mode_ = MinimizeMode::Tabs;
    }
    minimized_ = on;
    pages_->setVisible(!on);
    minimize_btn_->setText(on ? QStringLiteral("\u25BE") : QStringLiteral("\u25B4"));
    minimize_btn_->setToolTip(on ? Text::tr("Show the ribbon's panels again (or click a tab).")
                                 : Text::tr("Minimize the ribbon to its tabs (or double-click a tab)."));
    if (!on) {
        schedule_relayout();
    }
}

void RibbonBar::add_strip_widget(QWidget* widget) {
    widget->setParent(this);
    qat_layout_->addWidget(widget); // after the trailing stretch: the right end
}

int RibbonBar::create_page() {
    auto* page = new QWidget;
    page->setObjectName(QStringLiteral("RibbonPage"));
    page->setAttribute(Qt::WA_StyledBackground, true);
    auto* layout = new QHBoxLayout(page);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(2);
    layout->addStretch(1); // panels inserted before this stretch (left-aligned)

    auto* scroll = new QScrollArea(pages_);
    scroll->setObjectName(QStringLiteral("RibbonScroll"));
    scroll->setWidget(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    const int page_index = pages_->addWidget(scroll);
    panel_order_.emplace_back();
    page_layouts_.push_back(layout);
    page_scrolls_.push_back(scroll);
    return page_index;
}

int RibbonBar::add_tab(const QString& title) {
    const int page = create_page();
    pages_->widget(page)->setProperty("tabName", title);
    const int tab = tabs_->addTab(shown(title));
    tabs_->setTabData(tab, page);
    return page;
}

int RibbonBar::add_contextual_tab(const QString& title, const QColor& accent,
                                  std::function<bool(const RibbonSel&)> predicate) {
    const int page = create_page();
    pages_->widget(page)->setProperty("tabName", title);
    contextual_.push_back(Contextual{page, title, accent, std::move(predicate), false});
    return page;
}

RibbonPanel* RibbonBar::add_panel(int page_index, const QString& title, int priority) {
    auto* panel = new RibbonPanel(title, this);
    panel->set_priority(priority);
    QHBoxLayout* layout = page_layouts_.at(static_cast<std::size_t>(page_index));
    layout->insertWidget(layout->count() - 1, panel); // before the trailing stretch
    panel_order_.at(static_cast<std::size_t>(page_index)).push_back(panel);
    connect(panel, &RibbonPanel::title_dragged, this,
            [this, panel](QPoint global, bool finished) { drag_panel(panel, global, finished); });
    return panel;
}

void RibbonBar::apply_panel_order(int page) {
    auto* layout = page_layouts_.at(static_cast<std::size_t>(page));
    int position = 0;
    for (auto* panel : panel_order_.at(static_cast<std::size_t>(page))) {
        if (is_floating(panel)) continue;
        layout->removeWidget(panel);
        layout->insertWidget(position++, panel);
    }
}

void RibbonBar::cancel_panel_drag() {
    if (dragging_panel_ != nullptr) dragging_panel_->cancel_title_drag();
    dragging_panel_ = nullptr;
    if (panel_drop_marker_ != nullptr) panel_drop_marker_->hide();
    qApp->removeEventFilter(this);
}

void RibbonBar::drag_panel(RibbonPanel* panel, QPoint global, bool finished) {
    const int page = pages_->currentIndex();
    if (page < 0 || is_contextual_page(page) || is_floating(panel)) {
        panel->cancel_title_drag();
        cancel_panel_drag();
        return;
    }
    auto& order = panel_order_.at(static_cast<std::size_t>(page));
    if (std::find(order.begin(), order.end(), panel) == order.end()) {
        cancel_panel_drag();
        return;
    }
    if (!finished && dragging_panel_ == nullptr) {
        dragging_panel_ = panel;
        qApp->installEventFilter(this);
    }
    auto* viewport = page_scrolls_.at(static_cast<std::size_t>(page))->viewport();
    const bool inside = viewport->rect().contains(viewport->mapFromGlobal(global));
    RibbonPanel* before = nullptr;
    int marker_x = viewport->mapToGlobal(QPoint(0, 0)).x();
    if (inside) {
        for (auto* other : order) {
            if (other == panel || other->isHidden() || is_floating(other)) continue;
            const QPoint left = other->mapToGlobal(QPoint(0, 0));
            if (global.x() < left.x() + other->width() / 2) {
                before = other;
                marker_x = left.x();
                break;
            }
            marker_x = left.x() + other->width();
        }
    }
    if (finished) {
        cancel_panel_drag();
        if (inside) {
            std::erase(order, panel);
            order.insert(std::find(order.begin(), order.end(), before), panel);
            apply_panel_order(page);
            schedule_relayout();
            save_shown();
        } else {
            float_panel(panel, global);
        }
        return;
    }
    if (!inside) {
        if (panel_drop_marker_ != nullptr) panel_drop_marker_->hide();
        return;
    }
    if (panel_drop_marker_ == nullptr) {
        panel_drop_marker_ = new QFrame(pages_);
        panel_drop_marker_->setObjectName(QStringLiteral("RibbonPanelDropMarker"));
        panel_drop_marker_->setAttribute(Qt::WA_TransparentForMouseEvents);
        panel_drop_marker_->setAutoFillBackground(true);
        QPalette colors = panel_drop_marker_->palette();
        colors.setColor(QPalette::Window, palette().color(QPalette::Highlight));
        panel_drop_marker_->setPalette(colors);
    }
    const QPoint top = pages_->mapFromGlobal(QPoint(marker_x, viewport->mapToGlobal(QPoint(0, 0)).y()));
    panel_drop_marker_->setGeometry(std::clamp(top.x(), 0, std::max(0, pages_->width() - 3)), top.y(), 3, viewport->height());
    panel_drop_marker_->show();
    panel_drop_marker_->raise();
}

bool RibbonBar::is_floating(const RibbonPanel* panel) const {
    return std::any_of(floating_.begin(), floating_.end(), [&](const Floating& f) { return f.panel == panel; });
}

void RibbonBar::float_panel(RibbonPanel* panel, QPoint global) {
    if (panel == nullptr || is_floating(panel)) {
        return;
    }
    // Where it was, to go back there.
    Floating f;
    f.panel = panel;
    for (int pi = 0; pi < static_cast<int>(page_layouts_.size()) && f.page < 0; ++pi) {
        const int at = page_layouts_[static_cast<std::size_t>(pi)]->indexOf(panel);
        if (at >= 0) {
            f.page = pi;
        }
    }
    if (f.page < 0 || is_contextual_page(f.page)) {
        return; // a contextual tab's panels act on what it is up for, and stay on it
    }
    page_layouts_[static_cast<std::size_t>(f.page)]->removeWidget(panel);
    // A small window of its own, as AutoCAD floats a panel: the panel whole, and the way back.
    // Keep floating panels owned by the ribbon so they are destroyed before the
    // main window deletes their slide-outs.
    auto* win = new QWidget(this, Qt::Tool);
    win->setObjectName(QStringLiteral("FloatingRibbonPanel"));
    win->setWindowTitle(panel->title());
    auto* box = new QVBoxLayout(win);
    box->setContentsMargins(4, 4, 4, 4);
    box->setSpacing(2);
    panel->setParent(win);
    panel->set_state(PanelState::Full);
    box->addWidget(panel);
    panel->set_floating_host(win);
    auto* back = new QToolButton(win);
    back->setObjectName(QStringLiteral("FloatingRibbonPanelReturn"));
    back->setText(Text::tr("Return Panels to Ribbon"));
    back->setAutoRaise(true);
    connect(back, &QToolButton::clicked, this, [this, panel] { dock_panel(panel); });
    box->addWidget(back, 0, Qt::AlignRight);
    win->installEventFilter(this);
    f.window = win;
    floating_.push_back(f);
    panel->show();
    win->adjustSize();
    win->move(global - QPoint(win->width() / 2, 12));
    win->show();
    schedule_relayout(); // the page fits again without it
}

void RibbonBar::dock_panel(RibbonPanel* panel) {
    const auto it = std::find_if(floating_.begin(), floating_.end(), [&](const Floating& f) { return f.panel == panel; });
    if (it == floating_.end()) {
        return;
    }
    const Floating f = *it;
    floating_.erase(it);
    QHBoxLayout* layout = page_layouts_.at(static_cast<std::size_t>(f.page));
    panel->setParent(this);
    panel->set_floating_host(nullptr);
    layout->insertWidget(layout->count() - 1, panel);
    apply_panel_order(f.page);
    panel->show();
    f.window->removeEventFilter(this);
    f.window->hide();
    f.window->deleteLater();
    schedule_relayout();
}

bool RibbonBar::eventFilter(QObject* watched, QEvent* event) {
    if (dragging_panel_ != nullptr) {
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            cancel_panel_drag();
            return true;
        }
        if (event->type() == QEvent::MouseMove) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if ((mouse->buttons() & Qt::LeftButton) != 0) {
                drag_panel(dragging_panel_, mouse->globalPosition().toPoint(), false);
                return true;
            }
            cancel_panel_drag();
        } else if (event->type() == QEvent::MouseButtonRelease &&
                   static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            drag_panel(dragging_panel_, static_cast<QMouseEvent*>(event)->globalPosition().toPoint(), true);
            return true;
        } else if ((event->type() == QEvent::WindowDeactivate && watched == window()) ||
                   (event->type() == QEvent::Hide && (watched == this || watched == dragging_panel_))) {
            cancel_panel_drag();
        }
    }
    if (event->type() == QEvent::Close) {
        for (const Floating& f : floating_) {
            if (f.window == watched) {
                RibbonPanel* panel = f.panel;
                QTimer::singleShot(0, this, [this, panel] { dock_panel(panel); }); // closing it docks it
                break;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

QString RibbonBar::tab_name(int tab_index) const {
    const int page = page_of_tab(tab_index);
    return page < 0 ? QString() : pages_->widget(page)->property("tabName").toString();
}

int RibbonBar::page_of_tab(int tab_index) const {
    if (tab_index < 0 || tab_index >= tabs_->count()) {
        return -1;
    }
    const QVariant v = tabs_->tabData(tab_index);
    return v.isValid() ? v.toInt() : -1;
}

int RibbonBar::tab_for_page(int page_index) const {
    for (int t = 0; t < tabs_->count(); ++t) {
        if (page_of_tab(t) == page_index) {
            return t;
        }
    }
    return -1;
}

bool RibbonBar::is_contextual_page(int page_index) const {
    return std::any_of(contextual_.begin(), contextual_.end(),
                       [&](const Contextual& c) { return c.page_index == page_index; });
}

std::vector<RibbonBar::TabStructure> RibbonBar::structure() const {
    std::vector<TabStructure> out;
    for (int t = 0; t < tabs_->count(); ++t) {
        const int page = page_of_tab(t);
        if (page < 0 || is_contextual_page(page)) {
            continue;
        }
        out.push_back(TabStructure{tab_name(t), false, panels_of(page)});
    }
    for (const Contextual& c : contextual_) {
        out.push_back(TabStructure{c.title, true, panels_of(c.page_index)});
    }
    return out;
}

std::vector<RibbonPanel*> RibbonBar::panels_of(int page_index) const {
    std::vector<RibbonPanel*> out;
    if (page_index < 0 || page_index >= static_cast<int>(page_layouts_.size())) {
        return out;
    }
    QHBoxLayout* layout = page_layouts_[static_cast<std::size_t>(page_index)];
    for (int i = 0; i < layout->count(); ++i) {
        if (QLayoutItem* it = layout->itemAt(i); it != nullptr && it->widget() != nullptr) {
            if (auto* p = qobject_cast<RibbonPanel*>(it->widget())) {
                out.push_back(p);
            }
        }
    }
    return out;
}

void RibbonBar::relayout_page(int page_index) {
    std::vector<RibbonPanel*> panels = panels_of(page_index);
    if (panels.empty() || page_index >= static_cast<int>(page_scrolls_.size())) {
        return;
    }
    QScrollArea* scroll = page_scrolls_[static_cast<std::size_t>(page_index)];
    QWidget* page = scroll->widget();
    if (page == nullptr || pages_->width() <= 1) {
        return; // not laid out yet -- a later resize/show will redo it
    }
    if (in_fit_) {
        return; // re-entrancy: a resize triggered by our own QLayout::activate() must not re-enter
    }
    // ONE synchronous, race-free pass. We reset every panel to Full, then collapse the minimal set
    // (lowest priority first: Full->Compact across panels, then Compact->Collapsed), re-measuring
    // after each step. Correctness hinges on set_state()/force_settle() making each panel's sizeHint
    // accurate IN-LINE -- so unlike the old deferred fitter, the decision does NOT race the deferred
    // QEvent::Polish that follows a Collapsed->Full reparent (the race that clipped the titles + grew
    // a scroll bar on the FIRST maximize, and that a tab switch happened to paper over).
    ++fit_generation_;
    in_fit_ = true;
    page->setUpdatesEnabled(false);
    // RAII: guarantee updates are re-enabled and the latch cleared on EVERY exit path (the avail<=1
    // guard, the all-collapsed fallback, normal convergence) -- the ribbon can never be left frozen.
    struct FitGuard {
        QWidget* page;
        bool* latch;
        ~FitGuard() {
            page->setUpdatesEnabled(true);
            *latch = false;
        }
    } guard{page, &in_fit_};

    if (mode_ == MinimizeMode::PanelTitles || mode_ == MinimizeMode::PanelButtons) {
        // Minimized to panel titles or buttons: every panel folds, whatever the width.
        for (RibbonPanel* p : panels) {
            p->set_title_only(mode_ == MinimizeMode::PanelTitles);
            p->set_state(PanelState::Collapsed);
        }
        if (QLayout* lay = page->layout(); lay != nullptr) {
            lay->invalidate();
            lay->activate();
        }
        return;
    }
    for (RibbonPanel* p : panels) {
        p->set_title_only(false);
        p->set_state(PanelState::Full); // set_state force-settles each panel in-line
    }
    if (QLayout* lay = page->layout(); lay != nullptr) {
        lay->invalidate();
        lay->activate(); // aggregate the now-settled panel sizeHints into the page sizeHint
    }

    const int avail = scroll->viewport()->width();
    if (avail <= 1) {
        return; // geometry not ready; a later resize/show reruns relayout (guard re-enables)
    }

    std::vector<RibbonPanel*> order(panels.begin(), panels.end());
    std::stable_sort(order.begin(), order.end(),
                     [](RibbonPanel* a, RibbonPanel* b) { return a->priority() < b->priority(); });
    while (page->sizeHint().width() > avail) {
        // Pick the next victim: lowest-priority panel still Full (-> Compact); once none remain Full,
        // lowest-priority panel still Compact (-> Collapsed).
        RibbonPanel* victim = nullptr;
        PanelState to = PanelState::Compact;
        for (RibbonPanel* p : order) {
            if (p->state() == PanelState::Full) {
                victim = p;
                break;
            }
        }
        if (victim == nullptr) {
            to = PanelState::Collapsed;
            for (RibbonPanel* p : order) {
                if (p->state() == PanelState::Compact) {
                    victim = p;
                    break;
                }
            }
        }
        if (victim == nullptr) {
            break; // everything is collapsed and it STILL overflows -> the scroll bar is the fallback
        }
        victim->set_state(to); // force-settles the panel in-line
        if (QLayout* lay = page->layout(); lay != nullptr) {
            lay->invalidate();
            lay->activate();
        }
    }

    // Safety net (defensive): if -- on some Qt/style combination -- a panel's sizeHint were STILL
    // short after the in-line force-settle, run exactly one more pass on the next tick. Fires at
    // most once per request (did_recheck_, reset only by schedule_relayout), never when everything
    // is already Collapsed (so the genuine-overflow scroll-bar fallback can't ping-pong), and is
    // gated by fit_generation_ so a newer relayout cancels it. In practice it never fires.
    const bool any_collapsible =
        std::any_of(panels.begin(), panels.end(),
                    [](RibbonPanel* p) { return p->state() != PanelState::Collapsed; });
    if (!did_recheck_ && any_collapsible && page->sizeHint().width() > avail) {
        did_recheck_ = true;
        const int gen = fit_generation_;
        QTimer::singleShot(0, this, [this, page_index, gen] {
            if (gen == fit_generation_) {
                relayout_page(page_index);
            }
        });
    }
}

bool RibbonBar::active_page_fits() const {
    const int page_index = pages_->currentIndex();
    if (page_index < 0 || page_index >= static_cast<int>(page_scrolls_.size())) {
        return true;
    }
    QScrollArea* scroll = page_scrolls_[static_cast<std::size_t>(page_index)];
    QWidget* page = scroll->widget();
    if (page == nullptr) {
        return true;
    }
    const int avail = scroll->viewport()->width();
    if (avail <= 1) {
        return true; // not laid out yet
    }
    if (page->sizeHint().width() <= avail) {
        return true; // fits -- no scroll bar, titles not clipped
    }
    // Overflow is acceptable ONLY when every panel is already fully collapsed: that is the genuine
    // too-narrow case where the horizontal scroll bar is the intended fallback.
    const std::vector<RibbonPanel*> panels = panels_of(page_index);
    return std::all_of(panels.begin(), panels.end(),
                       [](RibbonPanel* p) { return p->state() == PanelState::Collapsed; });
}

void RibbonBar::schedule_relayout() {
    // Coalesce + defer to the event loop so the pass runs AFTER the resize geometry has settled
    // (the scroll viewport width is valid by then). The collapse itself is synchronous within
    // relayout_page; this deferral is only to read a correct available width.
    if (relayout_pending_) {
        return;
    }
    relayout_pending_ = true;
    did_recheck_ = false; // a genuine new request re-arms the one-shot ground-truth re-check
    QTimer::singleShot(0, this, [this] {
        relayout_pending_ = false;
        relayout_page(pages_->currentIndex());
    });
}

void RibbonBar::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    schedule_relayout();
}

void RibbonBar::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    schedule_relayout();
}

void RibbonBar::update_contextual(const RibbonSel& sel) {
    bool changed = false;
    int newly_shown_page = -1;
    // The page the user is on BEFORE we touch the tab bar -- needed because removeTab()
    // makes QTabBar auto-pick an adjacent tab, which we must not mistake for the user's choice.
    const int cur_page_before = page_of_tab(tabs_->currentIndex());
    {
        const QSignalBlocker block(tabs_);
        for (Contextual& c : contextual_) {
            const bool want = c.predicate(sel);
            if (want && !c.shown) {
                const int tab = tabs_->addTab(shown(c.title)); // contextual tabs append after fixed
                tabs_->setTabData(tab, c.page_index);
                tabs_->setTabTextColor(tab, c.accent);
                static_cast<RibbonTabBar*>(tabs_)->set_accent(c.page_index, c.accent);
                c.shown = true;
                changed = true;
                newly_shown_page = c.page_index;
            } else if (!want && c.shown) {
                const int tab = tab_for_page(c.page_index);
                if (tab >= 0) {
                    tabs_->removeTab(tab);
                }
                c.shown = false;
                changed = true;
            }
        }
        if (!changed) {
            return;
        }
        // Decide which tab should be current now.
        int target = -1;
        if (newly_shown_page >= 0) {
            target = tab_for_page(newly_shown_page); // auto-activate the new contextual tab
        } else if (int t = tab_for_page(cur_page_before); t >= 0) {
            target = t; // the page we were on is still tabbed -- stay there
        } else {
            // The active (contextual) tab vanished -> return to the last fixed tab (Home).
            target = tab_for_page(last_fixed_page_);
        }
        if (target >= 0) {
            tabs_->setCurrentIndex(target);
            const int page = page_of_tab(target);
            // page should always be valid (every tab carries its page in tabData); fall back
            // to the last fixed page rather than leave pages_ pointing at a stale index.
            pages_->setCurrentIndex(page >= 0 ? page : last_fixed_page_);
        }
    }
    schedule_relayout();
}

} // namespace musacad::ui
