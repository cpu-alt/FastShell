// Copyright 2026 FastShell contributors. Apache-2.0.
//
// MainWindow: BREAK, boot interruption and the Recovery dialog.
#include "app/MainWindow.h"

#include <QApplication>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QRegularExpression>
#include <QTabWidget>

#include "app/BootRecovery.h"
#include "app/SerialTools.h"
#include "app/RecoveryDialog.h"
#include "app/TabPage.h"
#include "app/TerminalView.h"
#include "net/SerialBackend.h"

namespace {
constexpr char InterrupterName[] = "fs_bootInterrupter";
constexpr int InterruptTimeoutMs = 180 * 1000;

recovery::BootInterrupter *interrupterOf(TerminalView *view) {
    return view ? view->findChild<recovery::BootInterrupter *>(QLatin1String(InterrupterName), Qt::FindDirectChildrenOnly)
                : nullptr;
}
}  // namespace

bool MainWindow::sendBreak(int id) {
    TerminalView *v = claudeView(id);
    const mcp::Access access = v ? claudeAccess(v) : mcp::Access::Hidden;
    if (!v || !v->isRunning() || (access != mcp::Access::Ask && access != mcp::Access::Full)) return false;
    auto *serial = qobject_cast<SerialBackend *>(v->backend());
    if (!serial) return false;
    serial->sendBreak();
    return true;
}

bool MainWindow::isInterruptingBoot(TerminalView *view) const {
    const recovery::BootInterrupter *i = interrupterOf(view);
    return i && i->isRunning();
}

int MainWindow::serialBaud(int id) const {
    TerminalView *v = claudeView(id);
    auto *serial = v && v->isRunning() ? qobject_cast<SerialBackend *>(v->backend()) : nullptr;
    return serial ? serial->options().baudRate : 0;
}

bool MainWindow::setSerialBaud(int id, int baud) {
    TerminalView *v = claudeView(id);
    const mcp::Access access = v ? claudeAccess(v) : mcp::Access::Hidden;
    if (!v || !v->isRunning() || (access != mcp::Access::Ask && access != mcp::Access::Full)) return false;
    auto *serial = qobject_cast<SerialBackend *>(v->backend());
    if (!serial || !serial->setBaudRate(baud)) return false;
    updateStatus();
    return true;
}

void MainWindow::detectSerialSpeed(TerminalView *view) {
    auto *serial = view ? qobject_cast<SerialBackend *>(view->backend()) : nullptr;
    if (!serial || !view->isRunning() || view->findChild<serialtools::BaudDetector *>()) return;
    const QPointer<TerminalView> guard(view);
    const QPointer<SerialBackend> port(serial);
    auto mark = std::make_shared<std::pair<std::int64_t, qsizetype>>(0, 0);
    const int before = serial->options().baudRate;
    QList<int> candidates = serialtools::commonBaudRates();
    candidates.removeAll(before);
    candidates.prepend(before);
    auto *detector = new serialtools::BaudDetector(
        [port](int baud) { return port && port->setBaudRate(baud); },
        [guard](const QByteArray &data) {
            if (!guard || !guard->isRunning()) return false;
            guard->writeInput(data);
            return true;
        },
        [guard, mark] {
            if (!guard) return;
            const TerminalView::TextSnapshot t = guard->textSnapshot(-1, 1);
            *mark = {t.cursorLine, t.lines.isEmpty() ? 0 : t.lines.last().size()};
        },
        [guard, mark]() -> QString {
            if (!guard) return {};
            const TerminalView::TextSnapshot t = guard->textSnapshot(mark->first, 200);
            QStringList lines = t.lines;
            if (!lines.isEmpty() && t.first == mark->first) lines.first() = lines.first().mid(mark->second);
            return lines.join(QLatin1Char('\n'));
        },
        candidates, view);
    m_statusMessage->setText(tr("Detecting the serial speed of %1...").arg(serial->options().port));
    connect(detector, &serialtools::BaudDetector::finished, this, [this, detector, port, before](int baud, const QString &report) {
        detector->deleteLater();
        if (baud <= 0) {
            if (port) port->setBaudRate(before);
            m_statusMessage->setText(tr("No speed gave a clear answer (%1): check the cable and that the device is on.").arg(report));
        } else {
            m_statusMessage->setText(tr("Serial speed: %1 (%2).").arg(baud).arg(report));
        }
        updateStatus();
    });
    detector->start();
}

