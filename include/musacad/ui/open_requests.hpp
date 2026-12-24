// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <QStringList>
#include <functional>
#include <memory>

class QLocalServer;

namespace musacad::ui {

/// Drawings opened from the file manager while Musa CAD runs: the new program hands them to
/// the window that is already there, which opens them as tabs. Only programs of the same user
/// can ask.
class OpenRequests {
public:
    /// `open` opens the files and says whether it could: not while a window waits for an answer.
    explicit OpenRequests(std::function<bool(const QStringList&)> open, const QString& name = default_name());
    ~OpenRequests();

    /// Whether the Musa CAD that is running took the files. False: open them here.
    [[nodiscard]] static bool hand_over(const QStringList& files, const QString& name = default_name());
    [[nodiscard]] static QString default_name();

private:
    void answer();

    std::function<bool(const QStringList&)> open_;
    std::unique_ptr<QLocalServer> server_;
};

} // namespace musacad::ui
