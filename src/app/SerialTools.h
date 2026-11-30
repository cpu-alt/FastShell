// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Console helpers that need no GUI (tested): how readable a console output
// is (a wrong serial speed prints noise), and BaudDetector, which tries the
// usual speeds one after the other until the device answers in clear text.
// Used by the tab menu (Serial speed > Detect) and the Claude tool "serial".
#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

namespace serialtools {

// 9600 (Cisco IOS), 115200 (Catalyst 1200/1300, FS, most Linux boards), then
// the rarer ones.
const QList<int> &commonBaudRates();

// Share of plain characters (printable ASCII, accented letters, spaces) in
// text, 0..1. -1 when there is almost nothing to judge (fewer than 3
// visible characters).
double readability(const QString &text);
// Enough noise to be a wrong serial speed.
bool looksGarbled(const QString &text);

// Tries each speed: set it, send Enter (twice: autobaud consoles such as the
// Catalyst 1200 lock on the second one), listen, score what came back. Stops
// at the first clear answer. finished(baud, report): baud 0 when nothing
// readable came back (the caller restores the old speed).
class BaudDetector : public QObject {
    Q_OBJECT

public:
    using SetBaud = std::function<bool(int)>;
    using Send = std::function<bool(const QByteArray &)>;
    using Mark = std::function<void()>;      // remember where the output is now
    using Since = std::function<QString()>;  // text received after the mark

    BaudDetector(SetBaud setBaud, Send send, Mark mark, Since since, QList<int> candidates = commonBaudRates(),
                 QObject *parent = nullptr);

    int listenMs = 1200;
    void start();
    bool isRunning() const { return m_running; }

Q_SIGNALS:
    void finished(int baud, const QString &report);

private:
    void tryNext();
    void judge();
    void finish(int baud);

    SetBaud m_setBaud;
    Send m_send;
    Mark m_mark;
    Since m_since;
    QList<int> m_candidates;
    int m_index = -1;
    int m_best = 0;
    double m_bestScore = 0;
    bool m_running = false;
    QStringList m_report;
};

}  // namespace serialtools
