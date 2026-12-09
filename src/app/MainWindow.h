// Copyright 2026 FastShell contributors. Apache-2.0.
#pragma once

#include <QHash>
#include <QSet>
#include <QMainWindow>
#include <QPointer>

#include "app/McpProtocol.h"
#include "app/SessionStore.h"

class FilerPanel;
class FileServer;
class FileServerDialog;
class OutlinePanel;
class QDockWidget;
class QLabel;
class QTabWidget;
class QMenu;
class QTimer;
class RdpView;
class QuickCommandBar;
class SessionPanel;
class SftpClient;
class TabPage;
class TerminalView;
class TransferPanel;
class Updater;
class VaultPanel;
class CloudTunnel;
namespace vault {
class Store;
struct Entry;
struct Device;
}

class McpServer;

class MainWindow : public QMainWindow, private mcp::Host {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

    void openSession(const SessionInfo &session, const QString &password = QString());
    void newLocalTab();
    void openSideBySide(const QList<SessionInfo> &sessions);

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void refreshAfterIdle();
    void createMenus();
    void createDocks();
    void createStatusBar();
    void createToolBar();
    void createThemeMenu(QMenu *view);
    void refreshThemeIcons();
    // A remote desktop can leave its tab for a panel (docked or floating, like
    // the Filer) and come back.
    void detachRdp(RdpView *rdp);
    void attachRdp(QDockWidget *dock);
    void openRemoteDesktop(const SessionInfo &session, const QString &password);
    RdpView *rdpAt(int index) const;
    void addCloseButton(QWidget *page);  // flat "x" on the tab of page
    bool tabBarDragEvent(QEvent *event);  // tabs dragged onto panes, hover to switch
    QDockWidget *addPanel(const QString &title, const QString &name, QWidget *widget, Qt::DockWidgetArea area);
    TerminalView *current() const;  // focused pane of the current tab
    TabPage *pageAt(int index) const;
    TabPage *pageOf(TerminalView *view) const;
    QList<TerminalView *> allViews() const;
    TerminalView *createView(const SessionInfo &session, const QString &password);
    void refreshTabTitle(TabPage *page);
    void splitCurrent(Qt::Orientation orientation, const SessionInfo *session = nullptr,
                      const QString &password = QString());
    void closePane();
    void addPage(TabPage *page, const SessionInfo &first, bool startViews = true);
    void setBroadcastCurrent(bool on);
    void dropSessions(TabPage *page, TerminalView *target, const QStringList &ids, Qt::Edge edge);
    void detachToNewTab(TerminalView *view);
    QMenu *shellMenu(QWidget *parent);
    void moveToTab(TerminalView *view, TabPage *target);
    void showPaneMenu(TerminalView *view, const QPoint &globalPos, int commandIndex);
    void copyCommandOutput(TerminalView *view, int index);
    void saveCommandOutput(TerminalView *view, int index);
    void closeTab(int index);
    void showTabMenu(const QPoint &pos);
    void updatePanels();
    void updateStatus();
    SftpClient *sftpFor(TerminalView *view);
    void applyViewOptions(TerminalView *view);

    // Claude Code bridge (MainWindowClaude.cpp): an MCP server on 127.0.0.1,
    // off until the user turns it on, with an access level per pane.
    void createClaude();
    void setClaudeEnabled(bool on);
    void showClaudeConnection();
    void showClaudeSetup();  // one window for the three ways to connect Claude
    void addClaudeAccessMenu(QMenu *menu, TerminalView *view);
    void updateClaudeIndicator();
    // Cloud access: a cloudflared tunnel to /mcp/<secret> for Claude on claude.ai.
    void setCloudEnabled(bool on);
    void showCloudConnection();
    // Claude app on this PC: adds FastShell to its configuration (stdio bridge).
    void connectClaudeDesktop();
    mcp::Access claudeAccess(TerminalView *view) const;
    int claudeId(TerminalView *view) const;
    TerminalView *claudeView(int id) const;
    QList<mcp::SessionInfo> sessions() const override;
    bool text(int id, std::int64_t from, int maxLines, mcp::Text &out) const override;
    bool send(int id, const QByteArray &data) override;
    void approve(int id, const QString &what, std::function<void(bool)> done) override;
    void activity() override;
    void attention(int id, const QString &message) override;
    QList<mcp::SavedSession> savedSessions() const override;
    void openSaved(const QString &name, std::function<void(int, const QString &)> done) override;
    void fileServer(const QString &action, const QJsonObject &args, std::function<void(const QString &, bool)> done) override;
    void openSavedMany(const QStringList &names, bool sideBySide,
                       std::function<void(const QList<int> &, const QString &)> done) override;
    void approveMany(const QList<int> &ids, const QString &what, std::function<void(bool)> done) override;
    void vaultLogin(int id, const QString &account, std::function<void(const QString &, bool)> done) override;
    bool reconnect(int id) override;
    bool isRunning(int id) const override;
    // Claude asked to log in without an account it may use: the user picks one.
    void askVaultAccount(TerminalView *view, const QString &suggested, std::function<void(const QString &, bool)> done);
    QString notes() const override;
    bool setNotes(const QString &text) override;
    void showClaudeNotes();

