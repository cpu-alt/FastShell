// Copyright 2026 FastShell contributors. Apache-2.0.
#include "app/SerialTools.h"

#include <QRegularExpression>

namespace serialtools {

const QList<int> &commonBaudRates() {
    static const QList<int> rates{9600, 115200, 38400, 57600, 19200};
    return rates;
}

double readability(const QString &text) {
    int visible = 0;
    int plain = 0;
    for (const QChar c : text) {
        if (c.isSpace()) continue;
        ++visible;
        const char16_t u = c.unicode();
        if ((u >= 0x21 && u <= 0x7E) || (c.isLetter() && u < 0x250)) ++plain;  // ASCII, Latin letters
    }
    if (visible < 3) return -1;
    return double(plain) / visible;
}

bool looksGarbled(const QString &text) {
    const double r = readability(text);
    return r >= 0 && r < 0.75;
}

BaudDetector::BaudDetector(SetBaud setBaud, Send send, Mark mark, Since since, QList<int> candidates, QObject *parent)
    : QObject(parent),
      m_setBaud(std::move(setBaud)),
      m_send(std::move(send)),
      m_mark(std::move(mark)),
      m_since(std::move(since)),
      m_candidates(std::move(candidates)) {}

void BaudDetector::start() {
    if (m_running) return;
    m_running = true;
    tryNext();
}

void BaudDetector::tryNext() {
    if (++m_index >= m_candidates.size()) {
        return finish(m_bestScore >= 0.75 ? m_best : 0);
    }
    const int baud = m_candidates.at(m_index);
    if (!m_setBaud(baud)) {
        m_report << QStringLiteral("%1: refused by the port").arg(baud);
        return tryNext();
    }
    m_mark();
    if (!m_send(QByteArrayLiteral("\r"))) return finish(0);
    QTimer::singleShot(150, this, [this] {
        if (m_running) m_send(QByteArrayLiteral("\r"));
    });
    QTimer::singleShot(listenMs, this, &BaudDetector::judge);
}

void BaudDetector::judge() {
    if (!m_running) return;
    const int baud = m_candidates.at(m_index);
    const QString text = m_since();
    const double r = readability(text);
    static const QRegularExpression prompt(QStringLiteral(R"([#>:\]$]\s*$)"));
    if (r < 0) {
        m_report << QStringLiteral("%1: no answer").arg(baud);
    } else {
        m_report << QStringLiteral("%1: %2% readable").arg(baud).arg(qRound(r * 100));
        // A clean prompt ("Switch>", "User Name:") wins at once.
        double score = r;
        if (r >= 0.95 && prompt.match(text.trimmed()).hasMatch()) score += 1;
        if (score > m_bestScore) {
            m_bestScore = score;
            m_best = baud;
        }
        if (score >= 1.5) return finish(baud);
    }
    tryNext();
}

void BaudDetector::finish(int baud) {
    if (!m_running) return;
    m_running = false;
    if (baud > 0 && m_candidates.value(m_index) != baud) m_setBaud(baud);  // the best was an earlier one
    Q_EMIT finished(baud, m_report.join(QStringLiteral(", ")));
}

}  // namespace serialtools
