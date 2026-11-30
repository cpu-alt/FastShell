// Copyright 2026 FastShell contributors. Apache-2.0.
#include "app/RecoveryDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

#include "app/BootRecovery.h"
#include "app/TerminalView.h"
#include "net/SerialBackend.h"

namespace {
constexpr int CommandSpacingMs = 700;  // boot loaders are slow to echo

QString methodText(recovery::Interrupt method) {
    switch (method) {
    case recovery::Interrupt::Break: return QObject::tr("BREAK");
    case recovery::Interrupt::Escape: return QObject::tr("Esc");
    case recovery::Interrupt::CtrlCaret: return QObject::tr("Ctrl+Shift+6");
    case recovery::Interrupt::ModeButton: return QObject::tr("the Mode button");
    default: return recovery::interruptName(method);
    }
}
}  // namespace

RecoveryDialog::RecoveryDialog(TerminalView *view, QWidget *parent) : QDialog(parent), m_view(view) {
    setWindowTitle(tr("Recovery - password and factory reset"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(760, 520);

    auto *layout = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Device:"), this));
    m_procedure = new QComboBox(this);
    for (const recovery::Procedure &p : recovery::procedures()) m_procedure->addItem(p.name, p.id);
    top->addWidget(m_procedure, 1);
    layout->addLayout(top);

    m_summary = new QLabel(this);
    m_summary->setWordWrap(true);
    m_summary->setTextFormat(Qt::PlainText);
    layout->addWidget(m_summary);

    auto *split = new QSplitter(Qt::Horizontal, this);
    m_steps = new QListWidget(split);
    m_steps->setWordWrap(true);
    m_steps->setTextElideMode(Qt::ElideNone);
    auto *right = new QWidget(split);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    m_stepText = new QLabel(right);
    m_stepText->setWordWrap(true);
    m_stepText->setTextFormat(Qt::PlainText);
    m_stepText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_stepText->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_commands = new QPlainTextEdit(right);
    m_commands->setReadOnly(true);
    m_commands->setFont(view ? view->terminalFont() : font());
    rightLayout->addWidget(m_stepText);
    rightLayout->addWidget(new QLabel(tr("Commands (Enter after each one; <...> is typed by you):"), right));
    rightLayout->addWidget(m_commands, 1);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    layout->addWidget(split, 1);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    layout->addWidget(m_status);

    auto *buttons = new QHBoxLayout;
    m_interrupt = new QPushButton(this);
    m_send = new QPushButton(tr("Send this step"), this);
    m_send->setToolTip(tr("Types the commands of the selected step in the console, one by one"));
    auto *copy = new QPushButton(tr("Copy the procedure"), this);
    auto *close = new QPushButton(tr("Close"), this);
    buttons->addWidget(m_interrupt);
    buttons->addWidget(m_send);
    buttons->addStretch(1);
    buttons->addWidget(copy);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(m_procedure, &QComboBox::currentIndexChanged, this, &RecoveryDialog::showProcedure);
    connect(m_steps, &QListWidget::currentRowChanged, this, &RecoveryDialog::showStep);
    connect(m_send, &QPushButton::clicked, this, &RecoveryDialog::sendStep);
    connect(copy, &QPushButton::clicked, this, &RecoveryDialog::copyAll);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_interrupt, &QPushButton::clicked, this, [this] {
        const recovery::Procedure *p = recovery::findProcedure(m_procedure->currentData().toString());
        if (!p) return;
        // Mode button: the program only waits for the prompt.
        const auto method = p->interrupt == recovery::Interrupt::ModeButton ? recovery::Interrupt::None : p->interrupt;
        Q_EMIT interruptRequested(int(method), p->untilPattern);
    });
    if (view) {
        connect(view, &QObject::destroyed, this, [this] {
            m_status->setText(tr("The console was closed."));
            m_send->setEnabled(false);
            m_interrupt->setEnabled(false);
        });
    }
    showProcedure();
}

void RecoveryDialog::setInterrupting(bool on, const QString &message) {
    m_interrupting = on;
    if (!message.isEmpty()) m_status->setText(message);
    showProcedure();  // button text
}

void RecoveryDialog::showProcedure() {
    const recovery::Procedure *p = recovery::findProcedure(m_procedure->currentData().toString());
    if (!p) return;
    m_summary->setText(tr("Models: %1\n%2").arg(p->models, p->summary));
    const int row = m_steps->currentRow();
    const QString shownId = m_steps->property("procedure").toString();
    if (shownId != p->id) {
        m_steps->clear();
        int n = 1;
        for (const recovery::Step &s : p->steps) {
            QString title = s.text.left(s.text.indexOf(QLatin1String(". ")));  // first sentence
            if (title.size() > 90) title = title.left(87) + QStringLiteral("...");
            auto *item = new QListWidgetItem(QStringLiteral("%1. %2").arg(n++).arg(title), m_steps);
            if (s.disruptive) item->setForeground(QColor(0xD9, 0x77, 0x57));
        }
        m_steps->setProperty("procedure", p->id);
        m_steps->setCurrentRow(0);
        m_sending = false;
        m_sendStep = -1;
    } else if (row >= 0) {
        m_steps->setCurrentRow(row);
    }

    const bool serial = m_view && qobject_cast<SerialBackend *>(m_view->backend());
    const bool running = m_view && m_view->isRunning();
    if (m_interrupting) {
        m_interrupt->setText(tr("Stop interrupting"));
        m_interrupt->setEnabled(true);
    } else if (p->interrupt == recovery::Interrupt::None) {
        m_interrupt->setText(tr("Interrupt the boot"));
        m_interrupt->setEnabled(false);
        m_interrupt->setToolTip(tr("This procedure runs from the command line"));
    } else if (p->interrupt == recovery::Interrupt::ModeButton) {
        m_interrupt->setText(tr("Wait for the boot prompt"));
        m_interrupt->setEnabled(running);
        m_interrupt->setToolTip(tr("Hold the Mode button while powering on; FastShell tells you when the prompt shows"));
    } else {
        m_interrupt->setText(tr("Interrupt the boot (%1)").arg(methodText(p->interrupt)));
        const bool possible = running && (p->interrupt != recovery::Interrupt::Break || serial);
        m_interrupt->setEnabled(possible);
        m_interrupt->setToolTip(possible ? tr("Sends %1 every 0.5 s until the boot loader prompt: power-cycle the device after clicking")
                                               .arg(methodText(p->interrupt))
                                         : tr("Needs an open serial console"));
    }
    m_send->setEnabled(running && !m_interrupting);
}

void RecoveryDialog::showStep() {
    const recovery::Procedure *p = recovery::findProcedure(m_procedure->currentData().toString());
    const int row = m_steps->currentRow();
    if (!p || row < 0 || row >= p->steps.size()) {
        m_stepText->clear();
        m_commands->clear();
        return;
    }
    const recovery::Step &s = p->steps.at(row);
    m_stepText->setText(s.disruptive ? tr("%1\n\nThis step erases or restarts something.").arg(s.text) : s.text);
    QStringList lines;
    for (const QString &c : s.commands) lines << (c.isEmpty() ? tr("<Enter>") : c);
    m_commands->setPlainText(lines.isEmpty() ? tr("(nothing to type)") : lines.join(QLatin1Char('\n')));
    m_send->setText(m_sending && m_sendStep == row ? tr("Continue this step") : tr("Send this step"));
}

void RecoveryDialog::sendStep() {
    const recovery::Procedure *p = recovery::findProcedure(m_procedure->currentData().toString());
    const int row = m_steps->currentRow();
    if (!p || row < 0 || row >= p->steps.size() || !m_view || !m_view->isRunning()) return;
    const recovery::Step &s = p->steps.at(row);
    if (s.commands.isEmpty()) {
        m_status->setText(tr("Nothing to type in this step: follow the text, then select the next step."));
        return;
    }
    if (!(m_sending && m_sendStep == row)) {  // a new step (not a continuation after a typed password)
        if (s.disruptive &&
            QMessageBox::question(this, windowTitle(), tr("This step erases or restarts something on the device:\n\n%1\n\nSend it?")
                                                           .arg(s.commands.join(QLatin1Char('\n')))) != QMessageBox::Yes) {
            return;
        }
        m_sendStep = row;
        m_sendIndex = 0;
    }
    m_sending = true;
    m_send->setEnabled(false);
    sendNext();
}

void RecoveryDialog::sendNext() {
    const recovery::Procedure *p = recovery::findProcedure(m_procedure->currentData().toString());
    if (!p || m_sendStep < 0 || m_sendStep >= p->steps.size() || !m_view || !m_view->isRunning()) {
        m_sending = false;
        showProcedure();
        return;
    }
    const QStringList &commands = p->steps.at(m_sendStep).commands;
    if (m_sendIndex >= commands.size()) {
        m_sending = false;
        m_status->setText(tr("Step %1 sent. Check the console, then go on with the next step.").arg(m_sendStep + 1));
        if (m_steps->currentRow() == m_sendStep && m_sendStep + 1 < m_steps->count()) m_steps->setCurrentRow(m_sendStep + 1);
        showProcedure();
        return;
    }
    const QString command = commands.at(m_sendIndex);
    if (recovery::needsUser(command)) {
        // Passwords: the user types them, then clicks "Continue this step".
        ++m_sendIndex;
        m_status->setText(tr("Your turn: type in the console \"%1\" with your own values, press Enter, then click "
                             "\"Continue this step\".").arg(command));
        m_send->setEnabled(true);
        showStep();
        m_view->setFocus();
        return;
    }
    m_view->writeInput(command.toUtf8() + '\r');
    ++m_sendIndex;
    QTimer::singleShot(CommandSpacingMs, this, &RecoveryDialog::sendNext);
}

void RecoveryDialog::copyAll() {
    if (const recovery::Procedure *p = recovery::findProcedure(m_procedure->currentData().toString())) {
        QApplication::clipboard()->setText(recovery::describe(*p));
        m_status->setText(tr("Procedure copied."));
    }
}
