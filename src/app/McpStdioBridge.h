// Copyright 2026 FastShell contributors. Apache-2.0.
//
// "FastShell.exe --mcp-stdio": a small bridge for MCP clients that start a
// program and talk to it over stdin/stdout (Claude Code, the Claude desktop
// app). Each JSON-RPC line read on stdin is posted to the running FastShell's
// local server (127.0.0.1, with the key from the settings) and the answer is
// written back as one line. Nothing secret goes in the client's config.
//
// While FastShell cannot be reached, the bridge answers initialize and
// tools/list itself, so the client keeps the tools, and each tool call
// returns why (FastShell closed, Claude access off). The first tool call
// starts FastShell when the user left Claude access on.
#pragma once

#include <QByteArray>
#include <QString>

#include <functional>

namespace mcp {

// Body of a complete HTTP response in 'buffer' (removed from it), and its
// status; false while incomplete. Sets 'bad' on a malformed response.
bool parseHttpResponse(QByteArray &buffer, int &status, QByteArray &body, bool &bad);

// JSON-RPC error answer for a request line when FastShell cannot be reached
// (empty for a notification, which gets no answer).
QByteArray unreachableReply(const QByteArray &requestLine, const QString &message);

struct BridgeOptions {
    quint16 port = 0;
    std::function<QByteArray()> token;  // read again after a refused key
    std::function<bool()> enabled;      // Claude access is on in FastShell's settings
    std::function<bool()> start;        // starts FastShell (detached); false if it cannot
    int startWaitMs = 20000;            // then wait this long for its server
};

int runStdioBridge(const BridgeOptions &options);

}  // namespace mcp
