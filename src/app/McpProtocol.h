// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Claude Code bridge: a small MCP server (Model Context Protocol, JSON-RPC
// over HTTP on 127.0.0.1) that lets Claude list the open terminals, read
// their output, run commands and open saved sessions, within the limits the
// user sets per pane.
//
// This file holds everything that does not need the GUI, so it is tested:
// the JSON-RPC tools, the HTTP parsing and checks, the password rules.
//
// Made to spend few tokens: commands return only their own output, compacted
// (no "!" filler lines, no blank runs, no echoed command), optionally
// filtered by a regular expression and capped; a batch of commands is one
// call; a command ends as soon as the device prompt comes back.
//
// Rules that never change:
// - text after "password", "secret", "community", "key"... is masked in what
//   Claude reads, and a command that would type such a value is refused;
// - nothing is sent while the device shows a password prompt (only Ctrl+C,
//   Ctrl+D, Ctrl+Z or Esc, to leave it): the user types passwords, or
//   FastShell types a vault account (vault_login, connect, enable in a
//   batch), and wait_for_user lets Claude wait for the user without polling;
// - every answer that does not end on a command prompt ends with the
//   terminal's state and the next step to take ([state: password] ...).
// - nothing is logged.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <memory>

class QObject;
class QJsonValue;
class QRegularExpression;

