// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Boot interruption and recovery procedures (+ the Claude tools boot_interrupt,
// recovery_procedure and send_keys "break").
#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

#include "app/BootRecovery.h"
#include "app/McpProtocol.h"
#include "app/SerialTools.h"

namespace {

void app() {
    static int argc = 1;
    static char name[] = "recovery-tests";
    static char *argv[] = {name, nullptr};
    if (!QCoreApplication::instance()) new QCoreApplication(argc, argv);
}

void spin(int ms) {
    const qint64 end = QDateTime::currentMSecsSinceEpoch() + ms;
    while (QDateTime::currentMSecsSinceEpoch() < end) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

// A router console: after a few BREAKs (or keys), ROMMON shows.
class Console : public mcp::Host {
public:
    QString kind = QStringLiteral("serial");
    QString detail = QStringLiteral("COM4 9600 8N1");
    int baud = 9600;
    int deviceBaud = 0;  // > 0: Enter gets an answer, clear only at this speed
    mcp::Access access = mcp::Access::Full;
    QStringList screen{QStringLiteral("Username:")};
    std::uint64_t revision = 1;
    int breaks = 0;
    int breaksToRommon = 3;
    QByteArray sent;
    int approvals = 0;
    bool approveAnswer = true;
    QString approved;

    QList<mcp::SessionInfo> sessions() const override {
        mcp::SessionInfo s;
        s.id = 5;
        s.title = QStringLiteral("COM4");
        s.kind = kind;
        s.running = true;
        s.access = access;
        s.detail = detail;
        return {s};
    }
    bool text(int id, std::int64_t from, int maxLines, mcp::Text &out) const override {
        if (id != 5) return false;
        out.cursorLine = screen.size() - 1;
        out.revision = revision;
        std::int64_t first = from < 0 ? out.cursorLine - maxLines + 1 : from;
        first = std::max<std::int64_t>({first, out.cursorLine - maxLines + 1, 0});
        out.first = first;
        out.lines = screen.mid(int(first));
        return true;
    }
    bool send(int id, const QByteArray &data) override {
        if (id != 5) return false;
        sent += data;
        if (deviceBaud > 0 && data == "\r") {
            screen << (baud == deviceBaud ? QStringLiteral("NW-SW3#")
                                          : QString::fromUtf8("{>Z\xef\xbf\xbd\xef\xbf\xbdsK\xef\xbf\xbd[\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd"));
            ++revision;
        }
        return true;
    }
    int serialBaud(int id) const override { return id == 5 && kind == QLatin1String("serial") ? baud : 0; }
    bool setSerialBaud(int id, int b) override {
        if (id != 5) return false;
        baud = b;
        return true;
    }
    bool sendBreak(int id) override {
        if (id != 5 || kind != QLatin1String("serial")) return false;
        if (++breaks == breaksToRommon) {
            screen << QStringLiteral("System Bootstrap, Version 15.0(1r)M15") << QStringLiteral("rommon 1 > ");
            ++revision;
        }
        return true;
    }
    void approve(int, const QString &what, std::function<void(bool)> done) override {
        ++approvals;
        approved = what;
        done(approveAnswer);
    }
};

QJsonObject call(mcp::Protocol &protocol, const QString &tool, const QJsonObject &args) {
    QJsonObject result;
    bool done = false;
    protocol.handle({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 1},
                     {QStringLiteral("method"), QStringLiteral("tools/call")},
                     {QStringLiteral("params"), QJsonObject{{QStringLiteral("name"), tool}, {QStringLiteral("arguments"), args}}}},
                    [&](const QJsonObject &r) {
                        result = r.value(QStringLiteral("result")).toObject();
                        done = true;
                    });
    const qint64 end = QDateTime::currentMSecsSinceEpoch() + 5000;
    while (!done && QDateTime::currentMSecsSinceEpoch() < end) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    EXPECT_TRUE(done);
    return result;
}

QString textOf(const QJsonObject &r) {
    return r.value(QStringLiteral("content")).toArray().at(0).toObject().value(QStringLiteral("text")).toString();
}
bool isError(const QJsonObject &r) {
    return r.value(QStringLiteral("isError")).toBool();
}

}  // namespace

