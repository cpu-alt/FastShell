// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Boot interruption and recovery procedures (password recovery, factory
// reset) for network devices on a console.
//
// No GUI here, so it is tested: the procedures are data, and BootInterrupter
// only needs two callbacks (fire one BREAK or key, read the last lines of the
// terminal). The tab menu, the Recovery dialog and the Claude tool
// boot_interrupt all use it.
#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>

namespace recovery {

// How the boot is interrupted.
enum class Interrupt {
    None,        // nothing to interrupt (the procedure runs from the CLI)
    Break,       // serial BREAK (Cisco routers: ROMMON)
    Escape,      // Esc key (CBS 250/350: Startup Menu)
    CtrlCaret,   // Ctrl+Shift+6 = Ctrl+^ (Catalyst 1200/1300: "Press Ctrl+Shift+6 key")
    Enter,       // Enter key
    CtrlB,       // Ctrl+B
    CtrlC,       // Ctrl+C
    Space,       // Space bar
    ModeButton,  // a button on the device: only the user can do it
};
QString interruptName(Interrupt interrupt);  // "break", "esc", "mode-button"...
// "break", "esc", "escape", "ctrl+^" ("ctrl+shift+6"), "enter", "ctrl+b", "ctrl+c", "space", and "wait"
// (= None: send nothing, only wait for the prompt, e.g. while the user holds
// the Mode button). False if unknown.
bool parseInterrupt(const QString &name, Interrupt *out);
// Bytes for the key methods; empty for Break / None / ModeButton.
QByteArray interruptBytes(Interrupt interrupt);

// Boot loader prompts: "rommon 1 >", "switch:", "loader>", "Startup Menu"...
const QRegularExpression &bootPromptPattern();
// One of the last lines (at most 6) matches the pattern.
bool reachedBootPrompt(const QStringList &lines, const QRegularExpression &pattern);

struct Step {
    QString text;          // what to do and what the device shows
    QStringList commands;  // sent one by one, each + Enter; "" = Enter alone
    bool disruptive = false;
};

struct Procedure {
    QString id;
    QString name;
    QString models;
    QString summary;
    Interrupt interrupt = Interrupt::None;
    QString untilPattern;  // empty = bootPromptPattern()
    QList<Step> steps;
};

const QList<Procedure> &procedures();
const Procedure *findProcedure(const QString &id);
// Whole procedure as text (for Claude and "Copy").
QString describe(const Procedure &procedure);
// A command the user must type (a password or another placeholder: "<NEW_SECRET>").
bool needsUser(const QString &command);

// Fires a BREAK (or a key) every intervalMs until a boot prompt shows in the
// terminal, or until the timeout. finished(matched, seconds) is emitted once.
class BootInterrupter : public QObject {
    Q_OBJECT

public:
    using Fire = std::function<bool()>;          // false: the session is gone
    using Tail = std::function<QStringList()>;   // last lines of the terminal

    BootInterrupter(Fire fire, Tail tail, QRegularExpression until, int timeoutMs, QObject *parent = nullptr);

    int intervalMs = 500;
    void start();
    void stop();  // emits finished(false, ...)
    bool isRunning() const { return m_timer.isActive(); }
    int fired() const { return m_fired; }

Q_SIGNALS:
    void finished(bool matched, double seconds);

private:
    void tick();
    void finish(bool matched);

    Fire m_fire;
    Tail m_tail;
    QRegularExpression m_until;
    int m_timeoutMs;
    int m_fired = 0;
    qint64 m_started = 0;
    bool m_done = false;
    QTimer m_timer;
};

}  // namespace recovery
