// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <QDialog>
#include <QString>
class QTextEdit;
class QKeyEvent;
class QCheckBox;
class QLabel;
class QTextDocument;
class QToolBar;

namespace musacad::ui {

/// Floating multiline editor. Unsupported MTEXT codes remain in source mode;
/// opening and accepting without edits always returns the original source.
class MTextEditor final : public QDialog {
public:
    MTextEditor(const QString& source, double height, const QString& font, QWidget* parent);
    QString text() const;
    bool source_mode() const { return source_mode_; }
    QTextEdit* editor() const { return editor_; }
protected:
    void keyPressEvent(QKeyEvent* event) override;
private:
    bool load_formatted(QTextDocument* document, const QString& source, double height);
    void set_source_mode(bool source);
    void update_mode_controls();
    QString original_;
    QString synced_source_;
    QString source_original_;
    QTextDocument* visual_document_ = nullptr;
    QTextDocument* source_document_ = nullptr;
    QCheckBox* source_box_ = nullptr;
    QLabel* source_notice_ = nullptr;
    QToolBar* format_tools_ = nullptr;
    QToolBar* style_tools_ = nullptr;
    int visual_position_ = 0;
    int visual_anchor_ = 0;
    int source_position_ = 0;
    int source_anchor_ = 0;
    QTextEdit* editor_ = nullptr;
    bool source_mode_ = false;
    double height_ = 2.5;
};

} // namespace musacad::ui