TEST(Recovery, BootPrompts) {
    const QRegularExpression &re = recovery::bootPromptPattern();
    EXPECT_TRUE(recovery::reachedBootPrompt({QStringLiteral("rommon 1 > ")}, re));
    EXPECT_TRUE(recovery::reachedBootPrompt({QStringLiteral("rommon 2 >")}, re));
    EXPECT_TRUE(recovery::reachedBootPrompt({QStringLiteral("switch: ")}, re));
    EXPECT_TRUE(recovery::reachedBootPrompt({QStringLiteral("loader>")}, re));
    EXPECT_TRUE(recovery::reachedBootPrompt({QStringLiteral("               Startup Menu")}, re));
    EXPECT_TRUE(recovery::reachedBootPrompt({QStringLiteral("[3]  Password Recovery Procedure")}, re));
    EXPECT_FALSE(recovery::reachedBootPrompt({QStringLiteral("Router>")}, re));
    EXPECT_FALSE(recovery::reachedBootPrompt({QStringLiteral("Switch#")}, re));
    EXPECT_FALSE(recovery::reachedBootPrompt({QStringLiteral("System Bootstrap, Version 15.0(1r)M15")}, re));
    EXPECT_FALSE(recovery::reachedBootPrompt({QStringLiteral("Username:")}, re));
    // Only the last lines count: an old prompt higher up does not.
    QStringList lines{QStringLiteral("rommon 1 >")};
    for (int i = 0; i < 6; ++i) lines << QStringLiteral("Router>");
    EXPECT_FALSE(recovery::reachedBootPrompt(lines, re));
}

TEST(Recovery, Interrupts) {
    recovery::Interrupt i = recovery::Interrupt::None;
    EXPECT_TRUE(recovery::parseInterrupt(QStringLiteral("BREAK"), &i));
    EXPECT_EQ(i, recovery::Interrupt::Break);
    EXPECT_TRUE(recovery::parseInterrupt(QStringLiteral("escape"), &i));
    EXPECT_EQ(recovery::interruptBytes(i), QByteArray("\x1b"));
    EXPECT_TRUE(recovery::parseInterrupt(QStringLiteral("wait"), &i));
    EXPECT_EQ(i, recovery::Interrupt::None);
    EXPECT_TRUE(recovery::interruptBytes(i).isEmpty());
    EXPECT_FALSE(recovery::parseInterrupt(QStringLiteral("mode-button"), &i));
    EXPECT_FALSE(recovery::parseInterrupt(QStringLiteral("reload"), &i));
}

TEST(Recovery, Procedures) {
    ASSERT_GE(recovery::procedures().size(), 5);
    QStringList ids;
    for (const recovery::Procedure &p : recovery::procedures()) {
        EXPECT_FALSE(ids.contains(p.id)) << p.id.toStdString();
        ids << p.id;
        EXPECT_FALSE(p.steps.isEmpty());
        if (!p.untilPattern.isEmpty()) {
            EXPECT_TRUE(QRegularExpression(p.untilPattern).isValid());
        }
        for (const recovery::Step &s : p.steps) {
            for (const QString &c : s.commands) {
                // Never a real password in a procedure: placeholders only.
                if (c.contains(QLatin1String("secret")) || c.contains(QLatin1String("password"))) {
                    EXPECT_TRUE(recovery::needsUser(c)) << c.toStdString();
                }
            }
        }
    }
    const recovery::Procedure *router = recovery::findProcedure(QStringLiteral("CISCO-ROUTER-RESET"));
    ASSERT_NE(router, nullptr);
    EXPECT_EQ(router->interrupt, recovery::Interrupt::Break);
    const QString text = recovery::describe(*router);
    EXPECT_TRUE(text.contains(QLatin1String("confreg 0x2142")));
    EXPECT_TRUE(text.contains(QLatin1String("config-register 0x2102")));
    EXPECT_TRUE(text.contains(QLatin1String("erase startup-config")));
    EXPECT_EQ(recovery::findProcedure(QStringLiteral("nope")), nullptr);
    EXPECT_TRUE(recovery::needsUser(QStringLiteral("enable secret <NEW_ENABLE_SECRET>")));
    EXPECT_FALSE(recovery::needsUser(QStringLiteral("show version | include register")));
}

TEST(Recovery, InterrupterStopsAtThePrompt) {
    app();
    QStringList screen{QStringLiteral("Booting...")};
    int fired = 0;
    recovery::BootInterrupter interrupter(
        [&] {
            if (++fired == 4) screen << QStringLiteral("rommon 1 >");
            return true;
        },
        [&] { return screen; }, recovery::bootPromptPattern(), 5000);
    interrupter.intervalMs = 10;
    bool matched = false;
    int signals = 0;
    QObject::connect(&interrupter, &recovery::BootInterrupter::finished, [&](bool m, double) {
        matched = m;
        ++signals;
    });
    interrupter.start();
    spin(300);
    EXPECT_TRUE(matched);
    EXPECT_EQ(signals, 1);
    EXPECT_EQ(fired, 4);  // no BREAK once the prompt shows
    EXPECT_FALSE(interrupter.isRunning());
}