    // Password vault (MainWindowVault.cpp): a click logs in the current pane.
    void createVault();
    void vaultLogin(const QString &id);  // the user clicked an account
    // Ctrl+Shift+L: logs the current pane in with its linked account, else
    // shows the Vault panel to pick one.
    void vaultLoginCurrent();
    // Types the account at the prompt of view (then the password when it is
    // asked). Error message, or empty once typed.
    QString typeVaultLogin(TerminalView *view, const QString &entryId);
    const vault::Entry *vaultEntryFor(TerminalView *view, bool claudeOnly) const;
    // Hides the vault passwords typed in view from what Claude reads (in case
    // a password went to a prompt that echoes it).
    QStringList maskVaultPasswords(const TerminalView *view, QStringList lines) const;
    vault::Store *m_vault = nullptr;
    QHash<const TerminalView *, QSet<QString>> m_vaultTyped;  // pane -> entry ids typed there
    QHash<const TerminalView *, QString> m_vaultLast;         // pane -> last entry id typed there
    void loginRefused(int id, const QString &account) override;
    void loginAccepted(int id, const QString &account) override;
    QList<mcp::VaultAccount> vaultAccounts() const override;
    // The device of a pane, as the vault remembers refusals (mcp::deviceKey).
    QString vaultDevice(const TerminalView *view) const;
    // The saved sessions, for the vault search.
    QList<vault::Device> vaultDevices() const;
    const vault::Entry *vaultEntryNamed(const QString &name) const;
    VaultPanel *m_vaultPanel = nullptr;
    bool sendBreak(int id) override;
    int serialBaud(int id) const override;
    bool setSerialBaud(int id, int baud) override;
    // A serial session on a COM port already open in a tab: that tab takes the
    // session's settings (speed...) instead of failing on a busy port.
    bool reuseSerialTab(const SessionInfo &session);
    // Tries the usual speeds until the console answers in clear text.
    void detectSerialSpeed(TerminalView *view);

    // Boot interruption and recovery procedures (MainWindowRecovery.cpp).
    void addRecoveryMenu(QMenu *menu, TerminalView *view);
    // Sends a BREAK (or a key) every 0.5 s until the boot loader prompt; a
    // second call on the same pane stops it.
    void toggleBootInterrupt(TerminalView *view, int method, const QString &until);
    bool isInterruptingBoot(TerminalView *view) const;
    void showRecovery(TerminalView *view);

    // Built-in TFTP / HTTP file server (MainWindowFiles.cpp).
    void createFileServer();
    void showFileServer();
    void updateFileServerIndicator();
    bool fileServerClicked(QObject *watched, QEvent *event);
    FileServer *m_fileServer = nullptr;
    QPointer<FileServerDialog> m_fileDialog;
    QLabel *m_statusFiles = nullptr;
    QAction *m_claudeOpenAction = nullptr;
    McpServer *m_mcp = nullptr;
    QAction *m_claudeAction = nullptr;
    QAction *m_cloudAction = nullptr;
    CloudTunnel *m_tunnel = nullptr;
    QLabel *m_statusClaude = nullptr;
    qint64 m_claudeLastActivity = 0;
    mutable int m_claudeNextId = 0;

    SessionStore *m_store;
    QTabWidget *m_tabs;
    SessionPanel *m_sessionPanel = nullptr;
    OutlinePanel *m_outline = nullptr;
    FilerPanel *m_filer = nullptr;
    TransferPanel *m_transfers = nullptr;
    Updater *m_updater = nullptr;
    QuickCommandBar *m_quickCommands = nullptr;
    QDockWidget *m_filerDock = nullptr;
    QDockWidget *m_transferDock = nullptr;

    QHash<TerminalView *, SessionInfo> m_sessions;
    QHash<TerminalView *, QPointer<SftpClient>> m_sftp;

    QLabel *m_statusMessage = nullptr;
    QLabel *m_statusCursor = nullptr;
    QLabel *m_statusSize = nullptr;
    QLabel *m_statusType = nullptr;
    QLabel *m_statusClock = nullptr;

    QAction *m_timestampsAction = nullptr;
    QAction *m_broadcastAction = nullptr;
    QLabel *m_statusBroadcast = nullptr;
    QAction *m_lineNumbersAction = nullptr;
    QAction *m_zoomInAction = nullptr;
    QAction *m_zoomOutAction = nullptr;
    QAction *m_fontAction = nullptr;
    QAction *m_fullScreenAction = nullptr;
    bool m_showTimestamps = true;
    bool m_showLineNumbers = true;

    // Dragging a tab out of the tab bar drags its pane.
    QPoint m_tabPressPos{-1, -1};
    int m_tabPressIndex = -1;
    QTimer *m_tabHoverTimer = nullptr;  // hovering a tab while dragging switches to it
    QTimer *m_statusTimer = nullptr;    // status bar refresh, paused while minimized
    int m_tabHoverIndex = -1;
};
