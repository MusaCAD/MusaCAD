// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/theme.hpp"

#include <QApplication>
#include <QColor>
#include <QPainter>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleOption>
#include <QtGlobal>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QStyleHints>
#endif

namespace musacad::ui {

namespace {
/// A dark palette matching the QSS, used for every surface QSS doesn't reach
/// (native-style dialogs, message boxes, menus, the file picker).
QPalette dark_palette() {
    const QColor window(0x2b, 0x2b, 0x2b);
    const QColor base(0x23, 0x23, 0x23);
    const QColor alt(0x32, 0x32, 0x32);
    const QColor text(0xd6, 0xd6, 0xd6);
    const QColor button(0x3c, 0x3c, 0x3c);
    const QColor highlight(0x4a, 0x90, 0xd9);
    const QColor disabled(0x70, 0x70, 0x70);

    QPalette p;
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, alt);
    p.setColor(QPalette::ToolTipBase, alt);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, button);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::Link, highlight);
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::PlaceholderText, disabled);
    p.setColor(QPalette::Disabled, QPalette::Text, disabled);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
    p.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
    return p;
}

/// Fusion draws the frame of a check box darker than the window, so an empty one can hardly be
/// seen on this palette. The same box with a light frame.
class DarkFusionStyle : public QProxyStyle {
public:
    DarkFusionStyle() : QProxyStyle(QStringLiteral("Fusion")) {}

    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                       const QWidget* widget) const override {
        QProxyStyle::drawPrimitive(element, option, painter, widget);
        if (option == nullptr ||
            (element != PE_IndicatorCheckBox && element != PE_IndicatorItemViewItemCheck)) {
            return;
        }
        painter->save();
        painter->setBrush(Qt::NoBrush);
        painter->setPen(option->state & State_Enabled ? QColor(0x80, 0x80, 0x80)
                                                      : QColor(0x50, 0x50, 0x50));
        painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
        painter->restore();
    }
};
} // namespace

void apply_dark_theme(QApplication& app) {
    // Fusion honors the palette consistently across platforms (unlike native
    // styles, which may ignore it and render light dialogs).
    QApplication::setStyle(new DarkFusionStyle);
    QApplication::setPalette(dark_palette());
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // Announce the dark preference to the OS / portal (affects native pickers and,
    // on some compositors, window decorations).
    app.styleHints()->setColorScheme(Qt::ColorScheme::Dark);
#endif
    app.setStyleSheet(dark_theme_qss());
}

QString dark_theme_qss() {
    // Single source of styling. Colors approximate the AutoCAD 2023 dark theme.
    return QStringLiteral(R"QSS(
* {
    color: #d6d6d6;
    font-size: 11px;
}
QMainWindow, QWidget#MusaFrame {
    background: #2b2b2b;
}

/* ----- Quick Access Toolbar strip ----- */
QWidget#QatStrip {
    background: #3c3c3c;
    border-bottom: 1px solid #1f1f1f;
}
/* The File button: outlined and with an arrow, so that it reads as a menu and not as a title. */
#AppButton {
    background: #4a4a4a;
    color: #f0f0f0;
    font-weight: 600;
    border: 1px solid #626262;
    border-radius: 4px;
    padding: 2px 22px 2px 8px;
    margin: 1px 2px;
}
#AppButton:hover { background: #575757; border-color: #0bd1b5; }
#AppButton:pressed, #AppButton:open { background: #333333; border-color: #0bd1b5; }
#AppButton::menu-indicator {
    image: url(:/ribbon/chevron-down.svg);
    width: 10px;
    height: 10px;
    subcontrol-origin: padding;
    subcontrol-position: center right;
    right: 7px;
}
QWidget#QatStrip QToolButton {
    background: transparent;
    border: none;
    padding: 3px;
}
QWidget#QatStrip QToolButton:hover { background: #505050; border-radius: 3px; }
QWidget#QatStrip QToolButton:disabled { color: #777; }

/* ----- Tooltips (used by ribbon + status bar) ----- */
QToolTip {
    background: #20242b;
    color: #e8eaed;
    border: 1px solid #5a6270;
    padding: 5px 8px;
}

/* ----- Ribbon ----- */
QWidget#Ribbon { background: #333333; }
QTabBar#RibbonTabs { background: #333333; border: none; }
QTabBar#RibbonTabs::tab {
    background: #333333;
    padding: 6px 16px;
    border: none;
    color: #c0c0c0;
}
QTabBar#RibbonTabs::tab:selected {
    background: #3f3f3f;
    color: #ffffff;
    border-bottom: 2px solid #0bd1b5; /* the mark's teal */
}
QTabBar#RibbonTabs::tab:hover:!selected { color: #ffffff; }
QWidget#RibbonPage { background: #3f3f3f; }
QScrollArea#RibbonScroll { background: #3f3f3f; border: none; }

