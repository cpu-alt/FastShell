// Copyright 2026 FastShell contributors. Apache-2.0.
#include "app/McpProtocol.h"

#include "app/BootRecovery.h"
#include "app/SerialTools.h"
#include "app/SessionSearch.h"

#include <algorithm>
#include <iterator>
#include <numeric>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>

#ifdef FASTSHELL_VERSION
#define FASTSHELL_MCP_VERSION_TEXT FASTSHELL_VERSION
#else
#define FASTSHELL_MCP_VERSION_TEXT "dev"
#endif

namespace mcp {

namespace {

constexpr int MaxReadLines = 2000;
constexpr int MaxLineLength = 1024;
constexpr int MaxCommands = 100;

const QRegularExpression &passwordPattern() {
    // "Password:", "admin@10.0.0.1's password:", "Enter passphrase for key...:",
    // "Mot de passe :", "PIN:", "Enable secret?"...
    static const QRegularExpression re(
        QStringLiteral(R"((pass(word|wd|phrase|code)?|mot de passe|secret|\bpin\b|passcode|verification code|otp)[^:\n]{0,40}[:?]\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    return re;
}

const QRegularExpression &secretPattern() {
    // keyword [type digit] value...: the rest of the line is masked (the value
    // may follow a type word: "secret sha256 xxx", "key 7 xxx").
    static const QRegularExpression re(
        QStringLiteral(R"(\b(password|passwd|passphrase|secret|community|key-string|pre-shared-key|psk|mot de passe|key(?=\s+(?!generate\b|chain\b|zeroize\b|to\b|is\b|was\b|will\b|size\b|length\b|modulus\b|pair\b|type\b|of\b|for\b|in\b|on\b|and\b|or\b|the\b|press\b|exchange\b|from\b|with\b)))(\s*[:=]\s*|\s+)((?:\d{1,2}\s+)?)(\S.*))"),
        QRegularExpression::CaseInsensitiveOption);
    return re;
}

const QByteArray LeaveKeys[] = {"\x03", "\x04", "\x1a", "\x1b"};  // Ctrl+C/D/Z, Esc
bool isLeaveKey(const QByteArray &data) {
    return std::find(std::begin(LeaveKeys), std::end(LeaveKeys), data) != std::end(LeaveKeys);
}

QJsonObject toolText(const QString &text, bool error = false) {
    QJsonObject result{{QStringLiteral("content"),
                        QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}}}}};
    if (error) result.insert(QStringLiteral("isError"), true);
    return result;
}
QJsonObject toolError(const QString &text) {
    return toolText(text, true);
}

// A tool result with a note first ("[reconnected: ...]").
std::function<void(const QJsonObject &)> withNote(const std::function<void(const QJsonObject &)> &done, const QString &note) {
    return [done, note](const QJsonObject &result) {
        QJsonObject out = result;
        QJsonArray content = out.value(QStringLiteral("content")).toArray();
        if (!content.isEmpty()) {
            QJsonObject first = content.at(0).toObject();
            first.insert(QStringLiteral("text"), note + QLatin1Char('\n') + first.value(QStringLiteral("text")).toString());
            content[0] = first;
            out.insert(QStringLiteral("content"), content);
        }
        done(out);
    };
}

QJsonObject response(const QJsonValue &id, const QJsonObject &result) {
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}};
}

QJsonObject errorResponse(const QJsonValue &id, int code, const QString &message) {
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), id},
            {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}};
}

QJsonObject schema(const QJsonObject &properties, const QStringList &required) {
    return {{QStringLiteral("type"), QStringLiteral("object")},
            {QStringLiteral("properties"), properties},
            {QStringLiteral("required"), QJsonArray::fromStringList(required)}};
}

QJsonObject prop(const char *type, const QString &description) {
    return {{QStringLiteral("type"), QLatin1String(type)}, {QStringLiteral("description"), description}};
}

QJsonObject arrayOfStrings(const QString &description) {
    QJsonObject p = prop("array", description);
    p.insert(QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}});
    return p;
}

QJsonArray toolList() {
    const QJsonObject session{{QStringLiteral("type"), QJsonArray{QStringLiteral("integer"), QStringLiteral("string")}},
                              {QStringLiteral("description"), QStringLiteral("Session id from list_sessions, or the device: its saved "
                                                                             "name, words that find it (\"a41 sw3\") or its IP. A "
                                                                             "closed or disconnected device is connected first.")}};
    const QJsonObject wait = prop("number", QStringLiteral("Max seconds per command (default 10, max 120). A command ends "
                                                           "as soon as the prompt is back."));
    const QJsonObject filter = prop("string", QStringLiteral("Optional regex (case-insensitive): keep only matching lines, "
                                                             "like '| include'. Saves tokens on long outputs."));
    auto tool = [](const char *name, const QString &description, const QJsonObject &input) {
        return QJsonObject{{QStringLiteral("name"), QLatin1String(name)},
                           {QStringLiteral("description"), description},
                           {QStringLiteral("inputSchema"), input}};
    };
    return {
        tool("connect",
             QStringLiteral("The way to reach a device: give the saved session name, or words that find it (any "
                            "order: \"a41 sw3\"), or its IP. FastShell reuses the tab if it is already open, "
                            "reconnects it if it was disconnected, or opens the saved session; it then logs in with "
                            "the vault account the user allowed for it, and returns when the device prompt is ready "
                            "(or what it waits for: login, password...) with the session id. names=[...] connects "
                            "several devices side by side with one confirmation; folder=\"...\" or search=\"...\" "
                            "connects every saved session found (at most 8). session=<id> reconnects that pane."),
             schema({{QStringLiteral("name"), prop("string", QStringLiteral("Saved session name, words of it, or its host."))},
                     {QStringLiteral("names"), arrayOfStrings(QStringLiteral("Several devices (1 to 8), side by side."))},
                     {QStringLiteral("folder"), prop("string", QStringLiteral("Every saved session of this folder (and its sub-folders), "
                                                                              "e.g. \"A41\" or \"Switches/A41\"."))},
                     {QStringLiteral("search"), prop("string", QStringLiteral("Every saved session found by these words, an address "
                                                                              "prefix or a subnet (\"10.1.4.0/24\"), a system (\"cisco\")."))},
                     {QStringLiteral("session"), prop("integer", QStringLiteral("An open pane to reconnect / log in."))},
                     {QStringLiteral("login"), prop("boolean", QStringLiteral("Default true: log in with the vault when allowed."))},
                     {QStringLiteral("new_tab"), prop("boolean", QStringLiteral("Default false: true opens another tab even if one is open."))},
                     {QStringLiteral("side_by_side"), prop("boolean", QStringLiteral("names: default true, one tab split; false: one tab each."))},
                     {QStringLiteral("timeout_seconds"), prop("number", QStringLiteral("Default 30, max 120."))}},
                    {})),
        tool("list_sessions",
             QStringLiteral("Open FastShell terminals: id, type, title, Claude access (read_only / ask = the user "
                            "confirms each send / full), state (ready, busy, login, password, question, pager, "
                            "disconnected), the current prompt line and the vault account Claude may log in with."),
             schema({}, {})),
        tool("read_output",
             QStringLiteral("Lines of a terminal up to the cursor. new_only=true returns only what Claude has not "
                            "seen yet (cheapest way to follow a console)."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("lines"), prop("integer", QStringLiteral("Last N lines (default 40, max 2000)."))},
                     {QStringLiteral("new_only"), prop("boolean", QStringLiteral("Only lines not read before."))},
                     {QStringLiteral("filter"), filter}},
                    {QStringLiteral("session")})),
        tool("run_commands",
             QStringLiteral("Runs commands one after the other (each + Enter) and returns each output, compacted. "
                            "Use it for show commands and whole configuration blocks: one call, one confirmation. "
                            "Stops at the first device error unless stop_on_error=false. A command ending with '?' (\"lldp ?\") "
                            "shows the context help without Enter, then empties the line. --More-- pages are "
                            "skipped automatically. Never put passwords or secrets in commands."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("commands"), arrayOfStrings(QStringLiteral("Command lines, without Enter."))},
                     {QStringLiteral("stop_on_error"), prop("boolean", QStringLiteral("Default true."))},
                     {QStringLiteral("wait_seconds"), wait},
                     {QStringLiteral("logs"), prop("boolean", QStringLiteral("Keep the console log messages (%LINK-3-UPDOWN...) "
                                                                             "that the device prints in the middle; default false: hidden."))},
                     {QStringLiteral("filter"), filter}},
                    {QStringLiteral("session"), QStringLiteral("commands")})),
        tool("run_on_sessions",
             QStringLiteral("Runs the same commands on several terminals at once (in parallel) and returns the "
                            "outputs grouped per terminal: compare devices, collect the same show on a whole "
                            "stack, or apply one change everywhere. One confirmation for all the 'ask' panes. "
                            "Same rules as run_commands. Give the open sessions, or saved ones (names, folder or "
                            "search, at most 20): FastShell connects them first, like connect."),
             schema({{QStringLiteral("sessions"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                                                              {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
                                                              {QStringLiteral("description"), QStringLiteral("Open session ids (1 to 20).")}}},
                     {QStringLiteral("names"), arrayOfStrings(QStringLiteral("Or saved sessions (names or words that find them)."))},
                     {QStringLiteral("folder"), prop("string", QStringLiteral("Or every saved session of this folder."))},
                     {QStringLiteral("search"), prop("string", QStringLiteral("Or every saved session found by these words, "
                                                                              "an address prefix or a subnet."))},
                     {QStringLiteral("commands"), arrayOfStrings(QStringLiteral("Command lines, without Enter."))},
                     {QStringLiteral("stop_on_error"), prop("boolean", QStringLiteral("Default true (per terminal)."))},
                     {QStringLiteral("wait_seconds"), wait},
                     {QStringLiteral("logs"), prop("boolean", QStringLiteral("Keep the console log messages (%LINK-3-UPDOWN...) "
                                                                             "that the device prints in the middle; default false: hidden."))},
                     {QStringLiteral("filter"), filter}},
                    {QStringLiteral("commands")})),
        tool("send_line",
             QStringLiteral("Runs one command (+ Enter) and returns its output. Same as run_commands with one command."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("text"), prop("string", QStringLiteral("The command, one line."))},
                     {QStringLiteral("wait_seconds"), wait},
                     {QStringLiteral("logs"), prop("boolean", QStringLiteral("Keep the console log messages (%LINK-3-UPDOWN...) "
                                                                             "that the device prints in the middle; default false: hidden."))},
                     {QStringLiteral("filter"), filter}},
                    {QStringLiteral("session"), QStringLiteral("text")})),
        tool("help",
             QStringLiteral("Context help of the device: types the text followed by '?', returns the help, then "
                            "clears the line (Ctrl+U, Backspaces if ignored; a WARNING says when it stays typed). Example: text='spanning-tree ' lists the keywords after "
                            "spanning-tree. Use it to learn an unknown CLI syntax before configuring."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("text"), prop("string", QStringLiteral("Partial command; '' for the commands of the current mode."))}},
                    {QStringLiteral("session"), QStringLiteral("text")})),
        tool("send_keys",
             QStringLiteral("Keys without Enter. Named keys: enter, tab, space, esc, backspace, delete, up, down, left, "
                            "right, home, end, pageup, pagedown, ctrl+a ... ctrl+z. Other strings are typed as text. "
                            "\"break\" alone sends one serial BREAK (the user confirms; to catch a boot, use boot_interrupt)."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("keys"), arrayOfStrings(QStringLiteral("Keys in order."))},
                     {QStringLiteral("wait_seconds"), prop("number", QStringLiteral("Default 1."))}},
                    {QStringLiteral("session"), QStringLiteral("keys")})),
        tool("vault_login",
             QStringLiteral("At a login or password prompt (also after enable, su or sudo), asks FastShell to answer "
                            "it from the user's own vault, set up by the user for this. FastShell types the account; "
                            "Claude never sees or handles the password. With the account the user allowed for this "
                            "device (vault=\"name\" in list_sessions) it is typed at once; otherwise FastShell shows "
                            "the user a window to pick the account (and remember it). Waits for the device's answer "
                            "and returns it: logged in, or state=login_refused (the device refused the account: "
                            "FastShell remembers it and never types it again there by itself; ask the user). "
                            "FastShell stops after a few failed logins on one device (FS switches block SSH "
                            "after 5)."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("account"), prop("string", QStringLiteral("Optional vault account to suggest to the user: "
                                                                               "its name or words that find it (see vault_accounts)."))}},
                    {QStringLiteral("session")})),
        tool("vault_accounts",
             QStringLiteral("Finds accounts in the user's vault (never a password): name, user, where each is used, "
                            "whether Claude may log in with it, and the devices that refused it. Words in any order "
                            "search the name, user, folders and the devices an account covers (names, addresses, "
                            "systems such as cisco or fs)."),
             schema({{QStringLiteral("filter"), prop("string", QStringLiteral("Words, e.g. \"fs a42\", \"radius\", \"10.1.4.\"; empty = all."))},
                     {QStringLiteral("limit"), prop("integer", QStringLiteral("Default 20."))}},
                    {})),
        tool("wait_for_user",
             QStringLiteral("When the device asks for a password (or the user must type or do something: plug a "
                            "cable, press a button): shows the message in FastShell and waits until the user has "
                            "answered (password prompt gone, or new output ending on a prompt, or the 'until' text), "
                            "then returns the new output. Use it instead of polling read_output."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("message"), prop("string", QStringLiteral("What the user should do, short."))},
                     {QStringLiteral("until"), prop("string", QStringLiteral("Optional regex (case-insensitive) to wait for in "
                                                                             "the new output, e.g. 'User Name:|#\\s*$'."))},
                     {QStringLiteral("timeout_seconds"), prop("number", QStringLiteral("Default 180, max 900."))}},
                    {QStringLiteral("session")})),
        tool("wait_for",
             QStringLiteral("Waits until a text shows in the new output of a terminal (regex, case-insensitive), "
                            "without typing anything: the end of a boot ('Press RETURN|User Name:|configuration "
                            "dialog'), a reload, a copy... Returns the new output. Cheaper than polling read_output."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("until"), prop("string", QStringLiteral("Regex to wait for."))},
                     {QStringLiteral("timeout_seconds"), prop("number", QStringLiteral("Default 180, max 900."))},
                     {QStringLiteral("filter"), filter}},
                    {QStringLiteral("session"), QStringLiteral("until")})),
        tool("serial",
             QStringLiteral("Serial console line of a terminal, changed live without closing it (the COM port stays "
                            "open). action=status: port and settings. action=set: baud_rate (9600 Cisco IOS, 115200 "
                            "Catalyst 1200/1300, FS...). action=detect: tries the usual speeds (Enter at each) until the "
                            "device answers in clear text; use it when the output is garbled (list_sessions and "
                            "read_output say GARBLED)."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("action"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                            {QStringLiteral("enum"), QJsonArray{QStringLiteral("status"), QStringLiteral("set"),
                                                                                                QStringLiteral("detect")}}}},
                     {QStringLiteral("baud_rate"), prop("integer", QStringLiteral("set: 1200 to 921600."))}},
                    {QStringLiteral("session"), QStringLiteral("action")})),
        tool("list_saved_sessions",
             QStringLiteral("Saved FastShell sessions Claude may open, grouped by folder (name, type, target, "
                            "system), with the session id of those already open. With many sessions and no "
                            "filter, it lists the folders and their counts: then search."),
             schema({{QStringLiteral("filter"), prop("string", QStringLiteral("Words in any order found in the name, folder, "
                                                                              "host, system or type (\"a41 sw\", \"cisco\"), an "
                                                                              "address prefix (\"10.1.4.\") or a subnet (\"10.1.4.0/24\"). "
                                                                              "Best matches first."))},
                     {QStringLiteral("folder"), prop("string", QStringLiteral("Only this folder and its sub-folders."))},
                     {QStringLiteral("limit"), prop("integer", QStringLiteral("Most sessions listed (default 50, max 300)."))}},
                    {})),
        tool("open_session",
             QStringLiteral("Opens a saved session in a new FastShell tab (the user may be asked first) and returns "
                            "its id at once, without waiting for the login. Prefer connect, which waits until the "
                            "device is ready and logs in with the vault."),
             schema({{QStringLiteral("name"), prop("string", QStringLiteral("Exact saved session name."))}},
                    {QStringLiteral("name")})),
        tool("open_sessions",
             QStringLiteral("Opens several saved sessions at once (one confirmation): side_by_side=true puts them in "
                            "one tab, split, so the user sees them together. Returns the new ids in order, without "
                            "waiting. Prefer connect names=[...]."),
             schema({{QStringLiteral("names"), arrayOfStrings(QStringLiteral("Exact saved session names (1 to 8)."))},
                     {QStringLiteral("side_by_side"), prop("boolean", QStringLiteral("Default true."))}},
                    {QStringLiteral("names")})),
        tool("notes",
             QStringLiteral("Claude's notebook in FastShell, kept between conversations and visible to the user: "
                            "device roles, topology, CLI quirks, what was changed and why. Read it at the start of "
                            "a task (action=read), add short facts as you learn them (action=add), remove stale "
                            "ones (action=remove, line number). Never store passwords or secrets."),
             schema({{QStringLiteral("action"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                            {QStringLiteral("enum"), QJsonArray{QStringLiteral("read"), QStringLiteral("add"),
                                                                                                QStringLiteral("remove")}}}},
                     {QStringLiteral("text"), prop("string", QStringLiteral("add: the fact, one line."))},
                     {QStringLiteral("line"), prop("integer", QStringLiteral("remove: line number from read."))}},
                    {QStringLiteral("action")})),
        tool("file_server",
             QStringLiteral("FastShell's built-in TFTP (and optional HTTP) server, to send a file such as a firmware "
                            "from this PC to a device: start it, then run the copy command on the device (e.g. "
                            "'copy tftp://<PC address>/<file> flash:<name>'), then action=wait to follow the transfer. "
                            "action=status: folder, PC addresses, files, last transfers. start: the user confirms; "
                            "folder is optional (default: the one set in FastShell). stop: refused while a transfer "
                            "runs. wait: returns when the running transfers end."),
             schema({{QStringLiteral("action"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                            {QStringLiteral("enum"), QJsonArray{QStringLiteral("status"), QStringLiteral("start"),
                                                                                                QStringLiteral("stop"), QStringLiteral("wait")}}}},
                     {QStringLiteral("folder"), prop("string", QStringLiteral("start: folder of this PC to share (read only)."))},
                     {QStringLiteral("timeout_seconds"), prop("number", QStringLiteral("wait: default 600, max 1800."))}},
                    {QStringLiteral("action")})),
        tool("boot_interrupt",
             QStringLiteral("Interrupts a device's boot on a console, for a password recovery or a factory reset: sends a "
                            "serial BREAK (or a key) every 0.5 s until a boot loader prompt shows (rommon >, switch:, "
                            "loader>, Startup Menu...) or the timeout. Start it, and tell the user to power-cycle the device "
                            "now. method: break (Cisco routers, serial only), ctrl+^ (Ctrl+Shift+6: Catalyst 1200/1300), esc (CBS), enter, ctrl+b, "
                            "ctrl+c, space, or wait (send nothing: the user holds the Mode button of a Catalyst). The user "
                            "always confirms: it stops a running device. See recovery_procedure for the next steps."),
             schema({{QStringLiteral("session"), session},
                     {QStringLiteral("method"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                            {QStringLiteral("enum"), QJsonArray{QStringLiteral("break"), QStringLiteral("esc"),
                                                                                                QStringLiteral("ctrl+^"),
                                                                                                QStringLiteral("enter"), QStringLiteral("ctrl+b"),
                                                                                                QStringLiteral("ctrl+c"), QStringLiteral("space"),
                                                                                                QStringLiteral("wait")}}}},
                     {QStringLiteral("until"), prop("string", QStringLiteral("Optional regex (case-insensitive) of the prompt to "
                                                                             "wait for; default: the usual boot loader prompts."))},
                     {QStringLiteral("timeout_seconds"), prop("number", QStringLiteral("Default 120, max 300."))}},
                    {QStringLiteral("session")})),
        tool("recovery_procedure",
             QStringLiteral("Step-by-step password recovery / factory reset procedures for network devices (Cisco ISR "
                            "routers, Catalyst 2960/3560/9000, Catalyst 1200/1300 and CBS...). Without id: the list. With "
                            "id: the steps, the exact commands and what the device shows. Commands with <placeholders> "
                            "are typed by the user."),
             schema({{QStringLiteral("id"), prop("string", QStringLiteral("Procedure id from the list."))}}, {})),
    };
}