TEST(Recovery, InterrupterTimeoutAndStop) {
    app();
    int fired = 0;
    recovery::BootInterrupter timeout([&] { return ++fired, true; }, [] { return QStringList{QStringLiteral("Router>")}; },
                                      recovery::bootPromptPattern(), 80);
    timeout.intervalMs = 10;
    bool matched = true;
    QObject::connect(&timeout, &recovery::BootInterrupter::finished, [&](bool m, double) { matched = m; });
    timeout.start();
    spin(300);
    EXPECT_FALSE(matched);
    EXPECT_GT(fired, 2);

    recovery::BootInterrupter stopped([] { return true; }, [] { return QStringList(); }, recovery::bootPromptPattern(), 10000);
    int signals = 0;
    QObject::connect(&stopped, &recovery::BootInterrupter::finished, [&](bool, double) { ++signals; });
    stopped.start();
    stopped.stop();
    stopped.stop();
    EXPECT_EQ(signals, 1);

    // The session is gone: it ends at once.
    recovery::BootInterrupter gone([] { return false; }, [] { return QStringList(); }, recovery::bootPromptPattern(), 10000);
    bool ended = false;
    QObject::connect(&gone, &recovery::BootInterrupter::finished, [&](bool, double) { ended = true; });
    gone.start();
    EXPECT_TRUE(ended);
}

TEST(Recovery, ClaudeBootInterrupt) {
    app();
    Console console;
    mcp::Protocol protocol(&console);
    protocol.interruptIntervalMs = 10;

    const QJsonObject r = call(protocol, QStringLiteral("boot_interrupt"), {{QStringLiteral("session"), 5}});
    EXPECT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QLatin1String("Boot loader prompt reached")));
    EXPECT_TRUE(textOf(r).contains(QLatin1String("rommon 1 >")));
    EXPECT_EQ(console.breaks, 3);
    EXPECT_EQ(console.approvals, 1);  // always confirmed, even with full access
    EXPECT_TRUE(console.approved.contains(QLatin1String("BREAK")));
}

TEST(Recovery, ClaudeBootInterruptRules) {
    app();
    Console console;
    mcp::Protocol protocol(&console);
    protocol.interruptIntervalMs = 10;

    console.approveAnswer = false;
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("boot_interrupt"), {{QStringLiteral("session"), 5}})));
    EXPECT_EQ(console.breaks, 0);
    console.approveAnswer = true;

    EXPECT_TRUE(isError(call(protocol, QStringLiteral("boot_interrupt"),
                             {{QStringLiteral("session"), 5}, {QStringLiteral("method"), QStringLiteral("reload")}})));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("boot_interrupt"),
                             {{QStringLiteral("session"), 5}, {QStringLiteral("until"), QStringLiteral("([")}})));

    // Timeout: an error with what was seen.
    console.breaksToRommon = 1000;
    const QJsonObject late = call(protocol, QStringLiteral("boot_interrupt"),
                                  {{QStringLiteral("session"), 5}, {QStringLiteral("timeout_seconds"), 1}});
    EXPECT_TRUE(isError(late));
    EXPECT_TRUE(textOf(late).contains(QLatin1String("No boot loader prompt")));

    // Esc: keys are sent, not BREAKs.
    console.sent.clear();
    console.screen = {QStringLiteral("Autoboot in 2 seconds - press RETURN or Esc. to abort")};
    QTimer::singleShot(60, [&] {
        console.screen << QStringLiteral("Startup Menu");
        ++console.revision;
    });
    const QJsonObject esc = call(protocol, QStringLiteral("boot_interrupt"),
                                 {{QStringLiteral("session"), 5}, {QStringLiteral("method"), QStringLiteral("esc")}});
    EXPECT_FALSE(isError(esc)) << textOf(esc).toStdString();
    EXPECT_TRUE(console.sent.startsWith("\x1b"));

    // BREAK needs a serial line.
    console.kind = QStringLiteral("ssh");
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("boot_interrupt"), {{QStringLiteral("session"), 5}})));

    // Read only: nothing at all.
    console.kind = QStringLiteral("serial");
    console.access = mcp::Access::ReadOnly;
    const int before = console.breaks;
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("boot_interrupt"), {{QStringLiteral("session"), 5}})));
    EXPECT_EQ(console.breaks, before);
}