void MainWindow::addRecoveryMenu(QMenu *menu, TerminalView *view) {
    if (auto *serial = qobject_cast<SerialBackend *>(view->backend())) {
        QMenu *speed = menu->addMenu(tr("Serial speed (%1)").arg(serial->options().baudRate));
        for (int baud : {9600, 19200, 38400, 57600, 115200}) {
            QAction *a = speed->addAction(QString::number(baud), this, [this, serial, baud] {
                serial->setBaudRate(baud);
                updateStatus();
            });
            a->setCheckable(true);
            a->setChecked(serial->options().baudRate == baud);
        }
        speed->addSeparator();
        QAction *detect = speed->addAction(tr("Detect the speed"), this, [this, view] { detectSerialSpeed(view); });
        detect->setEnabled(view->isRunning());
        detect->setToolTip(tr("Tries 9600, 115200... with Enter at each, keeps the one that answers in clear text"));
    }
    QMenu *sub = menu->addMenu(tr("Recovery"));
    if (auto *serial = qobject_cast<SerialBackend *>(view->backend())) {
        QAction *once = sub->addAction(tr("Send BREAK\tCtrl+Pause"), serial, [serial] { serial->sendBreak(); });
        once->setEnabled(view->isRunning());
        QAction *burst = sub->addAction(isInterruptingBoot(view) ? tr("Stop interrupting the boot")
                                                                 : tr("Interrupt the boot (BREAK until the boot prompt)"),
                                        this, [this, view] { toggleBootInterrupt(view, int(recovery::Interrupt::Break), QString()); });
        burst->setEnabled(view->isRunning());
        burst->setToolTip(tr("Sends a BREAK every 0.5 s for up to 3 minutes: click, then power-cycle the device"));
    }
    sub->addAction(tr("Password recovery / factory reset..."), this, [this, view] { showRecovery(view); });
    menu->addSeparator();
}

void MainWindow::toggleBootInterrupt(TerminalView *view, int methodValue, const QString &until) {
    if (!view) return;
    auto dialogs = [this, view](bool on, const QString &message) {
        for (RecoveryDialog *d : findChildren<RecoveryDialog *>()) {
            if (d->view() == view) d->setInterrupting(on, message);
        }
    };
    if (recovery::BootInterrupter *running = interrupterOf(view); running && running->isRunning()) {
        running->stop();  // finished() updates the status
        return;
    }
    const auto method = recovery::Interrupt(methodValue);
    auto *serial = qobject_cast<SerialBackend *>(view->backend());
    if (!view->isRunning() || (method == recovery::Interrupt::Break && !serial)) return;

    const QPointer<TerminalView> guard(view);
    const QByteArray bytes = recovery::interruptBytes(method);
    auto fire = [guard, method, bytes]() -> bool {
        if (!guard || !guard->isRunning()) return false;
        if (method == recovery::Interrupt::Break) {
            auto *s = qobject_cast<SerialBackend *>(guard->backend());
            if (!s) return false;
            s->sendBreak();
        } else if (!bytes.isEmpty()) {
            guard->writeInput(bytes);
        }
        return true;
    };
    auto tail = [guard]() -> QStringList { return guard ? guard->textSnapshot(-1, 6).lines : QStringList(); };
    const QRegularExpression pattern =
        until.isEmpty() ? recovery::bootPromptPattern() : QRegularExpression(until, QRegularExpression::CaseInsensitiveOption);
    auto *interrupter = new recovery::BootInterrupter(fire, tail, pattern, InterruptTimeoutMs, view);
    interrupter->setObjectName(QLatin1String(InterrupterName));

    const QString what = method == recovery::Interrupt::None ? tr("Waiting for the boot prompt")
                         : method == recovery::Interrupt::Break
                             ? tr("Sending BREAK")
                             : tr("Sending %1").arg(recovery::interruptName(method));
    const QString message = method == recovery::Interrupt::None
                                ? tr("%1: power the device on while holding its Mode button.").arg(what)
                                : tr("%1 every 0.5 s: power-cycle the device now (Recovery > Stop to cancel).").arg(what);
    connect(interrupter, &recovery::BootInterrupter::finished, this,
            [this, interrupter, guard, dialogs](bool matched, double seconds) {
                interrupter->deleteLater();
                const QString text = matched ? tr("Boot prompt reached after %1 s.").arg(seconds, 0, 'f', 1)
                                             : tr("Boot interruption stopped after %1 s, no boot prompt seen.").arg(seconds, 0, 'f', 1);
                m_statusMessage->setText(text);
                dialogs(false, text);
                if (matched && guard) {
                    if (TabPage *page = pageOf(guard)) m_tabs->setCurrentWidget(page);
                    guard->setFocus();
                    QApplication::alert(this);
                }
            });
    m_statusMessage->setText(message);
    dialogs(true, message);
    interrupter->start();
}

void MainWindow::showRecovery(TerminalView *view) {
    if (!view) return;
    for (RecoveryDialog *d : findChildren<RecoveryDialog *>()) {
        if (d->view() == view) {
            d->raise();
            d->activateWindow();
            return;
        }
    }
    auto *dialog = new RecoveryDialog(view, this);
    const QPointer<TerminalView> guard(view);
    connect(dialog, &RecoveryDialog::interruptRequested, this, [this, guard](int method, const QString &until) {
        if (guard) toggleBootInterrupt(guard, method, until);
    });
    if (isInterruptingBoot(view)) dialog->setInterrupting(true);
    dialog->show();
}
