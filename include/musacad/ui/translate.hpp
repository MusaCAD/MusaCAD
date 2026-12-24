// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <QCoreApplication>

namespace musacad::ui {

/// Texts shown to the user: `Text::tr("Open Drawing")`. One context for the whole interface,
/// so a word is translated once. The same English word with two meanings gets a second
/// argument that tells them apart: `Text::tr("Open", "not closed")`.
struct Text {
    Q_DECLARE_TR_FUNCTIONS(Text)
};

} // namespace musacad::ui
