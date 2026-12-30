// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

// `musacad --mcp`: a Model Context Protocol server on standard input and output, so that an AI
// tool can read and draw in a drawing. Each tool is one method of the connection (docs/LIVE.md).

#include <cstdio>
#include <memory>
#include <string>

#include <QJsonObject>
#include <QJsonValue>

#include "musacad/live/client.hpp"
#include "musacad/live/service.hpp"

namespace musacad::live {

/// What the MCP server calls the methods on.
class Caller {
public:
    virtual ~Caller() = default;
    /// Throws RpcError.
    virtual QJsonValue call(const QString& method, const QJsonObject& params) = 0;
};

/// The Musa CAD that is running; connects when a call needs it, and again if it was lost, so the
/// AI tool can be started before Musa CAD is.
class RemoteCaller final : public Caller {
public:
    explicit RemoteCaller(qint64 pid = 0, QStringList folders = candidate_folders()) : pid_(pid), folders_(std::move(folders)) {}
    QJsonValue call(const QString& method, const QJsonObject& params) override;

private:
    Client client_;
    qint64 pid_;
    QStringList folders_;
};

/// A drawing file, read without a window.
class FileCaller final : public Caller {
public:
    FileCaller(const std::string& path, bool can_change) : backend_(path), service_(backend_, can_change) {}
    QJsonValue call(const QString& method, const QJsonObject& params) override { return service_.call(method, params); }
    [[nodiscard]] FileBackend& backend() { return backend_; }

private:
    FileBackend backend_;
    Service service_;
};

struct McpOptions {
    bool read_only = false; ///< offers the tools that read only
};

/// The server's tools, as `tools/list` gives them.
[[nodiscard]] QJsonArray mcp_tools(const McpOptions& options);
/// One incoming message; the answer, or nothing for a notification.
[[nodiscard]] QByteArray mcp_handle(Caller& caller, const McpOptions& options, const QByteArray& line);
/// Reads lines from `in` until it ends, answers on `out`. Returns the exit code.
int run_mcp(Caller& caller, const McpOptions& options, std::FILE* in, std::FILE* out);

} // namespace musacad::live
