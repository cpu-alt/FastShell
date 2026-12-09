// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Password vault: logs in the current pane with a saved account, when the
// user clicks it or when Claude asks. Claude never sees a password: with the
// account the user allowed for a pane FastShell types it at once, otherwise
// the user picks the account in a small window (and may remember the choice).
#include "app/MainWindow.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>

#include "app/Fun.h"
#include "app/McpProtocol.h"
#include "app/SessionStore.h"
#include "app/Style.h"
#include "app/TabPage.h"
#include "app/TerminalView.h"
#include "app/Vault.h"
#include "app/VaultPanel.h"

namespace {

constexpr int PasswordWaitMs = 15000;  // after the user name, for the password prompt
constexpr int PollMs = 100;
constexpr int MessageMs = 5000;
constexpr int MinMaskedLength = 4;  // shorter passwords would mask ordinary text

QStringList lastLines(const TerminalView *view, int count) {
    return view->textSnapshot(-1, count).lines;
}

void wipe(QByteArray &bytes) {
    bytes.fill('\0');
    bytes.clear();
}

void wipe(QString &text) {
    text.fill(QChar(0));
    text.clear();
}

// What to type at a password prompt (the prompt last in tail): the enable
// password after "enable" / "su" when one is saved, else the login password.
// Empty with error set when the prompt asks for another user.
QByteArray passwordAnswer(const vault::Entry &entry, const QStringList &tail, QString *error) {
    const QString asked = tail.isEmpty() ? QString() : vault::promptUser(tail.last());
    if (!asked.isEmpty() && !entry.user.isEmpty() && asked.compare(entry.user, Qt::CaseInsensitive) != 0) {
        *error = QObject::tr("The device asks for the password of \"%1\", not of \"%2\" (vault account \"%3\").")
                     .arg(asked, entry.user, entry.name);
        return {};
    }
    QString secret = vault::wantsEnable(tail) ? entry.enablePassword() : QString();
    if (secret.isEmpty()) secret = entry.password();
    QByteArray input = vault::answer(vault::Prompt::Password, entry.user, secret);
    wipe(secret);
    return input;
}

// Up / Down / Page keys typed in a search field move the selection of a list.
class ArrowsToList : public QObject {
public:
    ArrowsToList(QListWidget *list, QObject *parent) : QObject(parent), m_list(list) {}

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent *>(event)->key();
            if (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp || key == Qt::Key_PageDown) {
                QApplication::sendEvent(m_list, event);
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QListWidget *m_list;
};

}  // namespace

void MainWindow::createVault() {
    m_vault = new vault::Store(this);
    m_vault->load();
    m_vaultPanel = new VaultPanel(m_vault, m_store, this);
    connect(m_vaultPanel, &VaultPanel::loginRequested, this, qOverload<const QString &>(&MainWindow::vaultLogin));
    connect(m_store, &SessionStore::folderRenamed, m_vault, &vault::Store::renameFolder);
}

const vault::Entry *MainWindow::vaultEntryFor(TerminalView *view, bool claudeOnly) const {
    if (!view || !m_vault || !m_sessions.contains(view)) return nullptr;
    const SessionInfo &s = m_sessions[view];
    return m_vault->forSession(s.id, s.folder, claudeOnly);
}

void MainWindow::vaultLogin(const QString &id) {
    TerminalView *view = current();
    const vault::Entry *entry = m_vault->find(id);
    if (!entry) return;
    const QString error = typeVaultLogin(view, id);
    statusBar()->showMessage(error.isEmpty() ? tr("Typed the vault account \"%1\"").arg(entry->name) : error, MessageMs);
    if (view) view->setFocus();
}

void MainWindow::vaultLoginCurrent() {
    TerminalView *view = current();
    if (const vault::Entry *entry = vaultEntryFor(view, false)) {
        const QString error = typeVaultLogin(view, entry->id);
        statusBar()->showMessage(error.isEmpty() ? tr("Typed the vault account \"%1\"").arg(entry->name) : error, MessageMs);
        return;
    }
    if (auto *dock = findChild<QDockWidget *>(QStringLiteral("vaultDock"))) {
        dock->show();
        dock->raise();
    }
    statusBar()->showMessage(tr("No vault account is linked to this session: click one in the Vault panel "
                                "(right-click > Edit to link it)"),
                             MessageMs);
}

QString MainWindow::typeVaultLogin(TerminalView *view, const QString &entryId) {
    const vault::Entry *entry = m_vault->find(entryId);
    if (!entry) return tr("This vault account no longer exists.");
    if (!view || !view->isRunning()) return tr("Open a terminal first");
    const QStringList tail = lastLines(view, 4);
    const vault::Prompt prompt = vault::promptKind(tail.isEmpty() ? QString() : tail.last());
    if (prompt == vault::Prompt::None) return tr("No login or password prompt in this terminal");
    QString error;
    QByteArray input = prompt == vault::Prompt::Password ? passwordAnswer(*entry, tail, &error)
                                                         : vault::answer(prompt, entry->user, QString());
    if (!error.isEmpty()) return error;
    if (input.isEmpty()) return tr("\"%1\" has no user name").arg(entry->name);
    view->writeInput(input);
    m_vaultLast[view] = entryId;
    wipe(input);
    if (prompt == vault::Prompt::Password) {
        m_vaultTyped[view].insert(entryId);
        fun::unlock(view, entry->name);
    }
    if (prompt != vault::Prompt::User) return {};

    // Then answer the password prompt when it shows up.
    auto *timer = new QTimer(view);
    timer->setInterval(PollMs);
    auto waited = std::make_shared<int>(0);
    QPointer<vault::Store> store(m_vault);
    connect(timer, &QTimer::timeout, view, [this, view, timer, waited, store, entryId] {
        *waited += PollMs;
        const vault::Entry *e = store ? store->find(entryId) : nullptr;
        const QStringList now = lastLines(view, 4);
        const bool asked = !now.isEmpty() && vault::promptKind(now.last()) == vault::Prompt::Password;
        if (e && asked) {
            QString error;
            QByteArray password = passwordAnswer(*e, now, &error);
            if (!password.isEmpty()) {
                view->writeInput(password);
                wipe(password);
                m_vaultTyped[view].insert(entryId);
                fun::unlock(view, e->name);
            } else if (!error.isEmpty()) {
                statusBar()->showMessage(error, MessageMs);
            }
        }
        if (!e || asked || *waited >= PasswordWaitMs || !view->isRunning()) {
            timer->stop();
            timer->deleteLater();
        }
    });
    timer->start();
    return {};
}

QStringList MainWindow::maskVaultPasswords(const TerminalView *view, QStringList lines) const {
    const auto typed = m_vaultTyped.constFind(view);
    if (typed == m_vaultTyped.cend() || !m_vault) return lines;
    for (const QString &entryId : *typed) {
        const vault::Entry *entry = m_vault->find(entryId);
        if (!entry) continue;
        for (QString secret : {entry->password(), entry->enablePassword()}) {
            if (secret.size() >= MinMaskedLength) {
                for (QString &line : lines) line.replace(secret, QStringLiteral("********"));
            }
            wipe(secret);
        }
    }
    return lines;
}

void MainWindow::vaultLogin(int id, const QString &account, std::function<void(const QString &, bool)> done) {
    TerminalView *view = claudeView(id);
    if (!view || !view->isRunning()) {
        done(QStringLiteral("This session is disconnected."), true);
        return;
    }
    // The account the user allowed for this pane: typed at once.
    const vault::Entry *entry = vaultEntryFor(view, true);
    if (entry && (account.isEmpty() || account.compare(entry->name, Qt::CaseInsensitive) == 0)) {
        const QString name = entry->name;
        const QString error = typeVaultLogin(view, entry->id);
        if (!error.isEmpty()) {
            done(error, true);
            return;
        }
        m_statusMessage->setText(tr("Claude logged in \"%1\" with the vault account \"%2\"")
                                     .arg(m_sessions.value(view).name, name));
        done(QStringLiteral("FastShell typed the vault account \"%1\".").arg(name), false);
        return;
    }
    askVaultAccount(view, account, std::move(done));
}

void MainWindow::askVaultAccount(TerminalView *view, const QString &suggested, std::function<void(const QString &, bool)> done) {
    if (!m_vault || m_vault->entries().isEmpty()) {
        attention(claudeId(view), tr("log in to this device (the vault is empty)"));
        done(QStringLiteral("The vault has no account. Call wait_for_user so that the user types it (they can save it "
                            "in FastShell's Vault, with \"Claude may log in\", for next time)."),
             true);
        return;
    }
    const SessionInfo session = m_sessions.value(view);
    const QString device = vaultDevice(view);
    const QStringList tail = lastLines(view, 1);
    const QString prompt = tail.isEmpty() ? QString() : tail.last().trimmed().left(80);

    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Claude wants to log in"));
    auto *layout = new QVBoxLayout(dialog);
    auto *intro = new QLabel(tr("Claude asks FastShell to answer \"%1\" in \"%2\". Choose the vault account to type: "
                                "FastShell types it, Claude never sees the password.")
                                 .arg(prompt.toHtmlEscaped(), (session.name.isEmpty() ? view->title() : session.name).toHtmlEscaped()),
                             dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    // Many accounts: a search field above the list (name, user, folder, device,
    // address, system), the best match selected.
    auto *search = new QLineEdit(dialog);
    search->setPlaceholderText(tr("Search: name, user, folder, device, address, system..."));
    search->setClearButtonEnabled(true);
    layout->addWidget(search);
    auto *accounts = new QListWidget(dialog);
    accounts->setMinimumHeight(160);
    layout->addWidget(accounts, 1);

    // The account linked to this session first, then the one Claude named, then the others.
    QList<const vault::Entry *> order;
    if (const vault::Entry *linked = vaultEntryFor(view, false)) order << linked;
    if (const vault::Entry *named = vaultEntryNamed(suggested); named && !order.contains(named)) order << named;
    for (const vault::Entry &e : m_vault->entries()) {
        if (!order.contains(&e)) order << &e;
    }
    QList<vault::Entry> entries;
    for (const vault::Entry *e : order) entries << *e;
    const QList<vault::Device> devices = vaultDevices();
    const QIcon key = style::icon(style::Glyph::Vault);
    auto fill = [accounts, entries, devices, device, key](const QString &query) {
        const QString selected = accounts->currentItem() ? accounts->currentItem()->data(Qt::UserRole).toString() : QString();
        accounts->clear();
        for (int i : vault::find(query, entries, devices)) {
            const vault::Entry &e = entries.at(i);
            QString label = e.user.isEmpty() ? e.name : QStringLiteral("%1  (%2)").arg(e.name, e.user);
            const QString refused = e.refused.value(device);
            if (!refused.isEmpty()) label += QStringLiteral("  ") + tr("[refused here on %1]").arg(vault::shortDate(refused));
            auto *item = new QListWidgetItem(key, label, accounts);
            item->setData(Qt::UserRole, e.id);
            if (!refused.isEmpty()) item->setForeground(style::current().muted);
            if (e.id == selected) accounts->setCurrentItem(item);
        }
        if (!accounts->currentItem() && accounts->count() > 0) accounts->setCurrentRow(0);
    };
    fill(QString());
    connect(search, &QLineEdit::textChanged, accounts, [fill, accounts](const QString &text) {
        accounts->setCurrentItem(nullptr);
        fill(text);
    });

    auto *form = new QFormLayout;
    auto *remember = new QComboBox(dialog);
    remember->addItem(tr("Only this time"), QString());
    if (!session.id.isEmpty()) {
        remember->addItem(tr("Always for \"%1\"").arg(session.name), QStringLiteral("session:") + session.id);
    }
    if (!session.folder.isEmpty()) {
        remember->addItem(tr("Always for the folder \"%1\"").arg(session.folder), QStringLiteral("folder:") + session.folder);
    }
    remember->setCurrentIndex(remember->count() > 1 ? 1 : 0);
    remember->setToolTip(tr("Links the account to this session or folder and lets Claude use it there: next time, "
                            "Claude's connect logs in without asking."));
    form->addRow(tr("Remember:"), remember);
    layout->addLayout(form);

    auto *buttons = new QDialogButtonBox(dialog);
    QPushButton *login = buttons->addButton(tr("Log in"), QDialogButtonBox::AcceptRole);
    buttons->addButton(tr("I'll type it myself"), QDialogButtonBox::RejectRole);
    login->setDefault(true);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(accounts, &QListWidget::itemDoubleClicked, dialog, &QDialog::accept);
    connect(accounts, &QListWidget::currentItemChanged, login, [login](QListWidgetItem *current) { login->setEnabled(current); });
    // Up / Down in the search field move in the list.
    search->installEventFilter(new ArrowsToList(accounts, search));
    login->setEnabled(accounts->currentItem());

    QPointer<TerminalView> guard(view);
    connect(dialog, &QDialog::finished, this, [this, guard, accounts, remember, device, done](int result) {
        const QString entryId = accounts->currentItem() ? accounts->currentItem()->data(Qt::UserRole).toString() : QString();
        if (result != QDialog::Accepted || entryId.isEmpty()) {
            if (guard) guard->setFocus();
            done(QStringLiteral("The user prefers to type it: call wait_for_user."), true);
            return;
        }
        if (!guard || !guard->isRunning()) {
            done(QStringLiteral("This session is disconnected."), true);
            return;
        }
        const QString scope = remember->currentData().toString();
        if (const vault::Entry *found = m_vault->find(entryId); found && !scope.isEmpty()) {
            vault::Entry changed = *found;
            changed.claude = true;
            if (scope.startsWith(QLatin1String("session:")) && !changed.sessions.contains(scope.mid(8))) changed.sessions << scope.mid(8);
            if (scope.startsWith(QLatin1String("folder:")) && !changed.folders.contains(scope.mid(7))) changed.folders << scope.mid(7);
            m_vault->upsert(std::move(changed));
        }
        // The user chose it: a refusal remembered for this device is theirs to retry.
        m_vault->clearRefused(entryId, device);
        const vault::Entry *entry = m_vault->find(entryId);
        const QString name = entry ? entry->name : QString();
        const QString error = typeVaultLogin(guard, entryId);
        if (!error.isEmpty()) {
            done(error, true);
            return;
        }
        guard->setFocus();
        done(QStringLiteral("FastShell typed the vault account \"%1\" chosen by the user%2.")
                 .arg(name, scope.isEmpty() ? QString() : QStringLiteral(" (remembered for next time)")),
             false);
    });
    if (TabPage *page = pageOf(view)) m_tabs->setCurrentWidget(page);
    dialog->setMinimumWidth(480);
    dialog->open();
    search->setFocus();
    dialog->raise();
    dialog->activateWindow();
    QApplication::alert(this);
}

// --- refused logins, accounts for Claude ---------------------------------------

QString MainWindow::vaultDevice(const TerminalView *view) const {
    const auto it = m_sessions.constFind(const_cast<TerminalView *>(view));
    if (it == m_sessions.cend()) return {};
    const SessionInfo &s = *it;
    const QString target = s.type == SessionInfo::Type::Serial ? s.serialPort : s.host;
    return mcp::deviceKey(target, s.id.isEmpty() ? QString() : s.name, claudeId(const_cast<TerminalView *>(view)));
}

QList<vault::Device> MainWindow::vaultDevices() const {
    QList<vault::Device> out;
    for (const SessionInfo &s : m_store->sessions()) {
        out.append({s.id, s.name, s.folder, s.type == SessionInfo::Type::Serial ? s.serialPort : s.host, s.os});
    }
    return out;
}

const vault::Entry *MainWindow::vaultEntryNamed(const QString &name) const {
    if (!m_vault || name.isEmpty()) return nullptr;
    for (const vault::Entry &e : m_vault->entries()) {
        if (e.name.compare(name, Qt::CaseInsensitive) == 0) return &e;
    }
    return nullptr;
}

void MainWindow::loginRefused(int id, const QString &account) {
    TerminalView *view = claudeView(id);
    if (!view || !m_vault) return;
    const vault::Entry *entry = account.isEmpty() ? m_vault->find(m_vaultLast.value(view)) : vaultEntryNamed(account);
    if (!entry) return;
    const QString name = entry->name;
    m_vault->markRefused(entry->id, vaultDevice(view), QDateTime::currentDateTime());
    m_statusMessage->setText(tr("\"%1\" refused the vault account \"%2\": FastShell will not type it there again")
                                 .arg(m_sessions.value(view).name, name));
}

void MainWindow::loginAccepted(int id, const QString &account) {
    TerminalView *view = claudeView(id);
    if (!view || !m_vault) return;
    const vault::Entry *entry = account.isEmpty() ? m_vault->find(m_vaultLast.value(view)) : vaultEntryNamed(account);
    if (entry) m_vault->clearRefused(entry->id, vaultDevice(view));
}

QList<mcp::VaultAccount> MainWindow::vaultAccounts() const {
    QList<mcp::VaultAccount> out;
    if (!m_vault) return out;
    const QList<vault::Device> devices = vaultDevices();
    for (const vault::Entry &e : m_vault->entries()) {
        mcp::VaultAccount a;
        a.name = e.name;
        a.user = e.user;
        a.claude = e.claude;
        for (const QString &f : e.folders) a.links << QStringLiteral("folder ") + f;
        for (const QString &sid : e.sessions) {
            if (const SessionInfo *s = m_store->find(sid)) a.links << s->name;
        }
        for (auto it = e.refused.cbegin(); it != e.refused.cend(); ++it) {
            a.refused << QStringLiteral("%1 (%2)").arg(it.key(), vault::shortDate(it.value()));
        }
        const search::Item item = vault::searchItem(e, devices);
        a.searchName = item.name;
        a.searchFolder = item.folder;
        a.searchHost = item.host;
        a.searchOs = item.os;
        out << a;
    }
    return out;
}