TEST(Recovery, ClaudeSendKeysBreak) {
    app();
    Console console;
    mcp::Protocol protocol(&console);
    protocol.settleMs = 30;
    protocol.pollMs = 10;
    const QJsonObject r = call(protocol, QStringLiteral("send_keys"),
                               {{QStringLiteral("session"), 5}, {QStringLiteral("keys"), QJsonArray{QStringLiteral("break")}},
                                {QStringLiteral("wait_seconds"), 0.2}});
    EXPECT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(console.breaks, 1);
    EXPECT_EQ(console.approvals, 1);
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("send_keys"),
                             {{QStringLiteral("session"), 5},
                              {QStringLiteral("keys"), QJsonArray{QStringLiteral("break"), QStringLiteral("enter")}}})));
}

TEST(Recovery, ClaudeProcedures) {
    app();
    Console console;
    mcp::Protocol protocol(&console);
    const QString list = textOf(call(protocol, QStringLiteral("recovery_procedure"), {}));
    EXPECT_TRUE(list.contains(QLatin1String("cisco-router-reset")));
    EXPECT_TRUE(list.contains(QLatin1String("cisco-c1200-recovery")));
    const QString steps = textOf(call(protocol, QStringLiteral("recovery_procedure"), {{QStringLiteral("id"), QStringLiteral("cisco-router-password")}}));
    EXPECT_TRUE(steps.contains(QLatin1String("confreg 0x2142")));
    EXPECT_TRUE(steps.contains(QLatin1String("(the user types it)")));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("recovery_procedure"), {{QStringLiteral("id"), QStringLiteral("x")}})));
}

TEST(Recovery, ReadableOrGarbled) {
    EXPECT_LT(serialtools::readability(QStringLiteral("ab")), 0);
    EXPECT_GT(serialtools::readability(QStringLiteral("Switch> show vlan")), 0.95);
    EXPECT_TRUE(serialtools::looksGarbled(QString::fromUtf8("{>Z\xef\xbf\xbd\xef\xbf\xbdsKg\xef\xbf\xbd[J{\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd")));
    EXPECT_FALSE(serialtools::looksGarbled(QStringLiteral("User Name:")));
    EXPECT_FALSE(serialtools::looksGarbled(QString::fromUtf8("Mot de passe pr\xc3\xa9" "c\xc3\xa9" "dent :")));
}

TEST(Recovery, ConsoleMessages) {
    EXPECT_TRUE(mcp::isLogLine(QStringLiteral("*Nov 30 08:21:30.675: %LINK-3-UPDOWN: Interface GigabitEthernet0/0, changed state to down")));
    EXPECT_TRUE(mcp::isLogLine(QStringLiteral("Jan  1 02:20:58.728: %LINEPROTO-5-UPDOWN: Line protocol on Interface Vlan72")));
    EXPECT_TRUE(mcp::isLogLine(QStringLiteral("29-Nov-2026 18:34:27 %LINK-W-Down:  Vlan 1")));
    EXPECT_TRUE(mcp::isLogLine(QStringLiteral("29-Nov-2026 20:56:04 %2SWTRUNK-I-TRNKPORTPARAM: auto-negotiation of port gi17")));
    EXPECT_TRUE(mcp::isLogLine(QStringLiteral("*Nov 30 08:42:05.675: %SYS-6-CLOCKUPDATE: System clock has been updated")));
    EXPECT_FALSE(mcp::isLogLine(QStringLiteral("% Invalid input detected at '^' marker.")));
    EXPECT_FALSE(mcp::isLogLine(QStringLiteral("Gi0/8       52,62,72")));
    mcp::Format f;
    f.hideLogs = true;
    const QString out = mcp::formatOutput({QStringLiteral("Vlan72  192.168.72.11  up  up"),
                                           QStringLiteral("*Jan  1 02:44:35.458: %LINEPROTO-5-UPDOWN: Line protocol on Interface Gi1/0/9"),
                                           QStringLiteral("NW-SW2#")},
                                          f);
    EXPECT_EQ(out, QStringLiteral("Vlan72  192.168.72.11  up  up\n[1 console log message(s) hidden: logs=true to see them]\nNW-SW2#"));
    // Catalyst 1200 errors stop a batch.
    EXPECT_TRUE(mcp::isErrorLine(QStringLiteral("% Wrong number of parameters or invalid range, size or characters entered")));
    // "key" in plain English is not a secret.
    EXPECT_FALSE(mcp::containsSecret(QStringLiteral("Press Ctrl+Shift+6 key to stop autoboot")));
    EXPECT_FALSE(mcp::containsSecret(QStringLiteral("This may take a few minutes, depending on the key size")));
    EXPECT_TRUE(mcp::containsSecret(QStringLiteral("key 7 0822455D0A16")));
}

