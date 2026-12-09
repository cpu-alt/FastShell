// Copyright 2026 FastShell contributors. Apache-2.0.
#include "net/CliLogin.h"

#include <QRegularExpression>

CliLogin::CliLogin(QString user, QString password) : m_userName(std::move(user)), m_secret(password.toUtf8()) {
    // Nothing to answer with: nothing to do.
    if (m_userName.isEmpty() || m_secret.isEmpty() || m_userName.contains(QLatin1Char('\r')) ||
        m_userName.contains(QLatin1Char('\n'))) {
        stop();
    }
}

void CliLogin::stop() {
    m_active = false;
    m_secret.fill('\0');
    m_secret.clear();
}

QByteArray CliLogin::onOutput(const char *data, qsizetype length, qint64 msSinceShell) {
    if (!m_active) return {};
    m_seen += length;
    if (msSinceShell > WindowMs || m_seen > MaxOutput) {
        stop();
        return {};
    }
    // The text without escape sequences, the last line only matters.
    static const QRegularExpression escapes(QStringLiteral(R"(\x1b\[[0-9;?]*[ -/]*[@-~]|\x1b[()][0-9A-Za-z]|\x1b[=>78])"));
    m_tail += QString::fromUtf8(data, length);
    m_tail.remove(escapes);
    m_tail.remove(QLatin1Char('\0'));
    if (m_tail.size() > 400) m_tail = m_tail.right(400);
    const qsizetype cut = std::max(m_tail.lastIndexOf(QLatin1Char('\n')), m_tail.lastIndexOf(QLatin1Char('\r')));
    const QString line = (cut >= 0 ? m_tail.mid(cut + 1) : m_tail).trimmed();
    if (line.isEmpty()) return {};

    static const QRegularExpression pressEnter(QStringLiteral(R"(press\s*<?\s*(enter|return)\s*>?\s*(key\s*)?to\s*continue\W*$)"),
                                               QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression userPrompt(QStringLiteral(R"(^(user\s*name|username|login|user)\s*:$)"),
                                               QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression passwordPrompt(QStringLiteral(R"(^password\s*:$)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression refused(QStringLiteral(R"((denied|fail|invalid|incorrect|wrong|bad\s+password))"),
                                            QRegularExpression::CaseInsensitiveOption);

    // A command prompt: logged in, nothing more to answer.
    static const QRegularExpression commandPrompt(QStringLiteral(R"(^[\w.\-()/@:\[\] ~]{1,80}[#>$]$)"));
    if (commandPrompt.match(line).hasMatch()) {
        stop();
        return {};
    }
    // A refusal already printed: never type anything.
    if (refused.match(m_tail).hasMatch()) {
        stop();
        return {};
    }
    if (!m_enter && !m_user && pressEnter.match(line).hasMatch()) {
        m_enter = true;
        m_tail.clear();
        return QByteArrayLiteral("\r");
    }
    if (!m_user && userPrompt.match(line).hasMatch()) {
        m_user = true;
        m_tail.clear();
        return m_userName.toUtf8() + '\r';
    }
    // The password only after FastShell answered Username: (the second login,
    // not another password question).
    if (m_user && !m_password && passwordPrompt.match(line).hasMatch()) {
        m_password = true;
        QByteArray keys = m_secret + '\r';
        stop();  // one attempt
        return keys;
    }
    // A second Username: after ours (refused), or anything else after it: done.
    if (m_user && userPrompt.match(line).hasMatch()) stop();
    return {};
}