QFrame#RibbonPanel, QFrame#RibbonPopout {
    background: #3f3f3f;
    border: none;
    border-right: 1px solid #4a4a4a;
}
QFrame#RibbonPopout {
    border: 1px solid #5a6270;
    border-radius: 4px;
}
QLabel#RibbonPanelTitle {
    color: #8e9298;
    font-size: 10px;
    padding-top: 1px;
    qproperty-alignment: AlignCenter;
}
/* The title of a panel with a slide-out ("Draw ▾"): the same text, clickable. */
QToolButton#RibbonPanelTitleButton {
    color: #8e9298;
    font-size: 10px;
    background: transparent;
    border: none;
    padding: 0px 2px;
}
QToolButton#RibbonPanelTitleButton:hover { color: #ffffff; background: #4d5562; border-radius: 2px; }
/* The dialog launcher at the right of a title. */
QToolButton#RibbonLauncher { background: transparent; border: none; padding: 0px; }
QToolButton#RibbonLauncher:hover { background: #4d5562; border-radius: 2px; }
/* A column of small buttons lines its labels up. */
QWidget#RibbonColumn QToolButton { text-align: left; }
QFrame#RibbonPanel QToolButton, QFrame#RibbonPopout QToolButton {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 3px;
    /* NB: no `padding` here -- QStyleSheetStyle omits QToolButton padding from sizeHint()
       (a Qt quirk with ToolButtonTextUnderIcon), which made the collapse measurement
       under-count the row width/height (spurious scroll bar + clipped panel titles). Spacing
       comes from the layout margins/spacing instead (those ARE in sizeHint). */
}
QFrame#RibbonPanel QToolButton:hover:enabled, QFrame#RibbonPopout QToolButton:hover:enabled {
    background: #4d5562;
    border: 1px solid #0bd1b5;
}
QFrame#RibbonPanel QToolButton:pressed:enabled, QFrame#RibbonPopout QToolButton:pressed:enabled {
    background: #1d5b57;
}
QFrame#RibbonPanel QToolButton:checked, QFrame#RibbonPopout QToolButton:checked {
    background: #1d5b57;
    border: 1px solid #0bd1b5;
}
QFrame#RibbonPanel QToolButton:disabled, QFrame#RibbonPopout QToolButton:disabled {
    color: #6f6f6f;
}
/* Dropdown / split buttons paint their own chevron (RibbonButton in ribbon_bar.cpp): under
   the label of a large button, at the right of a small one -- AutoCAD's two shapes. */

/* ----- File / layout tab rows ----- */
QTabBar#FileTabs::tab, QTabBar#LayoutTabs::tab {
    background: #2b2b2b;
    color: #c0c0c0;
    padding: 3px 14px;
    border: 1px solid #1f1f1f;
}
QTabBar#FileTabs::tab:selected, QTabBar#LayoutTabs::tab:selected {
    background: #3f3f3f;
    color: #ffffff;
}

/* ----- Command line palette ----- */
QPlainTextEdit#CommandScrollback {
    background: #1e1e1e;
    border: 1px solid #1f1f1f;
    color: #cfcfcf;
}
QLineEdit#CommandInput {
    background: #1e1e1e;
    border: 1px solid #4a4a4a;
    padding: 3px;
    color: #ffffff;
}
QLabel#CommandPrompt { color: #9acd6a; }
QListWidget#CommandSuggest {
    background: #1b1b1b;
    border: 1px solid #4a90d9;
    color: #e0e0e0;
}
QListWidget#CommandSuggest::item:selected {
    background: #4a90d9;
    color: #ffffff;
}

/* ----- Dynamic Input: on-geometry field tooltips ----- */
QFrame#DynFieldTip {
    background: #1e1e1e;
    border: 1px solid #4a90d9;
    border-radius: 2px;
}
QLabel#DynFieldLabel { color: #9a9a9a; }
QLineEdit#DynFieldValue {
    background: #161616;
    border: 1px solid #3a3a3a;
    padding: 1px 3px;
    color: #ffffff;
}
QLineEdit#DynFieldValue:focus { border: 1px solid #7cc0ff; }

/* ----- Status bar ----- */
QStatusBar { background: #232323; }
QStatusBar QToolButton {
    background: transparent;
    border: 1px solid transparent;
    padding: 2px 8px;
    color: #b0b0b0;
}
QStatusBar QToolButton:hover { background: #3a3a3a; border-radius: 3px; }
/* The split buttons (OSNAP, POLAR): the arrow part sits in the button, whatever its state. */
QStatusBar QToolButton::menu-button {
    background: transparent;
    border: none;
    border-left: 1px solid #3a3a3a;
    width: 12px;
}
QStatusBar QToolButton:checked {
    background: #2f4a66;
    color: #7cc0ff;
    border: 1px solid #4a90d9;
    border-radius: 3px;
}
QStatusBar QLabel#CoordReadout {
    color: #d6d6d6;
    padding: 0 8px;
}
/* An available update: the mark's teal, quiet until hovered. */
QToolButton#UpdateIndicator { padding: 3px; border: 1px solid transparent; border-radius: 4px; }
QToolButton#UpdateIndicator:hover { background: #1f4d47; }
QToolButton#UpdateIndicator:focus { border-color: #0bd1b5; }
/* Something waits for the next start: amber, the one warm thing in the header. */
QPushButton#RestartPill {
    background: #f0a63a;
    color: #2a1c05;
    font-weight: 600;
    border: 1px solid #f0a63a;
    border-radius: 11px;
    padding: 3px 12px 3px 9px;
    margin: 0 8px;
}
QPushButton#RestartPill:hover { background: #ffbd5c; border-color: #ffbd5c; }
QPushButton#RestartPill:pressed { background: #d68f28; }
QPushButton#RestartPill:focus { border-color: #ffffff; }