namespace mcp {

// What Claude may do with one pane.
enum class Access { Hidden, ReadOnly, Ask, Full };
QString accessName(Access access);

struct SessionInfo {
    int id = 0;
    QString title;
    QString kind;  // "serial", "ssh", "telnet", "local"
    bool running = false;
    Access access = Access::Ask;
    QString vault;  // vault account Claude may log in with here (name), or empty
    QString detail; // serial line settings ("COM4 9600 8N1"), or empty
    QString saved;  // saved session name (empty for a quick connection)
    QString target; // host or COM port, for matching a name
    QString folder; // saved session folder ("EMF/Switches/A41"), or empty
    QString os;     // system of the saved session ("fs", "cisco"...), or empty
    // A vault account linked here that Claude may not use yet (name), and
    // whether the vault has accounts at all: the next step offered to Claude
    // at a login prompt depends on them.
    QString vaultLinked;
    bool vaultAny = false;
    // When the device refused the account in vault ("2026-12-09 14:02"), or
    // empty: FastShell does not type a refused account again by itself.
    QString vaultRefused;
};

// A vault account as Claude may see it: never a password.
struct VaultAccount {
    QString name;
    QString user;
    bool claude = false;      // Claude may log in with it where it is linked
    QStringList links;        // "folder EMF/Switches", "A41-SW-03"...
    QStringList refused;      // "10.1.4.42 (2026-12-09 14:02)"
    // What a search looks into: the account name, its user, its folders and
    // the devices it covers (names, addresses, systems).
    QString searchName, searchFolder, searchHost, searchOs;
};

// After FastShell typed a vault account: what the device answered, read from
// the lines since then (first = the prompt it answered, cursor line last).
// Accepted: a command prompt came back. Refused: "Access denied", "% Login
// invalid", "% Authentication failed"..., the login or password prompt asked
// again, or the connection closed. Pending: no answer yet.
enum class LoginResult { Pending, Accepted, Refused };
LoginResult loginResult(const QStringList &since, bool running);

// The device behind a pane or a saved session, to count failed logins and
// remember refused accounts: the host / COM port, else the saved name.
QString deviceKey(const QString &target, const QString &saved, int id = 0);

// What a terminal is waiting for, read from its last lines.
enum class State {
    Ready,         // a command prompt: commands can be sent
    Busy,          // output without a prompt (a command runs, a boot...)
    Login,         // "login as:", "Username:"
    Password,      // a password / passphrase prompt
    Confirm,       // "[confirm]", "(y/n)", "[yes/no]"...
    Pager,         // --More--
    Disconnected,  // the connection is closed
};
QString stateName(State state);
struct Status {
    State state = State::Busy;
    QString prompt;        // the cursor line, secrets masked
    QString mode;          // Ready: "config", "privileged", "user" or "shell"
    bool refused = false;  // a login was just refused ("Access denied"...)
};
// tail: the last lines of the terminal, the cursor line last.
Status terminalStatus(const QStringList &tail, bool running);

struct SavedSession {
    QString name;
    QString folder;
    QString kind;
    QString target;  // host, COM port... (no user, no password)
    QString os;      // "cisco", "fs", "ubuntu"... (may be empty)
};

// Lines [first, first + lines.size()) of a terminal; the last one holds the cursor.
struct Text {
    std::int64_t first = 0;
    std::int64_t cursorLine = 0;
    std::uint64_t revision = 0;
    QStringList lines;
};

// The line ends with a password / passphrase / PIN prompt.
bool isPasswordPrompt(const QString &line);
// "login as:", "Username:", "User Name:", "login:", "Nom d'utilisateur :".
bool isUserPrompt(const QString &line);
// A command that asks for a password on the same device: "enable", "en",
// "enable 15", "su", "su -", "sudo ...".
bool isElevationCommand(const QString &command);
// The output tells that a login was refused ("Access denied",
// "Permission denied", "% Authentication failed", "Login incorrect"...).
bool isLoginRefused(const QString &line);
// The line looks like a device or shell prompt: "Switch#", "SW(config-if)#",
// "user@host:~$", "PS C:\>", "[admin@fw] >".
bool isCommandPrompt(const QString &line);
// An error printed by the device: "% Invalid input", "Unknown command",
// "% Wrong number of parameters" (Catalyst 1200)...
bool isErrorLine(const QString &line);
// A syslog message printed on the console: "*Nov 30 08:21:30.675: %LINK-3-UPDOWN: ...",
// "29-Nov-2026 18:34:27 %STP-W-PORTSTATUS: ...", "%SYS-5-CONFIG_I: ...".
bool isLogLine(const QString &line);
// The line ends with a pager prompt: Cisco / FS "--More--" (also glued to the
// output: "...99A8.3773 --More--"), Huawei "---- More ----", "<--- More --->".
bool endsWithPager(const QString &line);
// The line without its pager prompts.
QString withoutPager(const QString &line);
// Replaces secret values ("password 7 0822..", "secret 5 $1$..", "community
// public", "key 7 xx", "Password: xyz") by ********.
QString maskSecrets(const QString &line);
bool containsSecret(const QString &text);
// "ctrl+c", "enter", "tab", "up"... -> bytes; ok = false if unknown.
QByteArray namedKey(const QString &name, bool *ok);

struct Format {
    QString command;  // echoed command line to drop
    QString filter;   // regular expression, lines kept
    int maxChars = 16000;
    bool hideLogs = false;  // drop syslog messages (counted in a note)
};
// Masks, compacts, filters and caps terminal lines for Claude.
QString formatOutput(const QStringList &lines, const Format &format);

class Host {
public:
    virtual ~Host() = default;
    virtual QList<SessionInfo> sessions() const = 0;
    // from < 0: the last maxLines lines. Otherwise from that line, at most
    // maxLines (the last ones). False if the session does not exist.
    virtual bool text(int id, std::int64_t from, int maxLines, Text &out) const = 0;
    virtual bool send(int id, const QByteArray &data) = 0;
    // Access::Ask: asks the user; done(true) to send.
    virtual void approve(int id, const QString &what, std::function<void(bool)> done) = 0;
    virtual void activity() {}  // a tool was called (status bar indicator)
    // The user has to do something in this pane (type a password).
    virtual void attention(int /*id*/, const QString & /*message*/) {}
    // Saved sessions Claude may open (empty if the user does not allow it).
    virtual QList<SavedSession> savedSessions() const { return {}; }
    // Opens a saved session in a new tab (after asking the user when needed).
    // done(id, error): id > 0 on success.
    virtual void openSaved(const QString &name, std::function<void(int, const QString &)> done) {
        done(-1, QStringLiteral("Opening sessions is not available."));
    }
    // Opens several saved sessions with one confirmation, in tabs or side by
    // side in one tab. done(ids, error): one id per name, in order (0 = not opened).
    virtual void openSavedMany(const QStringList &names, bool sideBySide,
                               std::function<void(const QList<int> &, const QString &)> done);
    // One confirmation for commands sent to several "ask" panes. Default: asks
    // in the first one.
    virtual void approveMany(const QList<int> &ids, const QString &what, std::function<void(bool)> done) {
        if (ids.isEmpty()) return done(true);
        approve(ids.first(), what, std::move(done));
    }
    // Logs the pane in with its linked vault account (only one the user lets
    // Claude use): FastShell types the user and password, Claude never sees
    // them. done(message, error).
    // account: a vault account name, or empty for the one linked to the pane.
    // Without an account Claude may use, FastShell asks the user to pick one.
    virtual void vaultLogin(int /*id*/, const QString & /*account*/, std::function<void(const QString &, bool)> done) {
        done(QStringLiteral("The vault is not available."), true);
    }
    // The device refused / accepted the vault account FastShell typed in this
    // pane (account: its name, or empty for the last one FastShell typed
    // there). The host remembers the refusal per device and account, and
    // forgets it after a successful login.
    virtual void loginRefused(int /*id*/, const QString & /*account*/) {}
    virtual void loginAccepted(int /*id*/, const QString & /*account*/) {}
    // The vault accounts, without any secret (empty if there is no vault).
    virtual QList<VaultAccount> vaultAccounts() const { return {}; }
    // Restarts a disconnected pane (same tab, same id). False if refused.
    virtual bool reconnect(int /*id*/) { return false; }
    // The pane is connected (cheaper than sessions() while waiting).
    virtual bool isRunning(int id) const;
    // Claude's notes: what it learnt about this network (device roles, CLI
    // quirks...), kept across sessions, readable by the user. Plain text.
    virtual QString notes() const { return {}; }
    virtual bool setNotes(const QString & /*text*/) { return false; }
    // Built-in TFTP / HTTP file server: action "status", "start", "stop" or "wait"
    // (args: folder, timeout_seconds). done(text, error).
    virtual void fileServer(const QString & /*action*/, const QJsonObject & /*args*/,
                            std::function<void(const QString &, bool)> done) {
        done(QStringLiteral("The file server is not available."), true);
    }
    // Sends a serial BREAK. False if the pane is not an open serial line.
    virtual bool sendBreak(int /*id*/) { return false; }
    // Serial line of a pane: current speed (0 if the pane is not serial) and
    // "COM4 9600 8N1" style settings.
    virtual int serialBaud(int /*id*/) const { return 0; }
    // Changes the speed of an open serial pane. False if refused.
    virtual bool setSerialBaud(int /*id*/, int /*baud*/) { return false; }
};

class Protocol {
public:
    using Reply = std::function<void(const QJsonObject &)>;
    using Done = std::function<void(const QJsonObject &)>;  // tool result
    explicit Protocol(Host *host);
    ~Protocol();

