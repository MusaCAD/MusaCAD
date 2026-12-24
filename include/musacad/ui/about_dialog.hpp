// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <QDialog>
#include <QString>

namespace musacad::ui {

/// Help > About: the program and its links, the build (to paste into an issue), the people,
/// the libraries, the license and the privacy notes.
class AboutDialog : public QDialog {
public:
    /// `build`: the lines that describe this build and system.
    AboutDialog(const QString& build, QWidget* parent);
};

} // namespace musacad::ui