bool hasControl(const QString &text) {
    for (QChar c : text) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7F || c.category() == QChar::Other_Format) return true;
    }
    return false;
}

constexpr int MaxSessionsAtOnce = 20;
constexpr int MaxOpenAtOnce = 8;
constexpr int MaxNotesChars = 32 * 1024;

// Why a command line may not be sent (empty when it may).
QString commandError(const QString &text) {
    if (text.size() > MaxLineLength) return QStringLiteral("Command too long.");
    if (hasControl(text)) return QStringLiteral("One line per command, without control characters.");
    if (containsSecret(text)) {
        return QStringLiteral("\"%1\" contains a password or a secret: give the user the exact command with a "
                              "<placeholder> to type.").arg(maskSecrets(text).left(80));
    }
    return {};
}

const QString &instructions() {
    static const QString text = QStringLiteral(
        "FastShell is the user's terminal (serial consoles, SSH, Telnet) for network and system administration.\n"
        "Work like a careful senior network engineer:\n"
        "1. Context: call notes (action=read) first. Reach devices with connect name=\"<saved session>\" (words of "
        "the name in any order, like \"a41 sw3\", or the IP are enough; names=[...], folder=\"...\" or "
        "search=\"10.1.4.0/24\" for several, side by side): it reuses an open tab, reconnects a closed one or opens "
        "the saved session, logs in with the vault when the user allowed it, and returns the session id once the "
        "prompt is ready, with what you know about the device (address, system, folder, your notes about it). "
        "Every tool takes session=\"<device name or IP>\" as well as an id: FastShell finds the pane, or connects the "
        "device first; a pane disconnected by an idle timeout is reconnected and logged in by itself before the "
        "command, so never stop at \"disconnected\" or \"Unknown session\": give the device name. --More-- pages are "
        "answered by FastShell. list_sessions shows the open terminals and their state; list_saved_sessions "
        "filter=\"...\" finds devices among many (without a filter it may only list the folders).\n"
        "2. Inspect before acting: show commands with run_commands (several per call). To look at several devices, "
        "use run_on_sessions once instead of one call per device, and compare the results (versions, VLANs, "
        "neighbours, errors). When the CLI syntax is unknown (FS KT-NOS, FSOS, Cisco...), use help with a partial "
        "command instead of guessing. Use filter to keep long outputs short.\n"
        "3. Plan: before changing anything, tell the user the plan in a few lines (which devices, which commands, "
        "in which order, how to roll back). Change the devices farthest from you first and never cut the link "
        "you are connected through (uplink, management VLAN/interface). Ask before disruptive changes (reload, "
        "erase, shutdown of uplinks).\n"
        "4. Apply with run_commands or run_on_sessions (it stops at the first error), then verify by reading the "
        "configuration and the state back on every device touched. Save only when the user wants. enable, su or "
        "sudo inside a batch: FastShell answers their password prompt itself when the pane has a vault account "
        "Claude may use.\n"
        "5. Remember: add short useful facts with notes (action=add): device roles, topology, quirks, changes.\n"
        "A result ends with [state: ...] when the terminal is not at a command prompt (login, password, question, "
        "pager, disconnected), followed by the next step to take: follow it instead of polling. "
        "Passwords are never shown and never typed by Claude: write the exact commands with <placeholders> for "
        "the user. At a login or password prompt, call vault_login (FastShell types the account from the user's "
        "vault, or asks the user which one), or wait_for_user when the user types it. state=login_refused: the "
        "device refused the vault account; FastShell will not type it again there, so never retry it: ask the "
        "user to log in or to choose another account (vault_accounts finds one). A disconnected pane: connect "
        "session=<id>. To send a file (firmware) from the "
        "PC to a device, use file_server. Serial consoles: when the output is GARBLED, call serial action=detect "
        "(9600 for Cisco IOS, 115200 for Catalyst 1200/1300); to wait for a boot or a reload, use wait_for "
        "instead of polling. Lost password or factory reset: read recovery_procedure, then "
        "boot_interrupt while the user power-cycles the device.");
    return text;
}

QJsonObject initializeResult(const QJsonObject &params) {
    const QString asked = params.value(QStringLiteral("protocolVersion")).toString();
    static const QStringList known{QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"), QStringLiteral("2025-03-26"),
                                   QStringLiteral("2024-11-05")};
    return {{QStringLiteral("protocolVersion"), known.contains(asked) ? asked : known.at(1)},
            {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
            {QStringLiteral("serverInfo"),
             QJsonObject{{QStringLiteral("name"), QStringLiteral("fastshell")},
                         {QStringLiteral("version"), QStringLiteral(FASTSHELL_MCP_VERSION_TEXT)}}},
            {QStringLiteral("instructions"), instructions()}};
}

QString kindTarget(const SavedSession &s) {
    return s.target.isEmpty() ? s.kind : s.kind + QLatin1Char(' ') + s.target;
}

QList<search::Item> savedItems(const QList<SavedSession> &saved) {
    QList<search::Item> items;
    items.reserve(saved.size());
    for (const SavedSession &s : saved) items.append({s.name, s.folder, s.target, s.os, s.kind});
    return items;
}

// The folder asked names this folder or one of its parents: whole folder
// names, one after the other ("A41", "Switches/A41", "EMFNet/Switches").
bool folderMatches(const QString &folder, const QString &wanted) {
    const QStringList have = folder.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const QStringList want = wanted.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (want.isEmpty()) return true;
    for (qsizetype start = 0; start + want.size() <= have.size(); ++start) {
        bool ok = true;
        for (qsizetype k = 0; k < want.size() && ok; ++k) {
            ok = have.at(start + k).trimmed().compare(want.at(k).trimmed(), Qt::CaseInsensitive) == 0;
        }
        if (ok) return true;
    }
    return false;
}

QString folderLabel(const QString &folder) {
    return folder.isEmpty() ? QStringLiteral("(no folder)") : folder;
}

QString rtrimmed(QString s) {
    while (!s.isEmpty() && s.back().isSpace()) s.chop(1);
    return s;
}

}  // namespace

QString accessName(Access access) {
    switch (access) {
    case Access::Hidden: return QStringLiteral("hidden");
    case Access::ReadOnly: return QStringLiteral("read_only");
    case Access::Ask: return QStringLiteral("ask");
    case Access::Full: return QStringLiteral("full");
    }
    return {};
}

bool isPasswordPrompt(const QString &line) {
    return passwordPattern().match(line).hasMatch();
}

bool isUserPrompt(const QString &line) {
    const QString l = line.trimmed();
    if (l.isEmpty() || l.size() > 80) return false;
    // Anchored at the end, so "Last login: Tue Nov 24..." does not match.
    static const QRegularExpression re(QStringLiteral(R"((login as|user ?name|login|user|utilisateur|identifiant)\s*:$)"),
                                       QRegularExpression::CaseInsensitiveOption);
    return re.match(l).hasMatch() && !isPasswordPrompt(l);
}

bool isElevationCommand(const QString &command) {
    static const QRegularExpression re(QStringLiteral(R"(^((en|ena|enab|enabl|enable)(\s+\d{1,2})?|su(\s+-)?(\s+[\w.-]+)?|sudo(\s.*)?)$)"),
                                       QRegularExpression::CaseInsensitiveOption);
    return re.match(command.trimmed()).hasMatch();
}