/* ----- Windows: buttons, groups, tabs, lists ----- */
QDialog QPushButton {
    background: #3a3d41;
    border: 1px solid #55595f;
    border-radius: 5px;
    padding: 5px 14px;
    min-height: 16px;
}
QDialog QPushButton:hover { background: #454950; border-color: #6c727a; }
QDialog QPushButton:pressed { background: #2f3236; }
QDialog QPushButton:focus { border-color: #0bd1b5; }
QDialog QPushButton:default { background: #10756a; border-color: #159384; color: #ffffff; }
QDialog QPushButton:default:hover { background: #148a7d; border-color: #0bd1b5; }
QDialog QPushButton:checked { background: #1d5b57; border-color: #0bd1b5; }
QDialog QPushButton:disabled { background: #303234; border-color: #3d4043; color: #737679; }
QDialog QPushButton:flat { background: transparent; border-color: transparent; }
QDialogButtonBox { dialogbuttonbox-buttons-have-icons: 0; }
QDialog QGroupBox {
    background: #2f3133;
    border: 1px solid #43474b;
    border-radius: 7px;
    margin-top: 17px;
    padding: 8px 6px 6px 6px;
}
QDialog QGroupBox::title {
    subcontrol-origin: margin;
    subcontrol-position: top left;
    left: 2px;
    color: #aeb4ba;
    font-weight: 600;
}
QDialog QTabWidget::pane { border: 1px solid #43474b; border-radius: 6px; top: -1px; }
QDialog QTabBar::tab {
    background: transparent;
    color: #aeb4ba;
    padding: 7px 14px;
    border: none;
    border-bottom: 2px solid transparent;
}
QDialog QTabBar::tab:selected { color: #ffffff; border-bottom: 2px solid #0bd1b5; }
QDialog QTabBar::tab:hover:!selected { color: #ffffff; }
QDialog QHeaderView::section {
    background: #34373a;
    color: #aeb4ba;
    border: none;
    border-right: 1px solid #43474b;
    border-bottom: 1px solid #43474b;
    padding: 4px 6px;
}
QLabel#DialogTitle { font-size: 20px; font-weight: 600; color: #ffffff; }
QLabel#DialogIntro { font-size: 12px; color: #aeb4ba; }

/* ----- Modules window ----- */
QDialog#ModulesWindow QTabWidget::pane { border: none; border-top: 1px solid #43474b; border-radius: 0; }
QDialog#ModulesWindow QTabBar::tab { font-size: 13px; padding: 8px 16px; }
QDialog#ModulesWindow QScrollArea, QWidget#ModulesInstalled, QWidget#ModulesAvailable { background: #2b2b2b; }
QFrame#ModuleCard { background: #34373a; border: 1px solid #43474b; border-radius: 9px; }
QFrame#ModuleCard:hover { border-color: #5d6369; }
QLabel#ModuleName { font-size: 15px; font-weight: 600; color: #ffffff; }
QLabel#ModuleVersion, QLabel#ModuleBy { color: #9aa0a6; }
QLabel#ModuleDescription { font-size: 12px; color: #d6d6d6; }
QLabel#ModuleNewer { background: #5a421a; color: #ffcf85; border-radius: 8px; padding: 2px 8px; }
QLabel#ModuleHave { background: #1d4a45; color: #7fe6d6; border-radius: 8px; padding: 2px 8px; }
QLabel#ModuleCan { background: #43474c; color: #c4c9ce; border-radius: 8px; padding: 2px 8px; }
QLabel#ModuleProblem { color: #ffcf85; }
QLabel#ModulesEmpty { font-size: 13px; color: #aeb4ba; }
QPushButton#ModuleCommands, QPushButton#ModuleWebsite { color: #5fd9c9; padding: 2px 6px; }
QPushButton#ModuleCommands:hover, QPushButton#ModuleWebsite:hover { color: #ffffff; background: #454950; }
QPushButton#ModuleCommands:checked { color: #ffffff; background: #454950; border-color: transparent; }
QDialog#ModulesWindow QPushButton[primary="true"]:enabled { background: #10756a; border-color: #159384; color: #ffffff; font-weight: 600; }
QDialog#ModulesWindow QPushButton[primary="true"]:enabled:hover { background: #148a7d; border-color: #0bd1b5; }
QFrame#RestartBanner { background: #3d3220; border: 1px solid #8a6526; border-radius: 7px; }
QFrame#RestartBanner QLabel { color: #ffdca6; font-size: 12px; }
QPushButton#ModulesRestart { background: #f0a63a; border-color: #f0a63a; color: #2a1c05; font-weight: 600; }
QPushButton#ModulesRestart:hover { background: #ffbd5c; border-color: #ffbd5c; }
)QSS");
}

} // namespace musacad::ui
