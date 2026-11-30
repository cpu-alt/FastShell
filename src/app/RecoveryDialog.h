// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Session -> Recovery: password recovery and factory reset procedures for the
// console of one pane. Picks a procedure, shows its steps, interrupts the
// boot (BREAK / key burst until the boot loader prompt) and sends the
// commands of a step one by one. Commands with a <placeholder> (passwords)
// are never sent: the user types them.
#pragma once

#include <QDialog>
#include <QPointer>

class QComboBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class TerminalView;

class RecoveryDialog : public QDialog {
    Q_OBJECT

public:
    RecoveryDialog(TerminalView *view, QWidget *parent = nullptr);
    TerminalView *view() const { return m_view; }
    // The boot interruption of this pane started or stopped (MainWindow).
    void setInterrupting(bool on, const QString &message = {});

Q_SIGNALS:
    // method: recovery::Interrupt; asks MainWindow to start (or stop) it.
    void interruptRequested(int method, const QString &until);

private:
    void showProcedure();
    void showStep();
    void sendStep();
    void sendNext();
    void copyAll();

    QPointer<TerminalView> m_view;
    QComboBox *m_procedure;
    QLabel *m_summary;
    QListWidget *m_steps;
    QLabel *m_stepText;
    QPlainTextEdit *m_commands;
    QPushButton *m_interrupt;
    QPushButton *m_send;
    QLabel *m_status;
    bool m_interrupting = false;
    // Commands being sent: step index, next command.
    int m_sendStep = -1;
    int m_sendIndex = 0;
    bool m_sending = false;
};