TEST(Recovery, ClaudeWaitFor) {
    app();
    Console console;
    mcp::Protocol protocol(&console);
    protocol.pollMs = 10;
    protocol.promptSettleMs = 20;
    QTimer::singleShot(80, [&] {
        console.screen << QStringLiteral("Loading image...");
        ++console.revision;
    });
    QTimer::singleShot(160, [&] {
        console.screen << QStringLiteral("Press RETURN to get started!");
        ++console.revision;
    });
    const QJsonObject r = call(protocol, QStringLiteral("wait_for"),
                               {{QStringLiteral("session"), 5}, {QStringLiteral("until"), QStringLiteral("press return")}});
    EXPECT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QLatin1String("Press RETURN")));
    // Read only may wait (nothing is typed).
    console.access = mcp::Access::ReadOnly;
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("wait_for"),
                             {{QStringLiteral("session"), 5}, {QStringLiteral("until"), QStringLiteral("never")},
                              {QStringLiteral("timeout_seconds"), 0.2}})));
    EXPECT_TRUE(console.sent.isEmpty());
}

TEST(Recovery, ClaudeWaitForUserReallyWaits) {
    app();
    Console console;
    console.screen = {QStringLiteral("NW-SW1#")};
    mcp::Protocol protocol(&console);
    protocol.pollMs = 10;
    protocol.settleMs = 30;
    protocol.userSettleMs = 60;
    QTimer::singleShot(150, [&] {
        console.screen.last() += QStringLiteral("show clock");
        console.screen << QStringLiteral("10:00:00 CET") << QStringLiteral("NW-SW1#");
        ++console.revision;
    });
    const qint64 start = QDateTime::currentMSecsSinceEpoch();
    const QJsonObject r = call(protocol, QStringLiteral("wait_for_user"), {{QStringLiteral("session"), 5}});
    EXPECT_GE(QDateTime::currentMSecsSinceEpoch() - start, 150);  // not at once, as before
    EXPECT_TRUE(textOf(r).contains(QLatin1String("10:00:00"))) << textOf(r).toStdString();
}

TEST(Recovery, ClaudeSerialSpeed) {
    app();
    Console console;
    console.deviceBaud = 115200;
    mcp::Protocol protocol(&console);
    protocol.pollMs = 10;
    protocol.settleMs = 30;
    protocol.baudListenMs = 40;

    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("list_sessions"), {})).contains(QLatin1String("line=\"COM4 9600 8N1\"")));
    const QJsonObject detect = call(protocol, QStringLiteral("serial"),
                                    {{QStringLiteral("session"), 5}, {QStringLiteral("action"), QStringLiteral("detect")}});
    EXPECT_FALSE(isError(detect)) << textOf(detect).toStdString();
    EXPECT_TRUE(textOf(detect).contains(QLatin1String("detected: 115200")));
    EXPECT_EQ(console.baud, 115200);

    const QJsonObject set = call(protocol, QStringLiteral("serial"),
                                 {{QStringLiteral("session"), 5}, {QStringLiteral("action"), QStringLiteral("set")},
                                  {QStringLiteral("baud_rate"), 9600}});
    EXPECT_FALSE(isError(set));
    EXPECT_EQ(console.baud, 9600);
    EXPECT_TRUE(textOf(set).contains(QLatin1String("GARBLED"))) << textOf(set).toStdString();
    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), 5}})).contains(QLatin1String("GARBLED")));

    // Nothing answers: back to the old speed.
    console.deviceBaud = 0;
    const QJsonObject none = call(protocol, QStringLiteral("serial"),
                                  {{QStringLiteral("session"), 5}, {QStringLiteral("action"), QStringLiteral("detect")}});
    EXPECT_TRUE(isError(none));
    EXPECT_EQ(console.baud, 9600);

    console.kind = QStringLiteral("ssh");
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("serial"),
                             {{QStringLiteral("session"), 5}, {QStringLiteral("action"), QStringLiteral("status")}})));
}

TEST(Recovery, Catalyst1200Interrupt) {
    recovery::Interrupt i = recovery::Interrupt::None;
    EXPECT_TRUE(recovery::parseInterrupt(QStringLiteral("ctrl+shift+6"), &i));
    EXPECT_EQ(recovery::interruptBytes(i), QByteArray("\x1e"));
    const recovery::Procedure *p = recovery::findProcedure(QStringLiteral("cisco-c1200-recovery"));
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(p->interrupt, recovery::Interrupt::CtrlCaret);
}
