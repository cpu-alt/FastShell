// Copyright 2026 FastShell contributors. Apache-2.0.
#include "app/McpStdioBridge.h"

#include <QDeadlineTimer>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpSocket>
#include <QThread>

#include "app/McpProtocol.h"

#include <cstdio>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace mcp {

namespace {
constexpr int ConnectMs = 3000;
constexpr int ReplyMs = 10 * 60 * 1000;  // a command can wait for approval
constexpr qsizetype MaxResponse = 16 * 1024 * 1024;
}  // namespace

bool parseHttpResponse(QByteArray &buffer, int &status, QByteArray &body, bool &bad) {
    bad = false;
    const qsizetype end = buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        bad = buffer.size() > 64 * 1024;
        return false;
    }
    const QList<QByteArray> lines = buffer.left(end).split('\n');
    const QList<QByteArray> first = lines.first().trimmed().split(' ');
    bool ok = false;
    status = first.size() >= 2 ? first.at(1).toInt(&ok) : 0;
    if (!ok || !first.at(0).startsWith("HTTP/1.")) {
        bad = true;
        return false;
    }
    qint64 length = 0;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray &l = lines.at(i);
        const qsizetype colon = l.indexOf(':');
        if (colon > 0 && l.left(colon).trimmed().toLower() == "content-length") {
            length = l.mid(colon + 1).trimmed().toLongLong(&ok);
            if (!ok || length < 0 || length > MaxResponse) {
                bad = true;
                return false;
            }
        }
    }
    if (buffer.size() < end + 4 + length) return false;
    body = buffer.mid(end + 4, length);
    buffer.remove(0, end + 4 + length);
    return true;
}

QByteArray unreachableReply(const QByteArray &requestLine, const QString &message) {
    const QJsonObject request = QJsonDocument::fromJson(requestLine).object();
    if (!request.contains(QStringLiteral("id"))) return {};
    const QJsonObject reply{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), request.value(QStringLiteral("id"))},
        {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), -32000}, {QStringLiteral("message"), message}}}};
    return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

int runStdioBridge(const BridgeOptions &options) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const quint16 port = options.port;
    QTcpSocket socket;
    QByteArray token = options.token ? options.token() : QByteArray();
    bool started = false;  // FastShell was started once by this bridge

    // One request to FastShell: true when it answered (status and body set).
    auto post = [&](const QByteArray &request, int &status, QByteArray &answer) {
        const QByteArray head = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(port)
                                + "\r\nAuthorization: Bearer " + token
                                + "\r\nContent-Type: application/json\r\nAccept: application/json\r\nContent-Length: ";
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (socket.state() != QAbstractSocket::ConnectedState) {
                socket.abort();
                socket.connectToHost(QHostAddress::LocalHost, port);
                if (!socket.waitForConnected(ConnectMs)) return false;
            }
            socket.write(head + QByteArray::number(request.size()) + "\r\n\r\n" + request);
            if (!socket.waitForBytesWritten(ConnectMs)) {
                socket.abort();
                continue;  // the server closed an idle connection: once more
            }
            QByteArray buffer;
            bool bad = false;
            bool done = false;
            while (!done && !bad && socket.waitForReadyRead(ReplyMs)) {
                buffer += socket.readAll();
                done = parseHttpResponse(buffer, status, answer, bad);
            }
            if (done) return true;
            socket.abort();
            if (!buffer.isEmpty()) return false;
        }
        return false;
    };

    std::string line;
    while (std::getline(std::cin, line)) {
        QByteArray request = QByteArray::fromStdString(line).trimmed();
        if (request.isEmpty()) continue;
        const bool toolCall = QJsonDocument::fromJson(request).object().value(QStringLiteral("method")).toString()
                              == QLatin1String("tools/call");

        QByteArray answer;
        int status = 0;
        bool sent = post(request, status, answer);
        if (!sent && toolCall && !started && options.start && (!options.enabled || options.enabled())) {
            // FastShell is closed: start it, and wait for its server.
            started = options.start();
            const QDeadlineTimer deadline(started ? options.startWaitMs : 0);
            while (started && !sent && !deadline.hasExpired()) {
                QThread::msleep(500);
                token = options.token ? options.token() : token;
                sent = post(request, status, answer);
            }
        }
        if (sent && status == 401 && options.token) {
            token = options.token();  // the user made a new key
            sent = post(request, status, answer);
        }
        if (sent && status == 401) {
            answer = offlineReply(request, QStringLiteral("FastShell refused the connection key: ask the user to restart Claude."));
        } else if (sent && status != 200 && status != 202) {
            answer = unreachableReply(request, QStringLiteral("FastShell answered HTTP %1.").arg(status));
        }
        if (!sent) {
            QString why;
            if (options.enabled && !options.enabled()) {
                why = QStringLiteral("Claude access is off in FastShell: ask the user to turn on Claude > Let Claude use "
                                     "the terminals (in FastShell), then call again.");
            } else if (started) {
                why = QStringLiteral("FastShell was started but does not answer yet: call again in a few seconds (if it "
                                     "keeps failing, ask the user to check FastShell's Claude menu).");
            } else {
                why = QStringLiteral("FastShell is not running: ask the user to open it, then call again.");
            }
            answer = offlineReply(request, why);
        }
        if (!answer.isEmpty()) {
            std::fwrite(answer.constData(), 1, std::size_t(answer.size()), stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);
        }
    }
    return 0;
}

}  // namespace mcp