    // One JSON-RPC message. reply is called once, maybe later (commands wait
    // for the output); with an empty object for a notification.
    void handle(const QJsonObject &message, const Reply &reply);

    int settleMs = 700;       // output quiet this long = finished (no prompt seen)
    int promptSettleMs = 150; // ...when the device prompt is back
    int userSettleMs = 1500;  // wait_for_user: quiet this long after the user typed
    int baudListenMs = 1200;  // serial detect: listen this long at each speed
    int pollMs = 50;
    int interruptIntervalMs = 500;  // boot_interrupt: one BREAK / key this often
    // Failed logins on one device within loginFailureWindowMs: at this many,
    // FastShell stops (no vault login, no reconnection) until the window
    // passes. FS switches block SSH 5 minutes after 5 failures.
    int maxLoginFailures = 3;
    qint64 loginFailureWindowMs = 15 * 60 * 1000;
    int loginAnswerMs = 25000;  // after typing a vault account: wait this long for the answer

    struct Wait;        // one command waiting for its output (McpProtocol.cpp)
    struct LoginWait;   // connect: one pane waiting to be ready
    struct LoginWatch;  // a vault login waiting for the device's answer

private:
    void callTool(const QString &name, const QJsonObject &args, const Done &done);
    // Sends data, then calls done with the new lines once the output settles.
    void sendAndWait(int session, const QByteArray &data, int waitMs, bool untilPromptGone,
                     const std::function<void(const QString &error, const QStringList &lines, bool finished)> &done);
    void poll(const std::shared_ptr<Wait> &wait);
    // help: empties the command line back to prompt (Ctrl+U, then Backspaces
    // for devices that ignore it). done(true) once the line is empty.
    void clearHelpLine(int session, const QString &prompt, int typed, int attempt, const std::function<void(bool)> &done);
    // Types text + '?' (never Enter), returns the help, then empties the line.
    // done(error, help, cleared): cleared false = the partial command stays typed.
    void helpQuery(int session, const QString &text, int waitMs,
                   const std::function<void(const QString &error, const QString &help, bool cleared)> &done);
    static QString notClearedWarning();
    // Like sendAndWait without sending: the output since mark (taken before
    // FastShell typed something), until it settles.
    void waitSince(int session, const Text &mark, int waitMs,
                   const std::function<void(const QString &error, const QStringList &lines, bool finished)> &done);
    void runCommands(int session, QStringList commands, int index, int waitMs, bool stopOnError, Format format,
                     QString result, const Done &done);
    bool atPasswordPrompt(int session) const;
    void runOnSessions(const QJsonObject &args, const Done &done);
    // Runs the commands on panes already checked ready; head goes first.
    void runOnIds(const QList<int> &ids, const QJsonObject &args, const QString &head, const Done &done);
    void notesTool(const QJsonObject &args, const Done &done);
    // connect: reuses, reconnects or opens sessions, then logs them in.
    void connectTool(const QJsonObject &args, const Done &done);
    // list_saved_sessions: ranked, grouped by folder, open ones marked.
    QJsonObject listSaved(const QJsonObject &args) const;
    // The work of connect, for connect and run_on_sessions: name, names,
    // folder, search or session in args. connected(ready ids in order,
    // report, error) where error = nothing was tried (report says why).
    using Connected = std::function<void(const QList<int> &ready, const QString &report, bool error)>;
    void connectMany(const QJsonObject &args, int maxTargets, const Connected &connected);
    // Waits until a pane is ready, typing its vault account at a login
    // prompt when allowed. done(text, ok).
    void settleLogin(int session, bool login, int timeoutMs, const std::function<void(const QString &, bool)> &done);
    void loginPoll(const std::shared_ptr<LoginWait> &wait);
    // Status of a pane and the next step for Claude when it is not ready.
    Status status(int session) const;
    QString nextStep(const SessionInfo &info, const Status &status) const;
    // "[state: ...]" line for an output that does not end ready (empty if ready).
    QString stateNote(int session) const;
    // serial: status / set / detect.
    void serialTool(int session, const QJsonObject &args, const Done &done);
    // Waits until a regular expression shows in the new output.
    void waitFor(int session, const QRegularExpression &until, int waitMs,
                 const std::function<void(const QString &error, const QStringList &lines, bool finished)> &done);
    // boot_interrupt, once the user agreed.
    void interruptBoot(int session, int method, const QString &until, int timeoutMs, const Done &done);