bool isLoginRefused(const QString &line) {
    static const QRegularExpression re(
        QStringLiteral(R"(access denied|permission denied|authentication fail|authorization fail|login incorrect|)"
                       R"(login invalid|login fail|%\s*bad (password|secret)|(incorrect|wrong|invalid) password|)"
                       R"(sorry, try again|too many authentication failures|password incorrect|)"
                       R"((invalid|incorrect|wrong|bad) (user ?name|username|login|credentials)|)"
                       R"((user ?name|username) or password (is )?(incorrect|wrong|invalid|error)|)"
                       R"(radius (server )?(reject|refused))"),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(line).hasMatch();
}

LoginResult loginResult(const QStringList &since, bool running) {
    if (since.isEmpty()) return running ? LoginResult::Pending : LoginResult::Refused;
    const QString last = since.last().trimmed();
    // A command prompt last: logged in (a banner may say "access" or "denied").
    if (isCommandPrompt(last) && !isUserPrompt(last)) return LoginResult::Accepted;
    bool password = false;  // a password prompt was answered
    for (qsizetype i = 0; i < since.size(); ++i) {
        const QString l = since.at(i).trimmed();
        if (isLoginRefused(l)) return LoginResult::Refused;
        if (isPasswordPrompt(l)) {
            if (password) return LoginResult::Refused;  // asked again
            password = true;
        } else if (isUserPrompt(l) && i > 0 && password) {
            return LoginResult::Refused;  // back to "Username:" / "login as:"
        }
    }
    // The connection closed during the login: counted as a refusal (FS and
    // Cisco close it after too many failures).
    return running ? LoginResult::Pending : LoginResult::Refused;
}

QString deviceKey(const QString &target, const QString &saved, int id) {
    if (!target.trimmed().isEmpty()) return target.trimmed().toLower();
    if (!saved.trimmed().isEmpty()) return QStringLiteral("saved:") + saved.trimmed().toLower();
    return QStringLiteral("pane:%1").arg(id);
}

QString stateName(State state) {
    switch (state) {
    case State::Ready: return QStringLiteral("ready");
    case State::Busy: return QStringLiteral("busy");
    case State::Login: return QStringLiteral("login");
    case State::Password: return QStringLiteral("password");
    case State::Confirm: return QStringLiteral("question");
    case State::Pager: return QStringLiteral("pager");
    case State::Disconnected: return QStringLiteral("disconnected");
    }
    return {};
}

Status terminalStatus(const QStringList &tail, bool running) {
    Status s;
    const QString cursor = tail.isEmpty() ? QString() : tail.last();
    const QString t = cursor.trimmed();
    s.prompt = maskSecrets(t).left(120);
    for (qsizetype i = std::max<qsizetype>(0, tail.size() - 4); i < tail.size(); ++i) {
        s.refused = s.refused || isLoginRefused(tail.at(i));
    }
    // "Proceed with reload? [confirm]", "Destination filename [startup-config]?",
    // "Continue? (y/n)", "Are you sure you want to continue connecting (yes/no/[fingerprint])?"
    static const QRegularExpression question(
        QStringLiteral(R"((\[confirm\]|\[[^\]]{0,60}\]\s*\?|\((y|yes)\s*/\s*(n|no)[^)]*\)|\[(y|yes)\s*/\s*(n|no)\]|)"
                       R"(\?\s*\[[yn]\])\s*[:?]?$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (!running) {
        s.state = State::Disconnected;
    } else if (isPasswordPrompt(t)) {
        s.state = State::Password;
    } else if (isUserPrompt(t)) {
        s.state = State::Login;
    } else if (endsWithPager(t)) {
        s.state = State::Pager;
    } else if (question.match(t).hasMatch()) {
        s.state = State::Confirm;
    } else if (isCommandPrompt(t)) {
        s.state = State::Ready;
        if (t.contains(QLatin1String("(config"), Qt::CaseInsensitive)) s.mode = QStringLiteral("config");
        else if (t.startsWith(QLatin1String("PS ")) || t.endsWith(QLatin1Char('$'))) s.mode = QStringLiteral("shell");
        else if (t.endsWith(QLatin1Char('#'))) s.mode = QStringLiteral("privileged");
        else if (t.endsWith(QLatin1Char('>'))) s.mode = QStringLiteral("user");
        else s.mode = QStringLiteral("shell");
    } else {
        s.state = State::Busy;
    }
    if (s.state == State::Ready || s.state == State::Busy) s.refused = false;  // an old refusal
    return s;
}

bool Host::isRunning(int id) const {
    for (const SessionInfo &s : sessions()) {
        if (s.id == id) return s.running;
    }
    return false;
}

bool isCommandPrompt(const QString &line) {
    static const QRegularExpression re(QStringLiteral(R"(^\S.{0,118}[#>$\]]\s?$)"));
    return re.match(line).hasMatch() && !isPasswordPrompt(line);
}

bool isErrorLine(const QString &line) {
    static const QRegularExpression re(
        QStringLiteral(R"(^\s*(%\s*(invalid|incomplete|ambiguous|unknown|unrecognized|error|bad|wrong|not supported)|unknown command|)"
                       R"(invalid (input|command|parameter|argument)|incomplete command|ambiguous command|error[: ]|)"
                       R"(syntax error|command (rejected|not found|failed)|unrecognized command)|is not recognized as|)"
                       R"(n'est pas reconnu|command not found$|commandnotfoundexception)"),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(line).hasMatch();
}

bool endsWithPager(const QString &line) {
    static const QRegularExpression re(QStringLiteral(R"(<?-{2,}\s*\(?\s*More\b[^-\n]{0,24}-{2,}>?\s*$)"),
                                       QRegularExpression::CaseInsensitiveOption);
    return line.size() < 400 && line.contains(QLatin1String("more"), Qt::CaseInsensitive) && re.match(line).hasMatch();
}

QString withoutPager(const QString &line) {
    static const QRegularExpression re(QStringLiteral(R"(\s*<?-{2,}\s*\(?\s*More\b[^-\n]{0,24}-{2,}>?)"),
                                       QRegularExpression::CaseInsensitiveOption);
    if (!line.contains(QLatin1String("more"), Qt::CaseInsensitive)) return line;
    QString out = line;
    out.remove(re);
    return out;
}

bool isLogLine(const QString &line) {
    static const QRegularExpression re(QStringLiteral(
        R"(^\s*\*?\s*((\w{3}\s+\d{1,2}|\d{1,2}-\w{3}-\d{4})\s+(\d{4}\s+)?\d{1,2}:\d{2}:\d{2}(\.\d+)?(\s+[A-Z]{3,4})?:?\s+)?)"
        R"(%[A-Z0-9][A-Z0-9_]*-([0-7]|[A-Z])-[A-Za-z0-9_]+:)"));
    return re.match(line).hasMatch();
}

QString maskSecrets(const QString &line) {
    QString result = line;
    QList<QRegularExpressionMatch> matches;
    for (auto it = secretPattern().globalMatch(line); it.hasNext();) matches << it.next();
    for (auto m = matches.crbegin(); m != matches.crend(); ++m) {  // from the end: offsets stay valid
        result.replace(m->capturedStart(4), m->capturedLength(4), QStringLiteral("********"));
    }
    return result;
}

bool containsSecret(const QString &text) {
    return maskSecrets(text) != text;
}

QByteArray namedKey(const QString &name, bool *ok) {
    *ok = true;
    const QString n = name.trimmed().toLower();
    static const QHash<QString, QByteArray> keys{
        {QStringLiteral("enter"), "\r"},        {QStringLiteral("return"), "\r"},     {QStringLiteral("tab"), "\t"},
        {QStringLiteral("space"), " "},         {QStringLiteral("esc"), "\x1b"},      {QStringLiteral("escape"), "\x1b"},
        {QStringLiteral("backspace"), "\x7f"},  {QStringLiteral("delete"), "\x1b[3~"}, {QStringLiteral("up"), "\x1b[A"},
        {QStringLiteral("down"), "\x1b[B"},     {QStringLiteral("right"), "\x1b[C"},  {QStringLiteral("left"), "\x1b[D"},
        {QStringLiteral("home"), "\x1b[H"},     {QStringLiteral("end"), "\x1b[F"},    {QStringLiteral("pageup"), "\x1b[5~"},
        {QStringLiteral("pagedown"), "\x1b[6~"}};
    if (auto it = keys.constFind(n); it != keys.cend()) return *it;
    static const QRegularExpression ctrl(QStringLiteral(R"(^(ctrl|control|c)[+-]([a-z\[\]\\^_])$)"));
    if (const auto m = ctrl.match(n); m.hasMatch()) {
        const char c = m.captured(2).at(0).toLatin1();
        return QByteArray(1, char(c >= 'a' && c <= 'z' ? c - 'a' + 1 : (c - 0x40) & 0x1F));
    }
    *ok = false;
    return {};
}

QString formatOutput(const QStringList &input, const Format &format) {
    QStringList lines;
    lines.reserve(input.size());
    const QString command = format.command.trimmed();
    bool first = true;
    int logs = 0;
    for (qsizetype n = 0; n < input.size(); ++n) {
        const QString &raw = input.at(n);
        // Console messages in the middle of an output (never the prompt line).
        if (format.hideLogs && n + 1 < input.size() && isLogLine(raw)) {
            ++logs;
            continue;
        }
        QString line = maskSecrets(withoutPager(raw));
        while (!line.isEmpty() && line.back().isSpace()) line.chop(1);
        if (first && !command.isEmpty() && line.endsWith(command)) {  // the echoed command
            first = false;
            continue;
        }
        if (!line.isEmpty()) first = false;
        const QString t = line.trimmed();
        if (t == QLatin1String("!") || t == QLatin1String("#")) continue;  // config filler
        if (t.isEmpty() && (lines.isEmpty() || lines.last().isEmpty())) continue;
        lines << (t.isEmpty() ? QString() : line);
    }
    while (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
    if (logs > 0) {
        const QString note = QStringLiteral("[%1 console log message(s) hidden: logs=true to see them]").arg(logs);
        if (lines.isEmpty()) lines << note;
        else lines.insert(lines.size() - 1, note);  // before the prompt
    }

    if (!format.filter.isEmpty()) {
        const QRegularExpression re(format.filter, QRegularExpression::CaseInsensitiveOption);
        QStringList kept;
        for (qsizetype i = 0; i < lines.size(); ++i) {
            if (re.match(lines.at(i)).hasMatch() || i == lines.size() - 1) kept << lines.at(i);  // + the prompt
        }
        lines = kept;
    }

    qsizetype total = 0;
    for (const QString &l : lines) total += l.size() + 1;
    if (total <= format.maxChars) return lines.join(QLatin1Char('\n'));
    // Too long: the start and the end, with a note in the middle.
    QStringList head, tail;
    qsizetype size = 0;
    qsizetype i = 0;
    for (; i < lines.size() && size + lines.at(i).size() < format.maxChars * 6 / 10; ++i) {
        size += lines.at(i).size() + 1;
        head << lines.at(i);
    }
    qsizetype j = lines.size() - 1;
    for (; j > i && size + lines.at(j).size() < format.maxChars; --j) {
        size += lines.at(j).size() + 1;
        tail.prepend(lines.at(j));
    }
    head << QStringLiteral("[... %1 lines cut: use filter, or read_output with more lines ...]").arg(j - i + 1);
    return (head + tail).join(QLatin1Char('\n'));
}

// --- protocol -----------------------------------------------------------------

struct Protocol::Wait {
    int session = 0;
    std::int64_t start = 0;
    std::uint64_t revision = 0;
    std::uint64_t lastRevision = 0;
    qint64 started = 0;
    qint64 lastChange = 0;
    int waitMs = 0;
    bool untilPromptGone = false;
    bool startedAtPassword = false;  // wait_for_user started at a password prompt
    QRegularExpression until;        // wait_for: text to wait for (invalid = none)
    std::uint64_t pagerRevision = 0; // the screen when FastShell last answered a --More--
    int pages = 0;
    std::function<void(const QString &, const QStringList &, bool)> done;
};

Protocol::Protocol(Host *host) : m_host(host), m_context(std::make_unique<QObject>()) {}
Protocol::~Protocol() = default;

void Protocol::handle(const QJsonObject &message, const Reply &reply) {
    const QString method = message.value(QStringLiteral("method")).toString();
    if (!message.contains(QStringLiteral("id"))) {  // notification
        reply({});
        return;
    }
    const QJsonValue id = message.value(QStringLiteral("id"));
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();
    if (method == QLatin1String("initialize")) {
        reply(response(id, initializeResult(params)));
    } else if (method == QLatin1String("ping")) {
        reply(response(id, {}));
    } else if (method == QLatin1String("tools/list")) {
        reply(response(id, {{QStringLiteral("tools"), toolList()}}));
    } else if (method == QLatin1String("tools/call")) {
        m_host->activity();
        callTool(params.value(QStringLiteral("name")).toString(), params.value(QStringLiteral("arguments")).toObject(),
                 [reply, id](const QJsonObject &result) { reply(response(id, result)); });
    } else {
        reply(errorResponse(id, -32601, QStringLiteral("Method not found")));
    }
}

bool Protocol::atPasswordPrompt(int session) const {
    Text t;
    return m_host->text(session, -1, 1, t) && !t.lines.isEmpty() && isPasswordPrompt(t.lines.last());
}

void Protocol::callTool(const QString &name, const QJsonObject &args, const Done &done) {
    // --- tools without a session ---
    if (name == QLatin1String("list_sessions")) {
        QStringList out;
        for (const SessionInfo &s : m_host->sessions()) {
            if (s.access == Access::Hidden) continue;
            Text t;
            QString prompt;
            if (m_host->text(s.id, -1, 4, t) && !t.lines.isEmpty()) prompt = maskSecrets(t.lines.last()).trimmed();
            const Status st = terminalStatus(t.lines, s.running);
            const bool refusedHere = (st.state == State::Login || st.state == State::Password) &&
                                     refusedNow(s, st);
            QString line = QStringLiteral("%1 %2 \"%3\" access=%4 state=%5")
                               .arg(s.id)
                               .arg(s.kind, s.title, accessName(s.access),
                                    refusedHere ? QStringLiteral("login_refused") : stateName(st.state));
            if (!st.mode.isEmpty()) line += QLatin1Char('/') + st.mode;
            if (!prompt.isEmpty() && s.running) line += QStringLiteral(" prompt=\"%1\"").arg(prompt.left(80));
            if (!s.target.isEmpty() && !s.title.contains(s.target)) line += QStringLiteral(" host=%1").arg(s.target);
            if (!s.os.isEmpty()) line += QStringLiteral(" os=%1").arg(s.os);
            if (!s.vault.isEmpty()) line += QStringLiteral(" vault=\"%1\"").arg(s.vault);
            if (!s.vaultRefused.isEmpty()) line += QStringLiteral(" vault_refused=\"%1\"").arg(s.vaultRefused);
            if (const int failed = recentFailures(deviceKey(s.target, s.saved, s.id)); failed > 0) {
                line += QStringLiteral(" failed_logins=%1/%2").arg(failed).arg(maxLoginFailures);
            }
            if (!s.detail.isEmpty()) line += QStringLiteral(" line=\"%1\"").arg(s.detail);
            if (s.kind == QLatin1String("serial") && serialtools::looksGarbled(prompt)) line += QStringLiteral(" GARBLED");
            out << line;
        }
        done(toolText(out.isEmpty() ? QStringLiteral("No terminal is shared with Claude in FastShell. Use connect "
                                                     "name=\"<saved session>\" to open one.")
                                    : QStringLiteral("id type \"title\" access state prompt\n") + out.join(QLatin1Char('\n'))));
        return;
    }
    if (name == QLatin1String("list_saved_sessions")) {
        done(listSaved(args));
        return;
    }
    if (name == QLatin1String("open_session")) {
        const QString target = args.value(QStringLiteral("name")).toString();
        m_host->openSaved(target, [done](int id, const QString &error) {
            if (id <= 0) done(toolError(error));
            else done(toolText(QStringLiteral("Opened: session %1. Use read_output with new_only=true to follow the login.").arg(id)));
        });
        return;
    }

    if (name == QLatin1String("open_sessions")) {
        QStringList names;
        for (const QJsonValue &v : args.value(QStringLiteral("names")).toArray()) {
            const QString n = v.toString().trimmed();
            if (!n.isEmpty() && !names.contains(n, Qt::CaseInsensitive)) names << n;
        }
        if (names.isEmpty() || names.size() > MaxOpenAtOnce) {
            return done(toolError(QStringLiteral("Give between 1 and %1 saved session names.").arg(MaxOpenAtOnce)));
        }
        const bool sideBySide = args.value(QStringLiteral("side_by_side")).toBool(true);
        m_host->openSavedMany(names, sideBySide, [done, names](const QList<int> &ids, const QString &error) {
            QStringList lines;
            bool any = false;
            for (qsizetype i = 0; i < names.size(); ++i) {
                const int id = i < ids.size() ? ids.at(i) : 0;
                any = any || id > 0;
                lines << (id > 0 ? QStringLiteral("\"%1\": session %2").arg(names.at(i)).arg(id)
                                 : QStringLiteral("\"%1\": not opened").arg(names.at(i)));
            }
            if (!any) return done(toolError(error.isEmpty() ? lines.join(QLatin1Char('\n')) : error));
            QString out = lines.join(QLatin1Char('\n'));
            if (!error.isEmpty()) out += QLatin1Char('\n') + error;
            done(toolText(out + QStringLiteral("\nFollow the logins with read_output new_only=true, or run_on_sessions.")));
        });
        return;
    }
    if (name == QLatin1String("run_on_sessions")) {
        runOnSessions(args, done);
        return;
    }
    if (name == QLatin1String("connect")) {
        connectTool(args, done);
        return;
    }
    if (name == QLatin1String("notes")) {
        notesTool(args, done);
        return;
    }
    if (name == QLatin1String("vault_accounts")) {
        done(vaultAccountsTool(args));
        return;
    }
    if (name == QLatin1String("file_server")) {
        const QString action = args.value(QStringLiteral("action")).toString();
        static const QStringList actions{QStringLiteral("status"), QStringLiteral("start"), QStringLiteral("stop"), QStringLiteral("wait")};
        if (!actions.contains(action)) {
            done(toolError(QStringLiteral("action must be status, start, stop or wait.")));
            return;
        }
        m_host->fileServer(action, args, [done](const QString &text, bool error) { done(error ? toolError(text) : toolText(text)); });
        return;
    }

    if (name == QLatin1String("recovery_procedure")) {
        const QString id = args.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) {
            QStringList out{QStringLiteral("id: name (models) - boot interruption")};
            for (const recovery::Procedure &p : recovery::procedures()) {
                out << QStringLiteral("%1: %2 (%3) - %4").arg(p.id, p.name, p.models, recovery::interruptName(p.interrupt));
            }
            return done(toolText(out.join(QLatin1Char('\n'))));
        }
        const recovery::Procedure *p = recovery::findProcedure(id);
        if (!p) return done(toolError(QStringLiteral("Unknown procedure \"%1\": call recovery_procedure without id.").arg(id.left(60))));
        return done(toolText(recovery::describe(*p)));
    }

    // --- tools on a session ---
    // session = an id, or the device (name, words, IP): an open pane of it, or
    // connect first.
    const QJsonValue sessionArg = args.value(QStringLiteral("session"));
    bool numeric = sessionArg.isDouble();
    int session = numeric ? sessionArg.toInt(-1) : sessionArg.toString().trimmed().toInt(&numeric);
    if (!numeric) {
        const QString device = sessionArg.toString().trimmed().left(200);
        if (device.isEmpty()) return done(toolError(QStringLiteral("Give session: an id from list_sessions, or the device name.")));
        QString error;
        const int found = paneNamed(device, &error);
        if (!error.isEmpty()) return done(toolError(error));
        QJsonObject again = args;
        if (found > 0) {
            again.insert(QStringLiteral("session"), found);
            return callTool(name, again, done);
        }
        // Not open: connect it (open, log in), then go on.
        return connectMany({{QStringLiteral("name"), device}}, 1, [this, name, again, done](const QList<int> &ready, const QString &report, bool) mutable {
            if (ready.isEmpty()) return done(toolError(report));
            again.insert(QStringLiteral("session"), ready.first());
            callTool(name, again, withNote(done, QStringLiteral("[connected: %1]").arg(report)));
        });
    }
    const QList<SessionInfo> all = m_host->sessions();
    const auto info = std::find_if(all.cbegin(), all.cend(), [session](const SessionInfo &s) { return s.id == session; });
    if (info == all.cend() || info->access == Access::Hidden) {
        QStringList open;
        for (const SessionInfo &s : all) {
            if (s.access == Access::Hidden) continue;
            open << QStringLiteral("%1 \"%2\"%3").arg(s.id).arg(s.saved.isEmpty() ? s.title : s.saved,
                                                         s.running ? QString() : QStringLiteral(" (disconnected)"));
        }
        done(toolError(QStringLiteral("Unknown session %1 (closed, or FastShell restarted). Open now: %2. Give session=\"<device "
                                      "name>\" instead of an id: FastShell finds or connects it.")
                           .arg(session)
                           .arg(open.isEmpty() ? QStringLiteral("none") : open.mid(0, 20).join(QStringLiteral(", ")))));
        return;
    }
    // A disconnected pane (idle timeout of the device, reload...): reconnected and
    // logged in before the command, once.
    static const QStringList reconnectFirst{QStringLiteral("run_commands"), QStringLiteral("send_line"), QStringLiteral("help"),
                                            QStringLiteral("send_keys")};
    if (!info->running && reconnectFirst.contains(name) && !args.value(QStringLiteral("_reconnected")).toBool() &&
        info->access != Access::ReadOnly) {
        return connectMany({{QStringLiteral("session"), session}}, 1, [this, name, args, done](const QList<int> &ready, const QString &report, bool) {
            if (ready.isEmpty()) return done(toolError(report));
            QJsonObject again = args;
            again.insert(QStringLiteral("_reconnected"), true);
            callTool(name, again, withNote(done, QStringLiteral("[reconnected: %1]").arg(report)));
        });
    }
    Format format;
    format.filter = args.value(QStringLiteral("filter")).toString();
    if (!format.filter.isEmpty() && !QRegularExpression(format.filter).isValid()) {
        done(toolError(QStringLiteral("Invalid filter regex.")));
        return;
    }

    if (name == QLatin1String("read_output")) {
        const int count = std::clamp(args.value(QStringLiteral("lines")).toInt(40), 1, MaxReadLines);
        std::int64_t from = -1;
        if (args.value(QStringLiteral("new_only")).toBool() && m_seen.contains(session)) from = m_seen.value(session);
        Text t;
        if (!m_host->text(session, from, from < 0 ? count : MaxReadLines, t)) {
            done(toolError(QStringLiteral("This session is closed.")));
            return;
        }
        if (from >= 0 && from > t.cursorLine) m_host->text(session, -1, count, t);  // screen cleared
        m_seen.insert(session, t.cursorLine);
        QString out = formatOutput(t.lines, format);
        if (from >= 0 && t.lines.size() <= 1) out = QStringLiteral("[Nothing new.] ") + out;
        if (const QString note = stateNote(session); !note.isEmpty()) out += QLatin1Char('\n') + note;
        if (info->kind == QLatin1String("serial") && serialtools::looksGarbled(t.lines.mid(std::max<qsizetype>(0, t.lines.size() - 4)).join(QLatin1Char(' ')))) {
            out += QStringLiteral("\n[GARBLED: wrong serial speed? Call serial action=detect.]");
        }
        done(toolText(out));
        return;
    }

    if (name == QLatin1String("wait_for")) {
        const QString until = args.value(QStringLiteral("until")).toString();
        const QRegularExpression re(until, QRegularExpression::CaseInsensitiveOption);
        if (until.isEmpty() || until.size() > 200 || !re.isValid()) return done(toolError(QStringLiteral("Give a valid until regex.")));
        const int waitMs = int(std::clamp(args.value(QStringLiteral("timeout_seconds")).toDouble(180), 1.0, 900.0) * 1000);
        waitFor(session, re, waitMs, [done, format](const QString &error, const QStringList &lines, bool finished) {
            if (!error.isEmpty()) return done(toolError(error));
            QString out = formatOutput(lines, format);
            if (!finished) return done(toolError(QStringLiteral("[Not seen before the timeout.]\n") + out));
            done(toolText(out));
        });
        return;
    }

    if (name == QLatin1String("vault_login")) {
        if (!info->running) return done(toolError(nextStep(*info, status(session))));
        if (info->access == Access::ReadOnly) {
            return done(toolError(QStringLiteral("This session is read only for Claude: call wait_for_user so that the "
                                                 "user logs in.")));
        }
        const Status st = status(session);
        if (st.state != State::Login && st.state != State::Password) {
            return done(toolError(QStringLiteral("No login or password prompt in this terminal (state=%1, prompt \"%2\").")
                                      .arg(stateName(st.state), st.prompt.left(80))));
        }
        const QString device = deviceKey(info->target, info->saved, session);
        if (const QString why = loginBlocked(device); !why.isEmpty()) {
            m_host->attention(session, QStringLiteral("log in to this device yourself (FastShell stopped after failed logins)"));
            return done(toolError(QStringLiteral("state=login_blocked ") + why));
        }
        QString error;
        const QString account = resolveAccount(args.value(QStringLiteral("account")).toString().trimmed().left(100), &error);
        if (!error.isEmpty()) return done(toolError(error));
        // With the allowed account of this pane, FastShell types it at once (after
        // the confirmation of an "ask" pane); otherwise the user picks one in a window.
        const bool direct = !info->vault.isEmpty() && (account.isEmpty() || account.compare(info->vault, Qt::CaseInsensitive) == 0);
        // The device refused this account (now, or remembered from before): never typed
        // again by itself. The user logs in, or picks another account.
        if (direct && refusedNow(*info, st)) {
            m_host->attention(session, QStringLiteral("log in to this device: the vault account \"%1\" was refused").arg(info->vault));
            return done(toolError(QStringLiteral("state=login_refused ") + refusedText(*info, info->vault)));
        }
        auto go = [this, session, account, done](bool ok) {
            if (!ok) return done(toolError(QStringLiteral("The user refused.")));
            Text mark;
            m_host->text(session, -1, 1, mark);
            m_host->vaultLogin(session, account, [this, session, account, mark, done](const QString &message, bool error) {
                if (error) return done(toolError(message));
                watchLogin(session, mark.cursorLine, account);
                // Show where the login went: the prompt, or a refusal.
                awaitLogin(session, loginAnswerMs, [this, session, message, mark, done](LoginResult result) {
                    Text t;
                    m_host->text(session, mark.cursorLine, 40, t);
                    QString out = message + QLatin1Char('\n') + formatOutput(t.lines.mid(std::max<qsizetype>(0, t.lines.size() - 6)), {});
                    if (result == LoginResult::Refused) {
                        return done(toolError(out + QStringLiteral("\nstate=login_refused ") + refusedText(sessionInfo(session), QString())));
                    }
                    if (const QString note = stateNote(session); !note.isEmpty()) out += QLatin1Char('\n') + note;
                    done(toolText(out));
                });
            });
        };
        if (direct && info->access == Access::Ask) {
            m_host->approve(session, QStringLiteral("[Log in with the vault account \"%1\"]").arg(info->vault), go);
        } else {
            go(true);
        }
        return;
    }

    const bool writes = name == QLatin1String("send_line") || name == QLatin1String("run_commands") ||
                        name == QLatin1String("send_keys") || name == QLatin1String("help") ||
                        name == QLatin1String("wait_for_user") || name == QLatin1String("boot_interrupt") ||
                        name == QLatin1String("serial");
    if (!writes) {
        done(toolError(QStringLiteral("Unknown tool %1.").arg(name)));
        return;
    }
    if (!info->running) {
        done(toolError(nextStep(*info, status(session))));
        return;
    }

    if (name == QLatin1String("wait_for_user")) {
        const int waitMs = int(std::clamp(args.value(QStringLiteral("timeout_seconds")).toDouble(180), 1.0, 900.0) * 1000);
        QString message = args.value(QStringLiteral("message")).toString().left(200);
        if (message.isEmpty()) message = QStringLiteral("Claude is waiting for you to type in this console.");
        const QString until = args.value(QStringLiteral("until")).toString();
        const QRegularExpression re(until, QRegularExpression::CaseInsensitiveOption);
        if (until.size() > 200 || (!until.isEmpty() && !re.isValid())) return done(toolError(QStringLiteral("Invalid until regex.")));
        m_host->attention(session, message);
        auto finish = [this, session, done, format](const QString &error, const QStringList &lines, bool finished) {
            if (!error.isEmpty()) return done(toolError(error));
            QString out = formatOutput(lines, format);
            if (!finished) out = QStringLiteral("[The user has not answered yet.]\n") + out;
            if (const QString note = stateNote(session); !note.isEmpty()) out += QLatin1Char('\n') + note;
            done(toolText(out));
        };
        if (!until.isEmpty()) waitFor(session, re, waitMs, finish);
        else sendAndWait(session, {}, waitMs, true, finish);
        return;
    }

    if (info->access == Access::ReadOnly) {
        done(toolError(QStringLiteral("This session is read only for Claude (the user can change it: right click on "
                                      "the tab > Claude access).")));
        return;
    }
    if (name == QLatin1String("serial")) {
        if (info->kind != QLatin1String("serial")) return done(toolError(QStringLiteral("Not a serial console.")));
        const QString action = args.value(QStringLiteral("action")).toString();
        if (action == QLatin1String("status")) return serialTool(session, args, done);
        auto go = [this, session, args, done](bool ok) {
            if (!ok) return done(toolError(QStringLiteral("The user refused.")));
            serialTool(session, args, done);
        };
        const QString what = action == QLatin1String("set")
                                 ? QStringLiteral("[Serial speed: %1]").arg(args.value(QStringLiteral("baud_rate")).toInt())
                                 : QStringLiteral("[Detect the serial speed: tries 9600, 115200... with Enter at each]");
        if (info->access == Access::Ask) m_host->approve(session, what, go);
        else go(true);
        return;
    }

    const bool password = atPasswordPrompt(session);
    const double defaultWait = name == QLatin1String("send_keys") ? 1 : 10;
    const int waitMs = int(std::clamp(args.value(QStringLiteral("wait_seconds")).toDouble(defaultWait), 0.0, 120.0) * 1000);
    const auto checkLine = commandError;
    const QString passwordError = QStringLiteral("The device is asking for a password. ") + nextStep(*info, status(session));

    if (name == QLatin1String("help")) {
        const QString text = args.value(QStringLiteral("text")).toString();
        if (const QString e = checkLine(text); !e.isEmpty()) return done(toolError(e));
        if (password) return done(toolError(passwordError));
        // Harmless (no Enter): not confirmed in "ask" mode.
        Text before;
        if (!m_host->text(session, -1, 1, before) || before.lines.isEmpty()) {
            return done(toolError(QStringLiteral("This session is closed.")));
        }
        helpQuery(session, text, waitMs, [done](const QString &error, const QString &out, bool cleared) {
            if (!error.isEmpty()) return done(toolError(error));
            done(toolText(cleared ? out : out + QLatin1Char('\n') + notClearedWarning()));
        });
        return;
    }

    // A BREAK or a boot interruption stops a running device: always confirmed,
    // even with full access. Sent even at a password prompt (nothing is typed).
    const QString breakDenied = QStringLiteral("BREAK needs a serial console (this session is %1).").arg(info->kind);
    if (name == QLatin1String("boot_interrupt")) {
        recovery::Interrupt method = recovery::Interrupt::Break;
        const QString methodName = args.value(QStringLiteral("method")).toString(QStringLiteral("break"));
        if (!recovery::parseInterrupt(methodName, &method)) {
            return done(toolError(QStringLiteral("method must be break, ctrl+^, esc, enter, ctrl+b, ctrl+c, space or wait.")));
        }
        if (method == recovery::Interrupt::Break && info->kind != QLatin1String("serial")) return done(toolError(breakDenied));
        const QByteArray bytes = recovery::interruptBytes(method);
        if (password && !bytes.isEmpty() && !isLeaveKey(bytes)) return done(toolError(passwordError));
        const QString until = args.value(QStringLiteral("until")).toString();
        if (until.size() > 200 || (!until.isEmpty() && !QRegularExpression(until).isValid())) {
            return done(toolError(QStringLiteral("Invalid until regex.")));
        }
        const int timeoutMs = int(std::clamp(args.value(QStringLiteral("timeout_seconds")).toDouble(120), 1.0, 300.0) * 1000);
        const QString what =
            method == recovery::Interrupt::None
                ? QStringLiteral("Wait up to %1 s for the boot loader prompt (nothing is sent).").arg(timeoutMs / 1000)
                : QStringLiteral("Interrupt the boot: %1 every %2 s for up to %3 s, until the boot loader prompt. "
                                 "A running device stops: power-cycle it now.")
                      .arg(method == recovery::Interrupt::Break ? QStringLiteral("BREAK") : recovery::interruptName(method))
                      .arg(interruptIntervalMs / 1000.0)
                      .arg(timeoutMs / 1000);
        auto go = [this, session, method, until, timeoutMs, done](bool ok) {
            if (!ok) return done(toolError(QStringLiteral("The user refused.")));
            interruptBoot(session, int(method), until, timeoutMs, done);
        };
        if (method == recovery::Interrupt::None) go(true);
        else m_host->approve(session, what, go);
        return;
    }

    if (name == QLatin1String("send_keys")) {
        const QJsonArray keys = args.value(QStringLiteral("keys")).toArray();
        if (keys.isEmpty() || keys.size() > 64) return done(toolError(QStringLiteral("Give between 1 and 64 keys.")));
        const bool hasBreak = std::any_of(keys.cbegin(), keys.cend(), [](const QJsonValue &v) {
            return v.toString().trimmed().compare(QLatin1String("break"), Qt::CaseInsensitive) == 0;
        });
        if (hasBreak) {
            if (keys.size() != 1) return done(toolError(QStringLiteral("Send \"break\" alone.")));
            if (info->kind != QLatin1String("serial")) return done(toolError(breakDenied));
            m_host->approve(session, QStringLiteral("<BREAK> (a running device may stop)"), [this, session, waitMs, breakDenied, done](bool ok) {
                if (!ok) return done(toolError(QStringLiteral("The user refused.")));
                if (!m_host->sendBreak(session)) return done(toolError(breakDenied));
                sendAndWait(session, {}, std::max(waitMs, 500), false, [done](const QString &error, const QStringList &lines, bool) {
                    if (!error.isEmpty()) return done(toolError(error));
                    done(toolText(QStringLiteral("[BREAK sent]\n") + formatOutput(lines, {})));
                });
            });
            return;
        }
        QByteArray data;
        QStringList parts;
        for (const QJsonValue &v : keys) {
            const QString key = v.toString();
            bool named = false;
            const QByteArray bytes = namedKey(key, &named);
            if (named) {
                if (password && !isLeaveKey(bytes)) {
                    return done(toolError(QStringLiteral("Password prompt: only ctrl+c, ctrl+d, ctrl+z or esc. Call wait_for_user.")));
                }
                data += bytes;
                parts << QLatin1Char('<') + key.trimmed().toLower() + QLatin1Char('>');
            } else {
                if (key.isEmpty()) return done(toolError(QStringLiteral("Empty key.")));
                if (const QString e = checkLine(key); !e.isEmpty()) return done(toolError(e));
                if (password) return done(toolError(passwordError));
                data += key.toUtf8();
                parts << key;
            }
        }
        auto go = [this, session, data, waitMs, done](bool ok) {
            if (!ok) return done(toolError(QStringLiteral("The user refused.")));
            sendAndWait(session, data, waitMs, false, [this, session, done](const QString &error, const QStringList &lines, bool) {
                if (!error.isEmpty()) return done(toolError(error));
                QString out = formatOutput(lines, {});
                if (const QString note = stateNote(session); !note.isEmpty()) out += QLatin1Char('\n') + note;
                done(toolText(out));
            });
        };
        if (info->access == Access::Ask) m_host->approve(session, parts.join(QLatin1Char(' ')), go);
        else go(true);
        return;
    }

    // send_line / run_commands
    QStringList commands;
    if (name == QLatin1String("send_line")) {
        commands << args.value(QStringLiteral("text")).toString();
    } else {
        for (const QJsonValue &v : args.value(QStringLiteral("commands")).toArray()) commands << v.toString();
    }
    if (commands.isEmpty() || commands.size() > MaxCommands) {
        return done(toolError(QStringLiteral("Give between 1 and %1 commands.").arg(MaxCommands)));
    }
    for (const QString &c : commands) {
        if (const QString e = checkLine(c); !e.isEmpty()) return done(toolError(e));
    }
    if (password) return done(toolError(passwordError));
    const bool stopOnError = args.value(QStringLiteral("stop_on_error")).toBool(true);
    format.hideLogs = !args.value(QStringLiteral("logs")).toBool(false);
    auto go = [this, session, commands, waitMs, stopOnError, format, done](bool ok) {
        if (!ok) return done(toolError(QStringLiteral("The user refused.")));
        runCommands(session, commands, 0, waitMs, stopOnError, format, QString(), done);
    };
    if (info->access == Access::Ask) m_host->approve(session, commands.join(QLatin1Char('\n')), go);
    else go(true);
}

void Protocol::runOnSessions(const QJsonObject &args, const Done &done) {
    QList<int> ids;
    for (const QJsonValue &v : args.value(QStringLiteral("sessions")).toArray()) {
        const int id = v.toInt(-1);
        if (!ids.contains(id)) ids << id;
    }
    const bool bySaved = !args.value(QStringLiteral("names")).toArray().isEmpty() ||
                         !args.value(QStringLiteral("name")).toString().trimmed().isEmpty() ||
                         !args.value(QStringLiteral("folder")).toString().trimmed().isEmpty() ||
                         !args.value(QStringLiteral("search")).toString().trimmed().isEmpty();
    if (ids.size() > MaxSessionsAtOnce || (ids.isEmpty() && !bySaved)) {
        return done(toolError(QStringLiteral("Give between 1 and %1 session ids, or saved sessions (names, folder or search).")
                                  .arg(MaxSessionsAtOnce)));
    }
    if (!ids.isEmpty() && bySaved) return done(toolError(QStringLiteral("Give sessions or saved sessions, not both.")));
    // Check the commands before opening anything.
    QStringList commands;
    for (const QJsonValue &v : args.value(QStringLiteral("commands")).toArray()) commands << v.toString();
    if (commands.isEmpty() || commands.size() > MaxCommands) {
        return done(toolError(QStringLiteral("Give between 1 and %1 commands.").arg(MaxCommands)));
    }
    for (const QString &c : commands) {
        if (const QString e = commandError(c); !e.isEmpty()) return done(toolError(e));
    }
    if (const QString f = args.value(QStringLiteral("filter")).toString(); !f.isEmpty() && !QRegularExpression(f).isValid()) {
        return done(toolError(QStringLiteral("Invalid filter regex.")));
    }
    if (!bySaved) return runOnIds(ids, args, QString(), done);
    QJsonObject connectArgs = args;
    connectArgs.remove(QStringLiteral("session"));
    connectMany(connectArgs, MaxSessionsAtOnce, [this, args, done](const QList<int> &ready, const QString &report, bool error) {
        if (error || ready.isEmpty()) return done(toolError(report));
        runOnIds(ready, args, report + QStringLiteral("\n\n"), done);
    });
}

void Protocol::runOnIds(const QList<int> &ids, const QJsonObject &args, const QString &head, const Done &done) {
    QStringList commands;
    for (const QJsonValue &v : args.value(QStringLiteral("commands")).toArray()) commands << v.toString();
    if (commands.isEmpty() || commands.size() > MaxCommands) {
        return done(toolError(QStringLiteral("Give between 1 and %1 commands.").arg(MaxCommands)));
    }
    for (const QString &c : commands) {
        if (const QString e = commandError(c); !e.isEmpty()) return done(toolError(e));
    }
    Format format;
    format.filter = args.value(QStringLiteral("filter")).toString();
    if (!format.filter.isEmpty() && !QRegularExpression(format.filter).isValid()) {
        return done(toolError(QStringLiteral("Invalid filter regex.")));
    }
    // Each terminal gets its share of the output budget.
    format.maxChars = std::max(2000, 24000 / int(ids.size()));
    format.hideLogs = !args.value(QStringLiteral("logs")).toBool(false);
    const bool stopOnError = args.value(QStringLiteral("stop_on_error")).toBool(true);
    const int waitMs = int(std::clamp(args.value(QStringLiteral("wait_seconds")).toDouble(10), 0.0, 120.0) * 1000);

    const QList<SessionInfo> all = m_host->sessions();
    QList<int> ask;
    QStringList titles;
    for (int id : ids) {
        const auto info = std::find_if(all.cbegin(), all.cend(), [id](const SessionInfo &s) { return s.id == id; });
        if (info == all.cend() || info->access == Access::Hidden) {
            return done(toolError(head + QStringLiteral("Unknown session %1: call list_sessions.").arg(id)));
        }
        if (!info->running) {
            return done(toolError(head + QStringLiteral("Session %1 is disconnected: call connect session=%1 to reconnect it.").arg(id)));
        }
        if (info->access == Access::ReadOnly) {
            return done(toolError(head + QStringLiteral("Session %1 is read only for Claude.").arg(id)));
        }
        if (atPasswordPrompt(id)) {
            return done(toolError(head + QStringLiteral("Session %1 is asking for a password. %2").arg(id).arg(nextStep(*info, status(id)))));
        }
        if (info->access == Access::Ask) ask << id;
        titles << QStringLiteral("%1 \"%2\"").arg(id).arg(info->title);
    }

    auto go = [this, ids, titles, commands, waitMs, stopOnError, format, head, done](bool ok) {
        if (!ok) return done(toolError(head + QStringLiteral("The user refused.")));
        auto results = std::make_shared<QStringList>();
        results->resize(ids.size());
        auto left = std::make_shared<int>(int(ids.size()));
        for (qsizetype i = 0; i < ids.size(); ++i) {
            runCommands(ids.at(i), commands, 0, waitMs, stopOnError, format, QString(),
                        [i, titles, results, left, head, done](const QJsonObject &r) {
                            const QString text = r.value(QStringLiteral("content")).toArray().at(0).toObject()
                                                     .value(QStringLiteral("text")).toString();
                            (*results)[i] = QStringLiteral("=== %1%2 ===\n%3")
                                                .arg(titles.at(i), r.value(QStringLiteral("isError")).toBool()
                                                                       ? QStringLiteral(" (error)") : QString(),
                                                     text.trimmed());
                            if (--*left == 0) done(toolText(head + results->join(QStringLiteral("\n\n"))));
                        });
        }
    };
    if (ask.isEmpty()) {
        go(true);
    } else {
        QStringList askTitles;
        for (int id : ask) askTitles << titles.at(ids.indexOf(id));
        m_host->approveMany(ask, QStringLiteral("On %1:\n%2").arg(askTitles.join(QStringLiteral(", ")),
                                                                  commands.join(QLatin1Char('\n'))), go);
    }
}

void Protocol::notesTool(const QJsonObject &args, const Done &done) {
    const QString action = args.value(QStringLiteral("action")).toString();
    QStringList lines = m_host->notes().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (action == QLatin1String("read")) {
        if (lines.isEmpty()) return done(toolText(QStringLiteral("[No notes yet.]")));
        QStringList numbered;
        for (qsizetype i = 0; i < lines.size(); ++i) numbered << QStringLiteral("%1. %2").arg(i + 1).arg(maskSecrets(lines.at(i)));
        return done(toolText(numbered.join(QLatin1Char('\n'))));
    }
    if (action == QLatin1String("add")) {
        const QString text = args.value(QStringLiteral("text")).toString().simplified();
        if (text.isEmpty()) return done(toolError(QStringLiteral("Give the text to add.")));
        if (text.size() > MaxLineLength || hasControl(text)) return done(toolError(QStringLiteral("One short line.")));
        if (containsSecret(text)) return done(toolError(QStringLiteral("Notes never hold passwords or secrets.")));
        lines << QStringLiteral("%1  %2").arg(QDate::currentDate().toString(Qt::ISODate), text);
        while (lines.join(QLatin1Char('\n')).size() > MaxNotesChars && lines.size() > 1) lines.removeFirst();
        if (!m_host->setNotes(lines.join(QLatin1Char('\n')) + QLatin1Char('\n'))) {
            return done(toolError(QStringLiteral("Notes are not available.")));
        }
        return done(toolText(QStringLiteral("Added as line %1.").arg(lines.size())));
    }
    if (action == QLatin1String("remove")) {
        const int line = args.value(QStringLiteral("line")).toInt(0);
        if (line < 1 || line > lines.size()) return done(toolError(QStringLiteral("No line %1: call notes action=read.").arg(line)));
        const QString removed = lines.takeAt(line - 1);
        if (!m_host->setNotes(lines.isEmpty() ? QString() : lines.join(QLatin1Char('\n')) + QLatin1Char('\n'))) {
            return done(toolError(QStringLiteral("Notes are not available.")));
        }
        return done(toolText(QStringLiteral("Removed: %1").arg(maskSecrets(removed))));
    }
    done(toolError(QStringLiteral("action must be read, add or remove.")));
}

namespace {
void openNext(Host *host, const QStringList &names, const std::shared_ptr<QList<int>> &ids,
              const std::function<void(const QList<int> &, const QString &)> &done) {
    if (ids->size() >= names.size()) return done(*ids, QString());
    host->openSaved(names.at(ids->size()), [host, names, ids, done](int id, const QString &) {
        *ids << std::max(0, id);
        openNext(host, names, ids, done);
    });
}
}  // namespace

void Host::openSavedMany(const QStringList &names, bool /*sideBySide*/,
                         std::function<void(const QList<int> &, const QString &)> done) {
    // One after the other with openSaved (each may ask the user).
    openNext(this, names, std::make_shared<QList<int>>(), done);
}

void Protocol::serialTool(int session, const QJsonObject &args, const Done &done) {
    const QString action = args.value(QStringLiteral("action")).toString();
    const int current = m_host->serialBaud(session);
    if (current <= 0) return done(toolError(QStringLiteral("Not an open serial console.")));
    if (action == QLatin1String("status")) {
        for (const SessionInfo &s : m_host->sessions()) {
            if (s.id == session) return done(toolText(QStringLiteral("Serial line: %1").arg(s.detail.isEmpty() ? QString::number(current) : s.detail)));
        }
        return done(toolText(QStringLiteral("Serial speed: %1").arg(current)));
    }
    if (action == QLatin1String("set")) {
        const int baud = args.value(QStringLiteral("baud_rate")).toInt();
        if (baud < 1200 || baud > 921600) return done(toolError(QStringLiteral("baud_rate must be 1200 to 921600.")));
        if (!m_host->setSerialBaud(session, baud)) return done(toolError(QStringLiteral("The port refused %1 baud.").arg(baud)));
        // Wake the console up at the new speed and show what it says.
        sendAndWait(session, QByteArrayLiteral("\r"), 2000, false, [done, baud](const QString &error, const QStringList &lines, bool) {
            if (!error.isEmpty()) return done(toolError(error));
            const QString out = formatOutput(lines, {});
            QString text = QStringLiteral("[Serial speed now %1.]\n").arg(baud) + out;
            if (serialtools::looksGarbled(out)) text += QStringLiteral("\n[Still GARBLED: try serial action=detect.]");
            done(toolText(text));
        });
        return;
    }
    if (action != QLatin1String("detect")) return done(toolError(QStringLiteral("action must be status, set or detect.")));
    // Text after a mark: the line and column where the output was.
    auto mark = std::make_shared<std::pair<std::int64_t, qsizetype>>(0, 0);
    auto setMark = [this, session, mark] {
        Text t;
        if (m_host->text(session, -1, 1, t)) *mark = {t.cursorLine, t.lines.isEmpty() ? 0 : t.lines.last().size()};
    };
    auto since = [this, session, mark]() -> QString {
        Text t;
        if (!m_host->text(session, mark->first, 200, t) || t.lines.isEmpty()) return {};
        QStringList lines = t.lines;
        if (t.first == mark->first) lines.first() = lines.first().mid(mark->second);
        return lines.join(QLatin1Char('\n'));
    };
    QList<int> candidates = serialtools::commonBaudRates();
    candidates.removeAll(current);
    candidates.prepend(current);  // the current speed first: maybe the device was only asleep
    auto *detector = new serialtools::BaudDetector([this, session](int baud) { return m_host->setSerialBaud(session, baud); },
                                                   [this, session](const QByteArray &data) { return m_host->send(session, data); },
                                                   setMark, since, candidates, m_context.get());
    detector->listenMs = baudListenMs;
    QObject::connect(detector, &serialtools::BaudDetector::finished, m_context.get(),
                     [this, session, detector, current, done](int baud, const QString &report) {
                         detector->deleteLater();
                         Text t;
                         m_host->text(session, -1, 6, t);
                         m_seen.insert(session, t.cursorLine);
                         if (baud <= 0) {
                             m_host->setSerialBaud(session, current);
                             return done(toolError(QStringLiteral("[No speed gave a clear answer (%1). Back to %2. Check the "
                                                                  "cable and that the device is on.]").arg(report).arg(current)));
                         }
                         done(toolText(QStringLiteral("[Serial speed detected: %1 (%2).]\n").arg(baud).arg(report) +
                                       formatOutput(t.lines, {})));
                     });
    detector->start();
}

void Protocol::interruptBoot(int session, int methodValue, const QString &until, int timeoutMs, const Done &done) {
    const auto method = recovery::Interrupt(methodValue);
    Text before;
    if (!m_host->text(session, -1, 1, before)) return done(toolError(QStringLiteral("This session is closed.")));
    const std::int64_t start = before.cursorLine;
    const QByteArray bytes = recovery::interruptBytes(method);
    auto fire = [this, session, method, bytes]() -> bool {
        if (method == recovery::Interrupt::Break) return m_host->sendBreak(session);
        if (!bytes.isEmpty()) {
            // Never type at a password prompt (Esc / Ctrl+C only leave it).
            if (atPasswordPrompt(session) && !isLeaveKey(bytes)) return true;
            return m_host->send(session, bytes);
        }
        Text t;
        return m_host->text(session, -1, 1, t);  // wait: only check the session is there
    };
    auto tail = [this, session]() -> QStringList {
        Text t;
        m_host->text(session, -1, 6, t);
        return t.lines;
    };
    const QRegularExpression pattern =
        until.isEmpty() ? recovery::bootPromptPattern() : QRegularExpression(until, QRegularExpression::CaseInsensitiveOption);
    auto *interrupter = new recovery::BootInterrupter(fire, tail, pattern, timeoutMs, m_context.get());
    interrupter->intervalMs = interruptIntervalMs;
    QObject::connect(interrupter, &recovery::BootInterrupter::finished, m_context.get(),
                     [this, session, start, interrupter, method, done](bool matched, double seconds) {
                         interrupter->deleteLater();
                         Text out;
                         if (!m_host->text(session, start, 40, out)) {
                             return done(toolError(QStringLiteral("The session was closed during the boot interruption.")));
                         }
                         m_seen.insert(session, out.cursorLine);
                         const QString what = method == recovery::Interrupt::None
                                                  ? QStringLiteral("waited")
                                                  : QStringLiteral("%1 x %2 sent").arg(interrupter->fired()).arg(recovery::interruptName(method));
                         const QString head =
                             matched ? QStringLiteral("[Boot loader prompt reached after %1 s (%2).]\n").arg(seconds, 0, 'f', 1).arg(what)
                                     : QStringLiteral("[No boot loader prompt after %1 s (%2). Was the device power-cycled? "
                                                      "Break only works early in the boot.]\n")
                                           .arg(seconds, 0, 'f', 1)
                                           .arg(what);
                         const QString text = head + formatOutput(out.lines, {});
                         done(matched ? toolText(text) : toolError(text));
                     });
    interrupter->start();
}

void Protocol::runCommands(int session, QStringList commands, int index, int waitMs, bool stopOnError, Format format,
                           QString result, const Done &done) {
    if (index >= commands.size()) {
        if (const QString note = stateNote(session); !note.isEmpty()) result += QLatin1Char('\n') + note;
        return done(toolText(result));
    }
    if (atPasswordPrompt(session)) {
        result += QStringLiteral("\n[Stopped before \"%1\": the device asks for a password.]\n").arg(commands.at(index)) + stateNote(session);
        return done(toolText(result));
    }
    const QString command = commands.at(index);
    // "lldp ?": context help, never followed by Enter (the device types the
    // command again after its help: Enter would run it). The line is emptied.
    if (const QString typed = rtrimmed(command); typed.endsWith(QLatin1Char('?'))) {
        return helpQuery(session, typed.chopped(1), waitMs, [=, this](const QString &error, const QString &out, bool cleared) mutable {
            if (!error.isEmpty()) return done(toolError(result + error));
            if (commands.size() > 1) result += QStringLiteral("> ") + command + QLatin1Char('\n');
            result += out + QLatin1Char('\n');
            if (!cleared) {
                result += notClearedWarning();
                if (index + 1 < commands.size()) result += QStringLiteral("\n[Stopped: %1 command(s) not sent.]").arg(commands.size() - index - 1);
                return done(toolText(result));
            }
            runCommands(session, commands, index + 1, waitMs, stopOnError, format, result, done);
        });
    }
    sendAndWait(session, command.toUtf8() + '\r', waitMs, false,
                [=, this](const QString &error, const QStringList &lines, bool finished) mutable {
                    if (!error.isEmpty()) return done(toolError(result + error));
                    Format f = format;
                    f.command = command;
                    f.maxChars = std::max(2000, format.maxChars - int(result.size()));
                    QStringList own = lines;
                    if (index + 1 < commands.size() && own.size() > 1 && isCommandPrompt(own.last())) {
                        own.removeLast();  // the prompt shows once, at the end of the batch
                    }
                    const QString out = formatOutput(own, f);
                    if (commands.size() > 1) result += QStringLiteral("> ") + command + QLatin1Char('\n');
                    result += out;
                    if (!finished) result += QStringLiteral("\n[Still running after the wait: read_output new_only=true later.]");
                    bool failed = false;
                    for (const QString &l : lines) failed = failed || isErrorLine(l);
                    if (commands.size() > 1) result += QLatin1Char('\n');
                    if (failed && stopOnError && index + 1 < commands.size()) {
                        result += QStringLiteral("[Stopped at this error: %1 command(s) not sent.]").arg(commands.size() - index - 1);
                        return done(toolText(result));
                    }
                    if (!finished) return done(toolText(result));
                    // enable / su / sudo: FastShell answers the password prompt with the
                    // pane's vault account when the user lets Claude use it.
                    const QString vault = [&] {
                        if (lines.isEmpty() || !isPasswordPrompt(lines.last()) || !isElevationCommand(command)) return QString();
                        for (const SessionInfo &s : m_host->sessions()) {
                            if (s.id == session) return s.vault;
                        }
                        return QString();
                    }();
                    if (vault.isEmpty()) return runCommands(session, commands, index + 1, waitMs, stopOnError, format, result, done);
                    Text mark;
                    m_host->text(session, -1, 1, mark);
                    m_host->vaultLogin(session, vault, [=, this](const QString &message, bool error) mutable {
                        if (error) {
                            result += QStringLiteral("[%1]\n").arg(message);
                            return runCommands(session, commands, index + 1, waitMs, stopOnError, format, result, done);
                        }
                        waitSince(session, mark, std::max(waitMs, 5000),
                                    [=, this](const QString &e, const QStringList &after, bool) mutable {
                                        if (!e.isEmpty()) return done(toolError(result + e));
                                        result += QStringLiteral("[FastShell typed the password of the vault account \"%1\".]\n").arg(vault);
                                        bool refused = false;
                                        for (const QString &l : after) refused = refused || isLoginRefused(l) || isErrorLine(l);
                                        if (refused || (!after.isEmpty() && isPasswordPrompt(after.last()))) {
                                            result += formatOutput(after, {}) + QLatin1Char('\n');
                                            result += QStringLiteral("[Refused: %1 command(s) not sent.]\n").arg(commands.size() - index - 1);
                                            result += stateNote(session);
                                            return done(toolText(result));
                                        }
                                        if (index + 1 >= commands.size()) result += formatOutput(after, {}) + QLatin1Char('\n');
                                        runCommands(session, commands, index + 1, waitMs, stopOnError, format, result, done);
                                    });
                    });
                });
}

QString Protocol::notClearedWarning() {
    return QStringLiteral("[WARNING: the device did not clear the partial command from its line (Ctrl+U and Backspace "
                          "ignored). It is still typed: clear it with send_keys before running anything else.]");
}

void Protocol::helpQuery(int session, const QString &text, int waitMs,
                         const std::function<void(const QString &, const QString &, bool)> &done) {
    Text before;
    if (!m_host->text(session, -1, 1, before) || before.lines.isEmpty()) return done(QStringLiteral("This session is closed."), {}, false);
    const QString prompt = rtrimmed(before.lines.last());
    sendAndWait(session, text.toUtf8() + '?', std::max(waitMs, 3000), false,
                [this, session, done, prompt, text](const QString &error, const QStringList &lines, bool) {
                    if (!error.isEmpty()) return done(error, {}, false);
                    QStringList help = lines;
                    if (help.size() > 1) help.removeLast();   // the prompt with the partial command again
                    if (!help.isEmpty()) help.removeFirst();  // the typed line
                    const QString out = formatOutput(help, {});
                    clearHelpLine(session, prompt, int(text.size()), 0, [this, session, done, out](bool cleared) {
                        Text t;
                        if (m_host->text(session, -1, 1, t)) m_seen.insert(session, t.cursorLine + 1);
                        done({}, out, cleared);
                    });
                });
}

void Protocol::clearHelpLine(int session, const QString &prompt, int typed, int attempt,
                             const std::function<void(bool)> &done) {
    Text t;
    if (!m_host->text(session, -1, 1, t) || t.lines.isEmpty()) return done(false);
    const QString line = rtrimmed(t.lines.last());
    if (line == prompt) return done(true);
    // Ctrl+U first; some devices (FS FSOS 2.2) ignore it: then as many
    // Backspaces (BS, then DEL) as characters left after the prompt.
    if (attempt > 2) return done(false);
    // Trailing spaces are not seen on the screen: at least the typed length
    // (extra Backspaces at the prompt do nothing).
    int left = line.startsWith(prompt) ? int(line.size() - prompt.size()) : typed;
    left = std::clamp(std::max(left, typed), 1, 512);
    QByteArray keys;
    if (attempt == 0) keys = QByteArrayLiteral("\x15");
    else keys.fill(attempt == 1 ? '\x08' : '\x7f', left);
    sendAndWait(session, keys, 1000, false, [this, session, prompt, typed, attempt, done](const QString &error, const QStringList &, bool) {
        if (!error.isEmpty()) return done(false);
        clearHelpLine(session, prompt, typed, attempt + 1, done);
    });
}

void Protocol::sendAndWait(int session, const QByteArray &data, int waitMs, bool untilPromptGone,
                           const std::function<void(const QString &, const QStringList &, bool)> &done) {
    Text before;
    if (!m_host->text(session, -1, 1, before)) return done(QStringLiteral("This session is closed."), {}, false);
    // The device may have moved to a password prompt while the user was asked.
    if (!data.isEmpty() && !before.lines.isEmpty() && isPasswordPrompt(before.lines.last()) && !isLeaveKey(data)) {
        return done(QStringLiteral("The device is asking for a password: call wait_for_user."), {}, false);
    }
    if (!data.isEmpty() && !m_host->send(session, data)) return done(QStringLiteral("This session is closed."), {}, false);
    auto wait = std::make_shared<Wait>();
    wait->session = session;
    wait->start = untilPromptGone ? std::max<std::int64_t>(before.cursorLine, m_seen.value(session, before.cursorLine))
                                  : before.cursorLine;
    wait->revision = wait->lastRevision = before.revision;
    wait->started = wait->lastChange = QDateTime::currentMSecsSinceEpoch();
    wait->waitMs = waitMs;
    wait->untilPromptGone = untilPromptGone;
    wait->startedAtPassword = !before.lines.isEmpty() && isPasswordPrompt(before.lines.last());
    wait->done = done;
    poll(wait);
}

void Protocol::waitSince(int session, const Text &mark, int waitMs,
                         const std::function<void(const QString &, const QStringList &, bool)> &done) {
    auto wait = std::make_shared<Wait>();
    wait->session = session;
    wait->start = mark.cursorLine;
    wait->revision = wait->lastRevision = mark.revision;
    wait->started = wait->lastChange = QDateTime::currentMSecsSinceEpoch();
    wait->waitMs = waitMs;
    wait->done = done;
    poll(wait);
}

void Protocol::waitFor(int session, const QRegularExpression &until, int waitMs,
                       const std::function<void(const QString &, const QStringList &, bool)> &done) {
    Text before;
    if (!m_host->text(session, -1, 1, before)) return done(QStringLiteral("This session is closed."), {}, false);
    auto wait = std::make_shared<Wait>();
    wait->session = session;
    wait->start = before.cursorLine;
    wait->revision = wait->lastRevision = before.revision;
    wait->started = wait->lastChange = QDateTime::currentMSecsSinceEpoch();
    wait->waitMs = waitMs;
    wait->until = until;
    wait->done = done;
    poll(wait);
}

void Protocol::poll(const std::shared_ptr<Wait> &w) {
    Text t;
    if (!m_host->text(w->session, -1, 1, t)) return w->done(QStringLiteral("This session is closed."), {}, false);
    if (!m_host->isRunning(w->session)) {
        // The connection closed (refused login, reload, cable...): say it at once.
        Text out;
        m_host->text(w->session, std::max(w->start, t.cursorLine - 7), 8, out);
        m_seen.insert(w->session, out.cursorLine);
        return w->done(QStringLiteral("[Disconnected.]\n%1\nCall connect session=%2 to reconnect it in the same tab.")
                           .arg(formatOutput(out.lines, {}))
                           .arg(w->session),
                       {}, false);
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (t.revision != w->lastRevision) {
        w->lastRevision = t.revision;
        w->lastChange = now;
    }
    const QString cursor = t.lines.isEmpty() ? QString() : t.lines.last();
    const bool changed = w->lastRevision != w->revision;
    const qint64 quiet = now - w->lastChange;
    const bool prompt = isCommandPrompt(cursor) && (t.cursorLine > w->start || w->untilPromptGone);
    // A command output stopped on --More-- (the pane may not skip it by itself,
    // or the pager is glued to the output): the next page, until the prompt.
    const bool plainCommand = !w->untilPromptGone && (!w->until.isValid() || w->until.pattern().isEmpty());
    if (plainCommand && changed && endsWithPager(cursor) && quiet >= promptSettleMs && t.revision != w->pagerRevision &&
        w->pages < 2000 && now - w->started < w->waitMs) {
        w->pagerRevision = t.revision;
        ++w->pages;
        m_host->send(w->session, QByteArrayLiteral(" "));
        w->lastChange = now;
        QTimer::singleShot(pollMs, m_context.get(), [this, w] { poll(w); });
        return;
    }
    bool finished;
    if (w->until.isValid() && !w->until.pattern().isEmpty()) {
        // wait_for: the text shows in the new output.
        Text tail;
        finished = false;
        if (changed && m_host->text(w->session, w->start, 8, tail)) {
            for (const QString &l : tail.lines) finished = finished || w->until.match(l).hasMatch();
        }
        if (finished && quiet < promptSettleMs) finished = false;  // let the line end
    } else if (w->untilPromptGone && w->startedAtPassword) {
        // The user typed the password: the prompt is gone and the output settled.
        finished = !isPasswordPrompt(cursor) && quiet >= (prompt ? promptSettleMs : settleMs);
    } else if (w->untilPromptGone) {
        // The user does something else (types a command, plugs a cable...):
        // wait for new output that ends on a prompt, quiet for a while.
        finished = changed && !isPasswordPrompt(cursor) && t.cursorLine > w->start && quiet >= userSettleMs &&
                   (isCommandPrompt(cursor) || quiet >= settleMs * 4);
    } else {
        finished = changed && (quiet >= settleMs || ((prompt || isPasswordPrompt(cursor)) && quiet >= promptSettleMs));
    }
    if (finished || now - w->started >= w->waitMs) {
        Text out;
        m_host->text(w->session, w->start, MaxReadLines, out);
        m_seen.insert(w->session, out.cursorLine);
        return w->done(QString(), out.lines, finished);
    }
    QTimer::singleShot(pollMs, m_context.get(), [this, w] { poll(w); });
}

// --- state, next step, connect --------------------------------------------------

Status Protocol::status(int session) const {
    Text t;
    m_host->text(session, -1, 4, t);
    return terminalStatus(t.lines, m_host->isRunning(session));
}

QString Protocol::nextStep(const SessionInfo &info, const Status &st) const {
    switch (st.state) {
    case State::Disconnected:
        if (const QString why = loginBlocked(deviceKey(info.target, info.saved, info.id)); !why.isEmpty()) {
            return QStringLiteral("Session %1 is disconnected. state=login_blocked %2").arg(info.id).arg(why);
        }
        return QStringLiteral("Session %1 is disconnected: call connect session=%1 to reconnect it in the same tab.").arg(info.id);
    case State::Login:
    case State::Password: {
        if (const QString why = loginBlocked(deviceKey(info.target, info.saved, info.id)); !why.isEmpty()) {
            return QStringLiteral("state=login_blocked ") + why;
        }
        if (!info.vault.isEmpty() && refusedNow(info, st)) {
            return QStringLiteral("state=login_refused ") + refusedText(info, info.vault);
        }
        QString text = st.refused ? QStringLiteral("The last login was refused (state=login_refused): do not retry the same "
                                                   "account. ")
                                  : QString();
        if (!info.vault.isEmpty()) {
            text += QStringLiteral("Call vault_login: FastShell types the vault account \"%1\" (Claude never sees it).").arg(info.vault);
        } else if (!info.vaultLinked.isEmpty() || info.vaultAny) {
            text += QStringLiteral("Call vault_login: FastShell asks the user which vault account to type (Claude never "
                                   "sees it). Or wait_for_user if the user types it.");
        } else {
            text += QStringLiteral("Call wait_for_user: the user types it. Tip for the user: save the account in FastShell's "
                                   "Vault (right panel) and tick \"Claude may log in\" so that connect logs in by itself.");
        }
        return text;
    }
    case State::Confirm:
        return QStringLiteral("The device asks a question: answer with send_keys (\"y\", \"enter\"...) only if the user agreed "
                              "to this action, or send_keys [\"ctrl+c\"] to cancel.");
    case State::Pager:
        return QStringLiteral("A pager waits: send_keys [\"space\"] for more, or [\"q\"] to stop.");
    case State::Ready:
    case State::Busy: break;
    }
    return {};
}

QString Protocol::stateNote(int session) const {
    const Status st = status(session);
    if (st.state == State::Ready || st.state == State::Busy) return {};
    const SessionInfo s = sessionInfo(session);
    if (s.id != session) return {};
    const bool refused = (st.state == State::Login || st.state == State::Password) && refusedNow(s, st);
    return QStringLiteral("[state: %1] %2").arg(refused ? QStringLiteral("login_refused") : stateName(st.state), nextStep(s, st));
}

struct Protocol::LoginWait {
    int session = 0;
    bool login = true;
    bool wake = false;  // a console just opened: Enter once if it stays silent
    qint64 started = 0;
    qint64 deadline = 0;
    qint64 lastChange = 0;
    std::uint64_t revision = 0;
    QString vaultTyped;  // the vault account FastShell typed, if any
    qint64 vaultAt = 0;
    SessionInfo info;    // read again only at a login prompt (sessions() is not free)
    std::function<void(const QString &, bool)> done;
};

void Protocol::settleLogin(int session, bool login, int timeoutMs, const std::function<void(const QString &, bool)> &done) {
    auto w = std::make_shared<LoginWait>();
    w->session = session;
    w->login = login;
    w->started = w->lastChange = QDateTime::currentMSecsSinceEpoch();
    w->deadline = w->started + timeoutMs;
    w->done = done;
    w->info = sessionInfo(session);
    w->wake = w->info.kind == QLatin1String("serial") || w->info.kind == QLatin1String("telnet");
    loginPoll(w);
}

void Protocol::loginPoll(const std::shared_ptr<LoginWait> &w) {
    Text t;
    if (!m_host->text(w->session, -1, 4, t)) return w->done(QStringLiteral("closed"), false);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (t.revision != w->revision) {
        w->revision = t.revision;
        w->lastChange = now;
    }
    const qint64 quiet = now - w->lastChange;
    const bool running = m_host->isRunning(w->session);
    const Status st = terminalStatus(t.lines, running);
    // The answer to the vault account FastShell typed.
    const LoginResult answer = w->vaultTyped.isEmpty() ? LoginResult::Pending : checkLogin(w->session);
    auto finish = [&](bool ok) {
        Text out;
        m_host->text(w->session, -1, 4, out);
        m_seen.insert(w->session, out.cursorLine);
        const SessionInfo info = sessionInfo(w->session);
        if (answer == LoginResult::Refused) {
            QStringList context = out.lines;
            if (running && !context.isEmpty()) context.removeLast();
            QString text = QStringLiteral("login_refused: %1").arg(st.prompt.isEmpty() ? stateName(st.state) : st.prompt);
            if (const QString before = formatOutput(context, {}).trimmed(); !before.isEmpty()) text += QLatin1Char('\n') + before;
            text += QLatin1Char('\n') + refusedText(info, w->vaultTyped);
            return w->done(text, false);
        }
        const bool refusedHere = (st.state == State::Login || st.state == State::Password) &&
                                 refusedNow(info, st);
        QString text = QStringLiteral("%1: %2").arg(refusedHere ? QStringLiteral("login_refused") : stateName(st.state),
                                                    st.prompt.isEmpty() ? QStringLiteral("(nothing yet)") : st.prompt);
        if (!w->vaultTyped.isEmpty() && ok) text += QStringLiteral(" [logged in with the vault account \"%1\"]").arg(w->vaultTyped);
        if (!ok) {
            QStringList context = out.lines;
            if (!context.isEmpty()) context.removeLast();  // the prompt is above
            const QString before = formatOutput(context, {}).trimmed();
            if (!before.isEmpty()) text += QLatin1Char('\n') + before;
            if (const QString next = nextStep(info, st); !next.isEmpty()) text += QLatin1Char('\n') + next;
        }
        w->done(text, ok);
    };
    if (answer == LoginResult::Refused) return finish(false);
    const bool timeUp = now >= w->deadline;
    switch (st.state) {
    case State::Ready:
        if (quiet >= promptSettleMs * 2) return finish(true);
        break;
    case State::Disconnected:
        if (now - w->started > 300 || timeUp) return finish(false);
        break;
    case State::Login:
    case State::Password: {
        if (quiet < promptSettleMs * 2 && !timeUp) break;
        if (w->vaultTyped.isEmpty()) {
            w->info = sessionInfo(w->session);  // the vault account may have changed
            const SessionInfo &info = w->info;
            const QString device = deviceKey(info.target, info.saved, info.id);
            // Never a refused account (now or before), never past the failure limit.
            if (w->login && !info.vault.isEmpty() && info.access != Access::ReadOnly && !refusedNow(info, st) &&
                loginBlocked(device).isEmpty()) {
                w->vaultTyped = info.vault;
                w->vaultAt = now;
                const std::int64_t mark = t.cursorLine;
                m_host->vaultLogin(w->session, info.vault, [this, w, mark](const QString &message, bool error) {
                    if (error) return w->done(message, false);
                    watchLogin(w->session, mark, w->vaultTyped);
                    w->lastChange = QDateTime::currentMSecsSinceEpoch();
                    QTimer::singleShot(pollMs, m_context.get(), [this, w] { loginPoll(w); });
                });
                return;
            }
            return finish(false);
        }
        // FastShell typed the account: the password follows the user name, then the
        // device answers (a RADIUS server may take several seconds).
        if (answer == LoginResult::Pending && now - w->vaultAt < loginAnswerMs && !timeUp) break;
        return finish(false);
    }
    case State::Confirm:
    case State::Pager:
        if (quiet >= settleMs || timeUp) return finish(false);
        break;
    case State::Busy:
        // A console prints nothing until Enter ("Press RETURN to get started").
        if (w->wake && quiet >= 1500) {
            w->wake = false;
            if (w->info.access != Access::ReadOnly) m_host->send(w->session, QByteArrayLiteral("\r"));
            break;
        }
        if (timeUp) return finish(false);
        break;
    }
    if (timeUp) return finish(st.state == State::Ready);
    QTimer::singleShot(pollMs, m_context.get(), [this, w] { loginPoll(w); });
}

// --- failed logins ------------------------------------------------------------

struct Protocol::LoginWatch {
    std::int64_t mark = 0;     // the cursor line when FastShell typed the account
    QString account;           // its name, or empty (the one the user picked)
    QString device;
    qint64 started = 0;
    LoginResult result = LoginResult::Pending;
    bool polling = false;
};

bool Protocol::refusedNow(const SessionInfo &info, const Status &st) const {
    // Remembered for the pane's account, or on the screen. A refusal on the
    // screen after a vault login FastShell followed is already remembered (and
    // the user may have cleared it since, with a new password).
    return !info.vaultRefused.isEmpty() || (st.refused && !m_logins.contains(info.id));
}

SessionInfo Protocol::sessionInfo(int session) const {
    for (const SessionInfo &s : m_host->sessions()) {
        if (s.id == session) return s;
    }
    return {};
}

void Protocol::watchLogin(int session, std::int64_t mark, const QString &account) {
    auto watch = std::make_shared<LoginWatch>();
    const SessionInfo info = sessionInfo(session);
    watch->mark = mark;
    watch->account = account;
    watch->device = deviceKey(info.target, info.saved, session);
    watch->started = QDateTime::currentMSecsSinceEpoch();
    m_logins.insert(session, watch);
    // Followed in the background too: a refusal is remembered even when the
    // tool that typed the account has already returned.
    watch->polling = true;
    QTimer::singleShot(pollMs, m_context.get(), [this, session] { watchPoll(session); });
}

void Protocol::watchPoll(int session) {
    const std::shared_ptr<LoginWatch> watch = m_logins.value(session);
    if (!watch) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (checkLogin(session) != LoginResult::Pending || now - watch->started > 2 * qint64(loginAnswerMs)) {
        watch->polling = false;
        if (watch->result == LoginResult::Pending) m_logins.remove(session);  // no answer: forgotten
        return;
    }
    QTimer::singleShot(std::max(pollMs, 200), m_context.get(), [this, session] { watchPoll(session); });
}

LoginResult Protocol::checkLogin(int session) {
    const std::shared_ptr<LoginWatch> watch = m_logins.value(session);
    if (!watch) return LoginResult::Pending;
    if (watch->result != LoginResult::Pending) return watch->result;
    Text t;
    const bool known = m_host->text(session, watch->mark, 40, t);
    const LoginResult result = known ? loginResult(t.lines, m_host->isRunning(session)) : LoginResult::Refused;
    if (result == LoginResult::Pending) return result;
    watch->result = result;
    if (result == LoginResult::Refused) {
        // Count it, remember the refused account for this device, tell the user.
        QList<qint64> &times = m_failures[watch->device];
        times << QDateTime::currentMSecsSinceEpoch();
        while (times.size() > 50) times.removeFirst();
        m_host->loginRefused(session, watch->account);
        m_host->attention(session, watch->account.isEmpty()
                                       ? QStringLiteral("the device refused the vault account: log in yourself, or update it in the Vault")
                                       : QStringLiteral("the device refused the vault account \"%1\": log in yourself, or update it in the Vault")
                                             .arg(watch->account));
    } else {
        m_failures.remove(watch->device);
        m_host->loginAccepted(session, watch->account);
    }
    return result;
}

void Protocol::awaitLogin(int session, int timeoutMs, const std::function<void(LoginResult)> &done) {
    const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + timeoutMs;
    auto step = std::make_shared<std::function<void()>>();
    *step = [this, session, deadline, done, step] {
        const LoginResult r = checkLogin(session);
        if (r != LoginResult::Pending || QDateTime::currentMSecsSinceEpoch() >= deadline) {
            done(r);
            *step = nullptr;  // breaks the cycle
            return;
        }
        QTimer::singleShot(pollMs, m_context.get(), [step] {
            if (*step) (*step)();
        });
    };
    (*step)();
}

int Protocol::recentFailures(const QString &device) const {
    const auto it = m_failures.constFind(device);
    if (it == m_failures.cend()) return 0;
    const qint64 since = QDateTime::currentMSecsSinceEpoch() - loginFailureWindowMs;
    return int(std::count_if(it->cbegin(), it->cend(), [since](qint64 t) { return t >= since; }));
}

QString Protocol::loginBlocked(const QString &device) const {
    const int failed = recentFailures(device);
    if (failed < maxLoginFailures) return {};
    return QStringLiteral("%1 failed logins on this device in the last %2 minutes (limit %3): FastShell stops logging in "
                          "and reconnecting here, so that the device does not block the access (FS switches block SSH "
                          "5 minutes after 5 failures). Ask the user to log in themselves (wait_for_user), or to check "
                          "the account; try again later.")
        .arg(failed)
        .arg(loginFailureWindowMs / 60000)
        .arg(maxLoginFailures);
}

QString Protocol::refusedText(const SessionInfo &info, const QString &account) const {
    const QString name = account.isEmpty() ? info.vault : account;
    QString text = name.isEmpty() ? QStringLiteral("The device refused the vault account FastShell typed")
                                  : QStringLiteral("The device refused the vault account \"%1\"").arg(name);
    if (!info.vaultRefused.isEmpty() && (account.isEmpty() || account.compare(info.vault, Qt::CaseInsensitive) == 0)) {
        text += QStringLiteral(" (refused here on %1)").arg(info.vaultRefused);
    }
    const int failed = recentFailures(deviceKey(info.target, info.saved, info.id));
    text += QStringLiteral(". FastShell will not type it again on this device by itself: do not retry it. Ask the user to "
                           "log in (wait_for_user), to choose another account (vault_login account=\"...\" opens the "
                           "choice; vault_accounts finds one), or to update the account in FastShell's Vault (a new "
                           "password clears the refusal).");
    if (failed > 0) text += QStringLiteral(" Failed logins here: %1 of %2 before FastShell stops.").arg(failed).arg(maxLoginFailures);
    return text;
}

QString Protocol::deviceContext(const SessionInfo &info) const {
    const QString name = info.saved.isEmpty() ? info.title : info.saved;
    QStringList facts;
    if (!info.target.isEmpty() && !name.contains(info.target)) facts << info.target;
    if (!info.os.isEmpty()) facts << info.os;
    if (!info.folder.isEmpty()) facts << QStringLiteral("folder %1").arg(info.folder);
    QString text = QStringLiteral("device: %1%2").arg(name, facts.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(facts.join(QStringLiteral(", "))));
    // Claude's notes about it: the lines that name the device or its address.
    QStringList about;
    int more = 0;
    const QString notes = m_host->notes();
    if (!notes.isEmpty() && !name.isEmpty()) {
        const QString shortName = name.section(QLatin1Char(' '), 0, 0);  // "A41-SW-03 (10.1.4.22)" -> "A41-SW-03"
        for (const QString &raw : notes.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QString line = raw.trimmed();
            bool hit = search::score(shortName, {line, {}, {}, {}, {}}) >= 60;
            if (!hit && !info.target.isEmpty()) {
                const qsizetype at = line.indexOf(info.target);
                const qsizetype end = at + info.target.size();
                hit = at >= 0 && (at == 0 || !line.at(at - 1).isDigit()) && (end >= line.size() || !line.at(end).isDigit());
            }
            if (!hit) continue;
            if (about.size() < 5) about << QStringLiteral("  - ") + line.left(200);
            else ++more;
        }
    }
    if (!about.isEmpty()) {
        text += QStringLiteral("\nyour notes about it:\n") + about.join(QLatin1Char('\n'));
        if (more > 0) text += QStringLiteral("\n  (+%1 more: notes action=read)").arg(more);
    }
    return text;
}

int Protocol::paneNamed(const QString &query, QString *error) const {
    const QList<SessionInfo> open = m_host->sessions();
    const QList<SavedSession> saved = m_host->savedSessions();
    QList<int> tied;
    const int picked = search::pick(query, savedItems(saved), &tied);
    if (picked < 0 && !tied.isEmpty()) {
        QStringList names;
        for (int i : tied.mid(0, 10)) names << saved.at(i).name;
        *error = QStringLiteral("%1 saved sessions match \"%2\": \"%3\". Give the exact name or the session id.")
                     .arg(tied.size())
                     .arg(query, names.join(QStringLiteral("\", \"")));
        return 0;
    }
    const QString name = picked >= 0 ? saved.at(picked).name : QString();
    const SessionInfo *pane = nullptr;
    int best = 0;
    for (const SessionInfo &s : open) {
        if (s.access == Access::Hidden) continue;
        // The pane of that saved session; without one, a pane whose title or host it names.
        const int score = !name.isEmpty() ? (s.saved.compare(name, Qt::CaseInsensitive) == 0 ? 100 : 0)
                                          : search::score(query, {s.saved.isEmpty() ? s.title : s.saved, {}, s.target, {}, s.kind});
        if (score < 60) continue;
        if (!pane || score > best || (score == best && ((s.running && !pane->running) || (s.running == pane->running && s.id > pane->id)))) {
            pane = &s;
            best = score;
        }
    }
    if (pane) return pane->id;
    if (name.isEmpty()) {
        *error = QStringLiteral("No open terminal or saved session matches \"%1\": call list_saved_sessions filter=\"...\".").arg(query);
    }
    return 0;
}

QString Protocol::resolveAccount(const QString &words, QString *error) const {
    if (words.isEmpty()) return {};
    const QList<VaultAccount> accounts = m_host->vaultAccounts();
    if (accounts.isEmpty()) return words;  // the host knows (or says there is none)
    QList<search::Item> items;
    items.reserve(accounts.size());
    for (const VaultAccount &a : accounts) items.append({a.searchName, a.searchFolder, a.searchHost, a.searchOs, {}});
    for (const VaultAccount &a : accounts) {
        if (a.name.compare(words, Qt::CaseInsensitive) == 0) return a.name;
    }
    QList<int> tied;
    const int picked = search::pick(words, items, &tied);
    if (picked >= 0) return accounts.at(picked).name;
    if (!tied.isEmpty()) {
        QStringList names;
        for (int i : tied.mid(0, 10)) names << accounts.at(i).name;
        *error = QStringLiteral("%1 vault accounts match \"%2\": \"%3\". Give the exact name (vault_accounts lists them).")
                     .arg(tied.size())
                     .arg(words, names.join(QStringLiteral("\", \"")));
        return {};
    }
    *error = QStringLiteral("No vault account matches \"%1\": call vault_accounts.").arg(words);
    return {};
}

QJsonObject Protocol::vaultAccountsTool(const QJsonObject &args) const {
    const QList<VaultAccount> accounts = m_host->vaultAccounts();
    if (accounts.isEmpty()) {
        return toolText(QStringLiteral("The vault is empty (or not available). The user can save accounts in FastShell's Vault "
                                       "(right panel)."));
    }
    const QString filter = args.value(QStringLiteral("filter")).toString().trimmed().left(200);
    const int limit = std::clamp(args.value(QStringLiteral("limit")).toInt(20), 1, 200);
    QList<search::Item> items;
    items.reserve(accounts.size());
    for (const VaultAccount &a : accounts) items.append({a.searchName, a.searchFolder, a.searchHost, a.searchOs, {}});
    const QList<int> found = search::rank(filter, items);
    if (found.isEmpty()) {
        return toolText(QStringLiteral("No vault account matches \"%1\" (%2 accounts). Words are searched in the name, user, "
                                       "folders and the devices an account covers.")
                            .arg(filter)
                            .arg(accounts.size()),
                        true);
    }
    QStringList out;
    for (int i : found.mid(0, limit)) {
        const VaultAccount &a = accounts.at(i);
        QString line = QStringLiteral("\"%1\"").arg(a.name);
        if (!a.user.isEmpty()) line += QStringLiteral(" user=%1").arg(a.user);
        line += a.claude ? QStringLiteral(" claude=yes") : QStringLiteral(" claude=no");
        if (!a.links.isEmpty()) {
            line += QStringLiteral(" used for: %1").arg(a.links.mid(0, 8).join(QStringLiteral(", ")));
            if (a.links.size() > 8) line += QStringLiteral(" (+%1)").arg(a.links.size() - 8);
        }
        if (!a.refused.isEmpty()) line += QStringLiteral(" REFUSED by: %1").arg(a.refused.join(QStringLiteral(", ")));
        out << line;
    }
    if (found.size() > limit) out << QStringLiteral("... and %1 more: narrow the filter.").arg(found.size() - limit);
    out << QStringLiteral("claude=yes: connect / vault_login type it on the devices it is used for. Others: vault_login "
                          "account=\"name\" asks the user first.");
    return toolText(out.join(QLatin1Char('\n')));
}

QJsonObject Protocol::listSaved(const QJsonObject &args) const {
    const QList<SavedSession> saved = m_host->savedSessions();
    if (saved.isEmpty()) return toolText(QStringLiteral("No saved session (or opening sessions is not allowed in FastShell)."));
    const QString filter = args.value(QStringLiteral("filter")).toString().trimmed();
    const QString folder = args.value(QStringLiteral("folder")).toString().trimmed();
    const int limit = std::clamp(args.value(QStringLiteral("limit")).toInt(50), 1, 300);
    const QList<search::Item> items = savedItems(saved);

    QList<int> found;
    for (int i : search::rank(filter, items)) {
        if (folder.isEmpty() || folderMatches(saved.at(i).folder, folder)) found << i;
    }
    // Folders and their counts (all sessions, or those found).
    auto folderCounts = [&](const QList<int> &which) {
        QMap<QString, int> counts;
        for (int i : which) ++counts[saved.at(i).folder];
        QStringList lines;
        for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
            lines << QStringLiteral("  %1 (%2)").arg(folderLabel(it.key())).arg(it.value());
        }
        return lines;
    };
    if (found.isEmpty()) {
        QList<int> all(saved.size());
        std::iota(all.begin(), all.end(), 0);
        QStringList out{QStringLiteral("No saved session matches%1%2. Words are searched in any order in the name, folder, "
                                       "host, system and type; an address may be a prefix (10.1.4.) or a subnet (10.1.4.0/24).")
                            .arg(filter.isEmpty() ? QString() : QStringLiteral(" \"%1\"").arg(filter),
                                 folder.isEmpty() ? QString() : QStringLiteral(" in the folder \"%1\"").arg(folder))};
        out << QStringLiteral("Folders:") << folderCounts(all);
        return toolText(out.join(QLatin1Char('\n')), true);
    }

    // Open panes of each saved session.
    QHash<QString, QStringList> open;
    for (const SessionInfo &s : m_host->sessions()) {
        if (s.access == Access::Hidden || s.saved.isEmpty()) continue;
        open[s.saved.toLower()] << QStringLiteral("session %1 %2").arg(s.id).arg(s.running ? stateName(status(s.id).state)
                                                                                           : QStringLiteral("disconnected"));
    }

    QStringList out;
    if (filter.isEmpty() && found.size() > limit) {
        // Too many to list: the folders, to search in.
        out << QStringLiteral("%1 saved sessions%2, by folder:").arg(found.size()).arg(folder.isEmpty() ? QString()
                                                                                                         : QStringLiteral(" in \"%1\"").arg(folder));
        out << folderCounts(found);
        QStringList openLines;
        for (int i : found) {
            if (const QStringList o = open.value(saved.at(i).name.toLower()); !o.isEmpty()) {
                openLines << QStringLiteral("  \"%1\": %2").arg(saved.at(i).name, o.join(QStringLiteral(", ")));
            }
        }
        if (!openLines.isEmpty()) out << QStringLiteral("Already open:") << openLines;
        out << QStringLiteral("List one with folder=\"...\", or find devices with filter=\"words\" (\"a41 sw\", \"cisco\", "
                              "\"10.1.4.0/24\"). connect takes the same words, or folder= / search= for several.");
        return toolText(out.join(QLatin1Char('\n')));
    }

    // Grouped by folder, the folders in the order of their best match.
    QStringList order;
    QHash<QString, QStringList> groups;
    const QList<int> shown = found.mid(0, limit);
    for (int i : shown) {
        const SavedSession &s = saved.at(i);
        if (!groups.contains(s.folder)) order << s.folder;
        QString line = QStringLiteral("  \"%1\" %2").arg(s.name, kindTarget(s));
        if (!s.os.isEmpty()) line += QLatin1Char(' ') + s.os;
        if (const QStringList o = open.value(s.name.toLower()); !o.isEmpty()) {
            line += QStringLiteral("  (open: %1)").arg(o.join(QStringLiteral(", ")));
        }
        groups[s.folder] << line;
    }
    for (const QString &f : order) {
        out << QStringLiteral("[%1]").arg(folderLabel(f));
        out << groups.value(f);
    }
    if (found.size() > shown.size()) {
        out << QStringLiteral("... and %1 more: narrow with filter or folder (or a higher limit).").arg(found.size() - shown.size());
    }
    return toolText(out.join(QLatin1Char('\n')));
}

void Protocol::connectTool(const QJsonObject &args, const Done &done) {
    connectMany(args, MaxOpenAtOnce, [done](const QList<int> &ready, const QString &report, bool error) {
        if (error) return done(toolError(report));
        QString text = report;
        if (!ready.isEmpty()) text += QStringLiteral("\nNew output is marked as read: run_commands / read_output new_only=true from here.");
        done(ready.isEmpty() ? toolError(text) : toolText(text));
    });
}

void Protocol::connectMany(const QJsonObject &args, int maxTargets, const Connected &connected) {
    const QList<SavedSession> saved = m_host->savedSessions();
    const QList<search::Item> items = savedItems(saved);
    QStringList queries;
    if (const QString n = args.value(QStringLiteral("name")).toString().trimmed(); !n.isEmpty()) queries << n;
    for (const QJsonValue &v : args.value(QStringLiteral("names")).toArray()) {
        const QString n = v.toString().trimmed();
        if (!n.isEmpty() && !queries.contains(n, Qt::CaseInsensitive)) queries << n;
    }
    // A whole folder, or every session a search finds: their exact names.
    const QString folder = args.value(QStringLiteral("folder")).toString().trimmed();
    const QString query = args.value(QStringLiteral("search")).toString().trimmed();
    if (!folder.isEmpty() || !query.isEmpty()) {
        QStringList found;
        for (int i : search::rank(query, items)) {
            if (folder.isEmpty() || folderMatches(saved.at(i).folder, folder)) found << saved.at(i).name;
        }
        if (found.isEmpty()) {
            return connected({}, QStringLiteral("No saved session in %1: call list_saved_sessions.")
                                     .arg(folder.isEmpty() ? QStringLiteral("\"%1\"").arg(query)
                                                           : QStringLiteral("the folder \"%1\"%2").arg(folder, query.isEmpty() ? QString() : QStringLiteral(" for \"%1\"").arg(query))),
                             true);
        }
        if (found.size() > maxTargets) {
            return connected({}, QStringLiteral("%1 saved sessions match (at most %2 at once): %3%4. Narrow it (search=\"...\" "
                                                "inside the folder) or give names.")
                                     .arg(found.size())
                                     .arg(maxTargets)
                                     .arg(QStringLiteral("\"") + found.mid(0, 12).join(QStringLiteral("\", \"")) + QLatin1Char('"'),
                                          found.size() > 12 ? QStringLiteral("...") : QString()),
                             true);
        }
        for (const QString &n : found) {
            if (!queries.contains(n, Qt::CaseInsensitive)) queries << n;
        }
    }
    const int sessionArg = args.value(QStringLiteral("session")).toInt(-1);
    if (queries.isEmpty() && sessionArg < 0) {
        return connected({}, QStringLiteral("Give name (a saved session), names, folder, search, or session (an open pane)."), true);
    }
    if (queries.size() > maxTargets) return connected({}, QStringLiteral("At most %1 sessions at once.").arg(maxTargets), true);
    const bool login = args.value(QStringLiteral("login")).toBool(true);
    const bool newTab = args.value(QStringLiteral("new_tab")).toBool(false);
    const bool sideBySide = args.value(QStringLiteral("side_by_side")).toBool(true) && queries.size() <= MaxOpenAtOnce;
    const int timeoutMs = int(std::clamp(args.value(QStringLiteral("timeout_seconds")).toDouble(30), 5.0, 120.0) * 1000);

    struct Target {
        QString label;
        int id = 0;
        QString how;  // reused, reconnected, opened
        bool reconnect = false;
        QString error;
        bool askLogin = false;  // an "ask" pane already open: vault_login asks the user first
    };
    auto targets = std::make_shared<QList<Target>>();
    const QList<SessionInfo> open = m_host->sessions();
    QStringList toOpen;      // saved session names
    QList<int> openSlots;    // their index in targets

    if (sessionArg >= 0) {
        const auto it = std::find_if(open.cbegin(), open.cend(), [&](const SessionInfo &s) { return s.id == sessionArg; });
        if (it == open.cend() || it->access == Access::Hidden) {
            return connected({}, QStringLiteral("Unknown session %1: call list_sessions.").arg(sessionArg), true);
        }
        if (const QString why = it->running ? QString() : loginBlocked(deviceKey(it->target, it->saved, it->id)); !why.isEmpty()) {
            return connected({}, QStringLiteral("Session %1 not reconnected. state=login_blocked %2").arg(sessionArg).arg(why), true);
        }
        targets->append({it->title, it->id, it->running ? QStringLiteral("reused") : QStringLiteral("reconnected"), !it->running, {},
                         it->running && it->access == Access::Ask});
    }
    for (const QString &q : queries) {
        // The saved session it names: the exact name or host, or the one best match
        // (words in any order, "a41 sw3", an address...).
        QList<int> tied;
        const int picked = search::pick(q, items, &tied);
        const QString name = picked >= 0 ? saved.at(picked).name : QString();
        if (picked < 0 && !tied.isEmpty()) {
            QStringList candidates;
            for (int i : tied.mid(0, 10)) candidates << saved.at(i).name;
            targets->append({q, 0, {}, false,
                             QStringLiteral("%1 saved sessions match: \"%2\"%3. Give the exact name, or folder / search to "
                                            "connect them all.")
                                 .arg(tied.size())
                                 .arg(candidates.join(QStringLiteral("\", \"")), tied.size() > 10 ? QStringLiteral("...") : QString()),
                             false});
            continue;
        }
        // An open pane of that session (or, for a quick connection, with that title / host).
        const SessionInfo *pane = nullptr;
        if (!newTab) {
            for (const SessionInfo &s : open) {
                if (s.access == Access::Hidden) continue;
                const bool same = !name.isEmpty() ? s.saved.compare(name, Qt::CaseInsensitive) == 0
                                                  : search::score(q, {s.title, {}, s.target, {}, s.kind}) >= 95;
                if (!same) continue;
                if (!pane || (s.running && !pane->running) || (s.running == pane->running && s.id > pane->id)) pane = &s;
            }
        }
        // Too many failed logins on this device: no new connection (it would log in again).
        const QString blocked = pane ? (pane->running ? QString() : loginBlocked(deviceKey(pane->target, pane->saved, pane->id)))
                                     : !name.isEmpty() ? loginBlocked(deviceKey(saved.at(picked).target, name))
                                                       : QString();
        if (!blocked.isEmpty()) {
            targets->append({pane ? pane->title : name, 0, {}, false, QStringLiteral("state=login_blocked ") + blocked, false});
        } else if (pane) {
            targets->append({pane->title, pane->id, pane->running ? QStringLiteral("reused") : QStringLiteral("reconnected"),
                             !pane->running, {}, pane->running && pane->access == Access::Ask});
        } else if (!name.isEmpty()) {
            openSlots << int(targets->size());
            toOpen << name;
            targets->append({name, 0, QStringLiteral("opened"), false, {}, false});
        } else {
            targets->append({q, 0, {}, false,
                             saved.isEmpty() ? QStringLiteral("no open pane matches, and the user does not let Claude open saved "
                                                              "sessions (Claude menu in FastShell).")
                                             : QStringLiteral("no saved session matches: call list_saved_sessions."),
                             false});
        }
    }

    // Report once every pane has settled.
    auto finishAll = [this, targets, login, timeoutMs, connected] {
        auto results = std::make_shared<QStringList>();
        results->resize(targets->size());
        auto left = std::make_shared<int>(0);
        auto ready = std::make_shared<QList<int>>();
        auto report = [targets, results, ready, connected] {
            QList<int> ordered;  // in the order asked
            for (const Target &t : *targets) {
                if (ready->contains(t.id)) ordered << t.id;
            }
            connected(ordered, results->join(QLatin1Char('\n')), false);
        };
        for (qsizetype i = 0; i < targets->size(); ++i) {
            const Target &t = targets->at(i);
            const QString head = targets->size() > 1 || t.id <= 0 ? QStringLiteral("\"%1\": ").arg(t.label) : QString();
            if (t.id <= 0) {
                (*results)[i] = head + QStringLiteral("not connected (%1)").arg(t.error);
                continue;
            }
            ++*left;
        }
        if (*left == 0) return report();
        for (qsizetype i = 0; i < targets->size(); ++i) {
            const Target t = targets->at(i);
            if (t.id <= 0) continue;
            const QString head = targets->size() > 1 ? QStringLiteral("\"%1\": ").arg(t.label) : QString();
            settleLogin(t.id, login && !t.askLogin, timeoutMs, [this, i, t, head, results, left, ready, report](const QString &text, bool ok) {
                (*results)[i] = head + QStringLiteral("session %1 (%2) %3").arg(t.id).arg(t.how, text) + QLatin1Char('\n') +
                                deviceContext(sessionInfo(t.id));
                if (ok) *ready << t.id;
                if (--*left == 0) report();
            });
        }
    };

    // Reconnect the closed panes (after one confirmation for the "ask" ones), then open the others.
    auto openThen = [this, targets, toOpen, openSlots, sideBySide, finishAll] {
        if (toOpen.isEmpty()) return finishAll();
        auto placed = [targets, openSlots, finishAll](const QList<int> &ids, const QString &error) {
            for (qsizetype i = 0; i < openSlots.size(); ++i) {
                Target &t = (*targets)[openSlots.at(i)];
                t.id = i < ids.size() ? ids.at(i) : 0;
                if (t.id <= 0) t.error = error.isEmpty() ? QStringLiteral("not opened") : error;
            }
            finishAll();
        };
        if (toOpen.size() == 1) {
            m_host->openSaved(toOpen.first(), [placed](int id, const QString &error) { placed({std::max(0, id)}, error); });
        } else {
            m_host->openSavedMany(toOpen, sideBySide, placed);
        }
    };
    QList<int> reconnect, ask;
    for (const Target &t : *targets) {
        if (!t.reconnect) continue;
        const auto it = std::find_if(open.cbegin(), open.cend(), [&](const SessionInfo &s) { return s.id == t.id; });
        if (it == open.cend()) continue;
        if (it->access == Access::ReadOnly) continue;  // reported as disconnected
        reconnect << t.id;
        if (it->access == Access::Ask) ask << t.id;
    }
    auto go = [this, targets, reconnect, openThen, connected](bool ok) {
        if (!ok) return connected({}, QStringLiteral("The user refused to reconnect."), true);
        for (int id : reconnect) {
            if (!m_host->reconnect(id)) {
                for (Target &t : *targets) {
                    if (t.id == id) t.how = QStringLiteral("could not be reconnected");
                }
            }
        }
        openThen();
    };
    if (ask.isEmpty()) go(true);
    else m_host->approveMany(ask, QStringLiteral("[Reconnect]"), go);
}

QByteArray offlineReply(const QByteArray &requestLine, const QString &why) {
    const QJsonObject request = QJsonDocument::fromJson(requestLine).object();
    if (!request.contains(QStringLiteral("id"))) return {};
    const QJsonValue id = request.value(QStringLiteral("id"));
    const QString method = request.value(QStringLiteral("method")).toString();
    QJsonObject reply;
    if (method == QLatin1String("initialize")) {
        reply = response(id, initializeResult(request.value(QStringLiteral("params")).toObject()));
    } else if (method == QLatin1String("ping")) {
        reply = response(id, {});
    } else if (method == QLatin1String("tools/list")) {
        reply = response(id, {{QStringLiteral("tools"), toolList()}});
    } else if (method == QLatin1String("tools/call")) {
        reply = response(id, toolError(why));
    } else {
        reply = errorResponse(id, -32601, QStringLiteral("Method not found"));
    }
    return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

// --- HTTP -------------------------------------------------------------------

Parse parseHttp(QByteArray &buffer, HttpRequest &out) {
    constexpr qsizetype MaxHeader = 16 * 1024;
    constexpr qsizetype MaxBody = 1024 * 1024;
    const qsizetype end = buffer.indexOf("\r\n\r\n");
    if (end < 0) return buffer.size() > MaxHeader ? Parse::Bad : Parse::Incomplete;
    if (end > MaxHeader) return Parse::Bad;
    const QList<QByteArray> lines = buffer.left(end).split('\n');
    const QList<QByteArray> first = lines.first().trimmed().split(' ');
    if (first.size() != 3 || !first.at(2).startsWith("HTTP/1.")) return Parse::Bad;
    HttpRequest request;
    request.method = first.at(0);
    request.path = first.at(1);
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray &l = lines.at(i);
        const qsizetype colon = l.indexOf(':');
        if (colon <= 0) return Parse::Bad;
        request.headers.insert(l.left(colon).trimmed().toLower(), l.mid(colon + 1).trimmed());
    }
    const QByteArray encoding = request.headers.value("transfer-encoding").toLower();
    if (!encoding.isEmpty()) {
        // Chunked body (some proxies forward requests this way).
        if (encoding != "chunked" || request.headers.contains("content-length")) return Parse::Bad;
        QByteArray body;
        qsizetype pos = end + 4;
        for (;;) {
            const qsizetype lineEnd = buffer.indexOf("\r\n", pos);
            if (lineEnd < 0) return buffer.size() - pos > 32 ? Parse::Bad : Parse::Incomplete;
            QByteArray sizeText = buffer.mid(pos, lineEnd - pos);
            if (const qsizetype semi = sizeText.indexOf(';'); semi >= 0) sizeText.truncate(semi);
            bool ok = false;
            const qint64 chunk = sizeText.trimmed().toLongLong(&ok, 16);
            if (!ok || chunk < 0 || body.size() + chunk > MaxBody) return Parse::Bad;
            pos = lineEnd + 2;
            if (chunk == 0) {
                // No trailers expected: the empty line ends the request.
                if (buffer.size() < pos + 2) return Parse::Incomplete;
                if (buffer.mid(pos, 2) != "\r\n") return Parse::Bad;
                pos += 2;
                break;
            }
            if (buffer.size() < pos + chunk + 2) return Parse::Incomplete;
            body += buffer.mid(pos, chunk);
            if (buffer.mid(pos + chunk, 2) != "\r\n") return Parse::Bad;
            pos += chunk + 2;
        }
        request.body = std::move(body);
        buffer.remove(0, pos);
        out = std::move(request);
        return Parse::Complete;
    }
    bool ok = true;
    const QByteArray lengthText = request.headers.value("content-length", "0");
    const qint64 length = lengthText.toLongLong(&ok);
    if (!ok || length < 0 || length > MaxBody) return Parse::Bad;
    if (buffer.size() < end + 4 + length) return Parse::Incomplete;
    request.body = buffer.mid(end + 4, length);
    buffer.remove(0, end + 4 + length);
    out = std::move(request);
    return Parse::Complete;
}

namespace {
bool sameSecret(const QByteArray &given, const QByteArray &expected) {
    if (expected.isEmpty() || given.size() != expected.size()) return false;
    unsigned char diff = 0;  // constant time
    for (qsizetype i = 0; i < given.size(); ++i) diff |= static_cast<unsigned char>(given.at(i) ^ expected.at(i));
    return diff == 0;
}
}  // namespace

int checkHttp(const HttpRequest &request, const QByteArray &token, quint16 port, const QByteArray &remoteSecret) {
    QByteArray path = request.path;
    if (const qsizetype q = path.indexOf('?'); q >= 0) path.truncate(q);
    const bool remote = path.startsWith("/mcp/");
    if (path != "/mcp" && !remote) return 404;
    // The Host must be local: a rebound DNS name shows there. The tunnel
    // rewrites it to 127.0.0.1:<port> (cloudflared --http-host-header).
    const QByteArray host = request.headers.value("host");
    const QByteArray p = QByteArray::number(port);
    if (host != "127.0.0.1:" + p && host != "localhost:" + p) return 403;
    if (remote) {
        if (!sameSecret(path.mid(5), remoteSecret)) return 404;  // do not tell a wrong secret from no page
        // Claude's servers send no Origin; a web page always does.
        const QByteArray origin = request.headers.value("origin");
        if (!origin.isEmpty() && origin != "https://claude.ai" && origin != "https://claude.com") return 403;
        return 0;
    }
    // A web page cannot reach the local endpoint: browsers always send Origin.
    if (request.headers.contains("origin")) return 403;
    return sameSecret(request.headers.value("authorization"), "Bearer " + token) && !token.isEmpty() ? 0 : 401;
}

QByteArray httpResponse(int status, const QByteArray &body, const QByteArray &contentType) {
    static const QHash<int, QByteArray> reasons{{200, "OK"},          {202, "Accepted"},  {400, "Bad Request"},
                                                {401, "Unauthorized"}, {403, "Forbidden"}, {404, "Not Found"},
                                                {405, "Method Not Allowed"}};
    QByteArray r = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reasons.value(status, "Error") + "\r\n";
    if (!body.isEmpty()) r += "Content-Type: " + contentType + "\r\n";
    if (status == 405) r += "Allow: POST\r\n";
    r += "Content-Length: " + QByteArray::number(body.size()) + "\r\nCache-Control: no-store\r\n\r\n" + body;
    return r;
}

QByteArray newToken() {
    QByteArray bytes(32, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(bytes.data()), bytes.size() / 4);
    return bytes.toHex();
}

}  // namespace mcp