    // --- failed logins ---
    SessionInfo sessionInfo(int session) const;
    // The pane's vault account must not be typed: refused before, or a refusal on the screen.
    bool refusedNow(const SessionInfo &info, const Status &st) const;
    // FastShell typed a vault account in this pane (mark: the cursor line
    // before): watch the answer, remember a refusal, count the failure.
    void watchLogin(int session, std::int64_t mark, const QString &account);
    // The answer to the last vault login of this pane (recorded once).
    LoginResult checkLogin(int session);
    void watchPoll(int session);
    // Waits for the answer to the last vault login, at most timeoutMs.
    void awaitLogin(int session, int timeoutMs, const std::function<void(LoginResult)> &done);
    int recentFailures(const QString &device) const;
    // Empty, or why FastShell stops logging in on this device (too many failures).
    QString loginBlocked(const QString &device) const;
    QString refusedText(const SessionInfo &info, const QString &account) const;
    // vault_login / vault_accounts: an account name from words.
    QString resolveAccount(const QString &words, QString *error) const;
    // The open pane a device name, words or IP name (0 if none is open; error
    // set when the words are ambiguous or name nothing at all).
    int paneNamed(const QString &query, QString *error) const;
    // What Claude should know about the device of a pane: name, address,
    // system, folder, and the lines of Claude's notes that name it.
    QString deviceContext(const SessionInfo &info) const;
    QJsonObject vaultAccountsTool(const QJsonObject &args) const;

    Host *m_host;
    std::unique_ptr<QObject> m_context;  // timers die with the protocol
    QHash<int, std::int64_t> m_seen;      // per session: first line Claude has not read
    QHash<int, std::shared_ptr<LoginWatch>> m_logins;  // per session: the last vault login
    QHash<QString, QList<qint64>> m_failures;          // per device: failed logins (times)
};

// --- HTTP -------------------------------------------------------------------

struct HttpRequest {
    QByteArray method;
    QByteArray path;
    QHash<QByteArray, QByteArray> headers;  // names in lower case
    QByteArray body;
};
enum class Parse { Incomplete, Complete, Bad };
// Takes one request from the front of buffer when it is complete.
Parse parseHttp(QByteArray &buffer, HttpRequest &out);
// 0 if the request may go on, else the HTTP status to answer: 404 (other
// path), 403 (browser Origin or Host not local: DNS rebinding), 401 (token).
// Local clients POST to /mcp with "Authorization: Bearer <token>". When
// remoteSecret is set (cloud access on), /mcp/<remoteSecret> is accepted
// without the header: Claude on claude.ai reaches it through a tunnel
// (cloudflared), which sets the local Host, and cannot send custom headers.
int checkHttp(const HttpRequest &request, const QByteArray &token, quint16 port,
              const QByteArray &remoteSecret = QByteArray());
QByteArray httpResponse(int status, const QByteArray &body, const QByteArray &contentType = "application/json");

QByteArray newToken();  // 64 hex characters

// Answer to a JSON-RPC request line while FastShell cannot be reached (stdio
// bridge): initialize and tools/list work, so that Claude keeps the tools, and
// each call returns the reason (why). Empty for a notification.
QByteArray offlineReply(const QByteArray &requestLine, const QString &why);

}  // namespace mcp
