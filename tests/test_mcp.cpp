// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Claude Code bridge: JSON-RPC tools, password rules, HTTP checks.
#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTimer>

#include "app/CloudTunnel.h"
#include "app/McpProtocol.h"
#include "app/McpStdioBridge.h"

namespace {

QCoreApplication &app() {
    static int argc = 1;
    static char name[] = "mcp-tests";
    static char *argv[] = {name, nullptr};
    static QCoreApplication *instance = QCoreApplication::instance() ? nullptr : new QCoreApplication(argc, argv);
    return instance ? *instance : *QCoreApplication::instance();
}

// A fake terminal: what is sent is echoed, and "show version" prints a line.
class FakeHost : public mcp::Host {
public:
    QStringList screen{QStringLiteral("Switch>")};
    std::uint64_t revision = 1;
    mcp::Access access = mcp::Access::Full;
    bool approveAnswer = true;
    int approvals = 0;
    QByteArray sent;
    bool ignoreCtrlU = false;     // FS FSOS 2.2: Ctrl+U does nothing
    bool ignoreBackspace = false; // and a device that ignores BS/DEL too

    QList<mcp::SessionInfo> sessions() const override {
        mcp::SessionInfo s;
        s.id = 7;
        s.title = QStringLiteral("COM4");
        s.kind = QStringLiteral("serial");
        s.running = true;
        s.access = access;
        return {s};
    }
    bool text(int id, std::int64_t from, int maxLines, mcp::Text &out) const override {
        if (id != 7) return false;
        out.cursorLine = screen.size() - 1;
        out.revision = revision;
        std::int64_t first = from < 0 ? out.cursorLine - maxLines + 1 : from;
        first = std::max<std::int64_t>({first, out.cursorLine - maxLines + 1, 0});
        out.first = first;
        out.lines = screen.mid(int(first));
        return true;
    }
    bool send(int id, const QByteArray &data) override {
        if (id != 7) return false;
        sent += data;
        if (data.endsWith('\r')) {
            screen.last() += QString::fromUtf8(data.chopped(1));
            if (data == "show version\r") screen << QStringLiteral("KT-NOS 1.2");
            if (data == "show run\r") screen << QStringLiteral("!") << QStringLiteral("!") << QStringLiteral("vlan 254") << QString() << QString();
            if (data == "bad\r") screen << QStringLiteral("% Invalid input detected");
            screen << QStringLiteral("Switch>");
            ++revision;
        } else if (data.endsWith('?')) {  // context help, then the partial command again
            const QString partial = QString::fromUtf8(data.chopped(1));
            screen.last() += partial;
            screen << QStringLiteral("  edge   Edge port") << QStringLiteral("Switch>") + partial;
            ++revision;
        } else if (data == "\x15") {
            if (!ignoreCtrlU) {
                screen.last() = QStringLiteral("Switch>");
                ++revision;
            }
        } else if (!data.isEmpty() && (data.count(char(0x08)) == data.size() || data.count(char(0x7f)) == data.size())) {
            if (!ignoreBackspace) {
                for (int i = 0; i < data.size() && screen.last().size() > 7; ++i) screen.last().chop(1);
                ++revision;
            }
        }
        return true;
    }
    void approve(int, const QString &, std::function<void(bool)> done) override {
        ++approvals;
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
    while (!done && QDateTime::currentMSecsSinceEpoch() < end) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    EXPECT_TRUE(done);
    return result;
}

QString textOf(const QJsonObject &result) {
    return result.value(QStringLiteral("content")).toArray().at(0).toObject().value(QStringLiteral("text")).toString();
}

bool isError(const QJsonObject &result) {
    return result.value(QStringLiteral("isError")).toBool();
}

}  // namespace

TEST(Mcp, PasswordPrompts) {
    EXPECT_TRUE(mcp::isPasswordPrompt(QStringLiteral("Password:")));
    EXPECT_TRUE(mcp::isPasswordPrompt(QStringLiteral("admin@10.0.0.1's password: ")));
    EXPECT_TRUE(mcp::isPasswordPrompt(QStringLiteral("Enter passphrase for key 'id':")));
    EXPECT_TRUE(mcp::isPasswordPrompt(QStringLiteral("Mot de passe :")));
    EXPECT_TRUE(mcp::isPasswordPrompt(QStringLiteral("Enter new password again:")));
    EXPECT_FALSE(mcp::isPasswordPrompt(QStringLiteral("Switch(config)#enable secret 5 x")));
    EXPECT_FALSE(mcp::isPasswordPrompt(QStringLiteral("Switch#")));
    EXPECT_FALSE(mcp::isPasswordPrompt(QStringLiteral("Username:")));
}

TEST(Mcp, SecretsAreMasked) {
    EXPECT_EQ(mcp::maskSecrets(QStringLiteral("username admin password 7 0822455D0A16")),
              QStringLiteral("username admin password 7 ********"));
    EXPECT_EQ(mcp::maskSecrets(QStringLiteral("enable secret 5 $1$abc$def")), QStringLiteral("enable secret 5 ********"));
    EXPECT_EQ(mcp::maskSecrets(QStringLiteral("snmp-server community public ro")),
              QStringLiteral("snmp-server community ********"));
    EXPECT_EQ(mcp::maskSecrets(QStringLiteral("Password: hunter2")), QStringLiteral("Password: ********"));
    EXPECT_EQ(mcp::maskSecrets(QStringLiteral("username \"admin\" secret sha256 TWpFeU16Sm1NamszWVRVM1lUVmh=")),
              QStringLiteral("username \"admin\" secret ********"));
    EXPECT_EQ(mcp::maskSecrets(QStringLiteral("radius host 10.1.0.28 auth-port 1812 key 9PTm8xa0== priority 1")),
              QStringLiteral("radius host 10.1.0.28 auth-port 1812 key ********"));
    EXPECT_FALSE(mcp::containsSecret(QStringLiteral("crypto key generate rsa")));
    EXPECT_EQ(mcp::maskSecrets(QStringLiteral("interface eth-0-1")), QStringLiteral("interface eth-0-1"));
    EXPECT_TRUE(mcp::containsSecret(QStringLiteral("username nathan password Secret123")));
    EXPECT_FALSE(mcp::containsSecret(QStringLiteral("show running-config")));
}

TEST(Mcp, NamedKeys) {
    bool ok = false;
    EXPECT_EQ(mcp::namedKey(QStringLiteral("ctrl+c"), &ok), QByteArray("\x03"));
    EXPECT_TRUE(ok);
    EXPECT_EQ(mcp::namedKey(QStringLiteral("Ctrl+Z"), &ok), QByteArray("\x1a"));
    EXPECT_EQ(mcp::namedKey(QStringLiteral("up"), &ok), QByteArray("\x1b[A"));
    EXPECT_EQ(mcp::namedKey(QStringLiteral("enter"), &ok), QByteArray("\r"));
    mcp::namedKey(QStringLiteral("?"), &ok);
    EXPECT_FALSE(ok);
}

TEST(Mcp, InitializeAndListTools) {
    app();
    FakeHost host;
    mcp::Protocol protocol(&host);
    QJsonObject init;
    protocol.handle({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), 0},
                     {QStringLiteral("method"), QStringLiteral("initialize")},
                     {QStringLiteral("params"), QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18")}}}},
                    [&](const QJsonObject &r) { init = r; });
    EXPECT_EQ(init[QStringLiteral("result")][QStringLiteral("protocolVersion")].toString(), QStringLiteral("2025-06-18"));

    bool notified = false;
    protocol.handle({{QStringLiteral("method"), QStringLiteral("notifications/initialized")}},
                    [&](const QJsonObject &r) { notified = r.isEmpty(); });
    EXPECT_TRUE(notified);

    QJsonObject tools;
    protocol.handle({{QStringLiteral("id"), 2}, {QStringLiteral("method"), QStringLiteral("tools/list")}},
                    [&](const QJsonObject &r) { tools = r; });
    EXPECT_EQ(tools[QStringLiteral("result")][QStringLiteral("tools")].toArray().size(), 20);
}

TEST(Mcp, ListReadAndSend) {
    app();
    FakeHost host;
    mcp::Protocol protocol(&host);
    protocol.settleMs = 50;
    protocol.pollMs = 10;

    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("list_sessions"), {})).contains(QStringLiteral("COM4")));
    EXPECT_EQ(textOf(call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), 7}})), QStringLiteral("Switch>"));

    const QJsonObject r = call(protocol, QStringLiteral("send_line"),
                               {{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("show version")}});
    EXPECT_FALSE(isError(r));
    EXPECT_EQ(textOf(r), QStringLiteral("KT-NOS 1.2\nSwitch>"));

    EXPECT_FALSE(isError(call(protocol, QStringLiteral("send_keys"),
                              {{QStringLiteral("session"), 7},
                               {QStringLiteral("keys"), QJsonArray{QStringLiteral("show "), QStringLiteral("?")}},
                               {QStringLiteral("wait_seconds"), 0.1}})));
    EXPECT_TRUE(host.sent.endsWith("show ?"));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), 99}})));
}

TEST(Mcp, AccessLevels) {
    app();
    FakeHost host;
    mcp::Protocol protocol(&host);
    protocol.settleMs = 20;
    protocol.pollMs = 5;
    const QJsonObject args{{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("show clock")}};

    host.access = mcp::Access::ReadOnly;
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("send_line"), args)));
    EXPECT_TRUE(host.sent.isEmpty());

    host.access = mcp::Access::Ask;
    host.approveAnswer = false;
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("send_line"), args)));
    EXPECT_EQ(host.approvals, 1);
    EXPECT_TRUE(host.sent.isEmpty());
    host.approveAnswer = true;
    EXPECT_FALSE(isError(call(protocol, QStringLiteral("send_line"), args)));
    EXPECT_EQ(host.sent, QByteArray("show clock\r"));

    host.access = mcp::Access::Hidden;
    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("list_sessions"), {})).contains(QStringLiteral("No terminal")));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), 7}})));
}

TEST(Mcp, NeverTypesPasswords) {
    app();
    FakeHost host;
    mcp::Protocol protocol(&host);
    protocol.settleMs = 20;
    protocol.pollMs = 5;

    // A command carrying a secret, or a newline (two commands), is refused.
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("send_line"),
                             {{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("username a password Foo1")}})));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("send_line"),
                             {{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("enable\rFoo")}})));
    EXPECT_TRUE(host.sent.isEmpty());

    // At a password prompt: nothing but the keys that leave it.
    host.screen << QStringLiteral("Password:");
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("send_line"),
                             {{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("admin")}})));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("send_keys"),
                             {{QStringLiteral("session"), 7}, {QStringLiteral("keys"), QJsonArray{QStringLiteral("abc")}}})));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("send_keys"),
                             {{QStringLiteral("session"), 7}, {QStringLiteral("keys"), QJsonArray{QStringLiteral("enter")}}})));
    EXPECT_TRUE(host.sent.isEmpty());
    EXPECT_FALSE(isError(call(protocol, QStringLiteral("send_keys"),
                              {{QStringLiteral("session"), 7},
                               {QStringLiteral("keys"), QJsonArray{QStringLiteral("ctrl+c")}},
                               {QStringLiteral("wait_seconds"), 0.05}})));
    EXPECT_EQ(host.sent, QByteArray("\x03"));
    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), 7}}))
                    .contains(QStringLiteral("wait_for_user")));

    // What Claude reads is masked.
    host.screen = QStringList{QStringLiteral("username admin password 7 0822455D0A16"), QStringLiteral("Switch#")};
    const QString out = textOf(call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), 7}}));
    EXPECT_FALSE(out.contains(QStringLiteral("0822455D0A16")));
}

TEST(Mcp, HttpParsing) {
    QByteArray buffer = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:47821\r\nContent-Length: 2\r\n\r\n{}GET";
    mcp::HttpRequest request;
    ASSERT_EQ(mcp::parseHttp(buffer, request), mcp::Parse::Complete);
    EXPECT_EQ(request.method, QByteArray("POST"));
    EXPECT_EQ(request.body, QByteArray("{}"));
    EXPECT_EQ(buffer, QByteArray("GET"));
    EXPECT_EQ(mcp::parseHttp(buffer, request), mcp::Parse::Incomplete);

    QByteArray big = "POST /mcp HTTP/1.1\r\nContent-Length: 99999999\r\n\r\n";
    EXPECT_EQ(mcp::parseHttp(big, request), mcp::Parse::Bad);
    QByteArray junk = "hello\r\n\r\n";
    EXPECT_EQ(mcp::parseHttp(junk, request), mcp::Parse::Bad);
}

TEST(Mcp, HttpChecks) {
    const QByteArray token = mcp::newToken();
    EXPECT_EQ(token.size(), 64);
    EXPECT_NE(token, mcp::newToken());
    mcp::HttpRequest r;
    r.method = "POST";
    r.path = "/mcp";
    r.headers.insert("host", "127.0.0.1:47821");
    r.headers.insert("authorization", "Bearer " + token);
    EXPECT_EQ(mcp::checkHttp(r, token, 47821), 0);

    mcp::HttpRequest wrongToken = r;
    wrongToken.headers.insert("authorization", "Bearer " + mcp::newToken());
    EXPECT_EQ(mcp::checkHttp(wrongToken, token, 47821), 401);
    mcp::HttpRequest noToken = r;
    noToken.headers.remove("authorization");
    EXPECT_EQ(mcp::checkHttp(noToken, token, 47821), 401);
    EXPECT_EQ(mcp::checkHttp(r, QByteArray(), 47821), 401);

    mcp::HttpRequest browser = r;  // a web page trying to reach the server
    browser.headers.insert("origin", "https://evil.example");
    EXPECT_EQ(mcp::checkHttp(browser, token, 47821), 403);
    mcp::HttpRequest rebinding = r;
    rebinding.headers.insert("host", "evil.example:47821");
    EXPECT_EQ(mcp::checkHttp(rebinding, token, 47821), 403);
    mcp::HttpRequest otherPath = r;
    otherPath.path = "/";
    EXPECT_EQ(mcp::checkHttp(otherPath, token, 47821), 404);
}

TEST(Mcp, HttpChunkedBody) {
    QByteArray buffer = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:47821\r\nTransfer-Encoding: chunked\r\n\r\n"
                        "4\r\n{\"a\"\r\n3;x=y\r\n:1}\r\n0\r\n\r\nNEXT";
    mcp::HttpRequest request;
    ASSERT_EQ(mcp::parseHttp(buffer, request), mcp::Parse::Complete);
    EXPECT_EQ(request.body, QByteArray("{\"a\":1}"));
    EXPECT_EQ(buffer, QByteArray("NEXT"));

    QByteArray partial = "POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n4\r\n{\"a";
    EXPECT_EQ(mcp::parseHttp(partial, request), mcp::Parse::Incomplete);
    QByteArray badSize = "POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n";
    EXPECT_EQ(mcp::parseHttp(badSize, request), mcp::Parse::Bad);
    QByteArray huge = "POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\nFFFFFFF\r\n";
    EXPECT_EQ(mcp::parseHttp(huge, request), mcp::Parse::Bad);
    QByteArray gzip = "POST /mcp HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\n";
    EXPECT_EQ(mcp::parseHttp(gzip, request), mcp::Parse::Bad);
}

TEST(Mcp, HttpRemoteAccess) {
    const QByteArray token = mcp::newToken();
    const QByteArray secret = mcp::newToken();
    mcp::HttpRequest r;
    r.method = "POST";
    r.path = "/mcp/" + secret;
    r.headers.insert("host", "127.0.0.1:47821");  // set by the tunnel
    EXPECT_EQ(mcp::checkHttp(r, token, 47821, secret), 0);
    EXPECT_EQ(mcp::checkHttp(r, token, 47821), 404);  // cloud access off
    mcp::HttpRequest wrong = r;
    wrong.path = "/mcp/" + mcp::newToken();
    EXPECT_EQ(mcp::checkHttp(wrong, token, 47821, secret), 404);
    wrong.path = "/mcp/";
    EXPECT_EQ(mcp::checkHttp(wrong, token, 47821, secret), 404);
    mcp::HttpRequest claude = r;
    claude.headers.insert("origin", "https://claude.ai");
    EXPECT_EQ(mcp::checkHttp(claude, token, 47821, secret), 0);
    mcp::HttpRequest page = r;
    page.headers.insert("origin", "https://evil.example");
    EXPECT_EQ(mcp::checkHttp(page, token, 47821, secret), 403);
    mcp::HttpRequest rebinding = r;
    rebinding.headers.insert("host", "abc.trycloudflare.com");
    EXPECT_EQ(mcp::checkHttp(rebinding, token, 47821, secret), 403);
    // The local endpoint still needs the token, even with cloud access on.
    mcp::HttpRequest local = r;
    local.path = "/mcp";
    EXPECT_EQ(mcp::checkHttp(local, token, 47821, secret), 401);
}

TEST(Mcp, StdioBridgeResponses) {
    QByteArray buffer = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}HTTP/1.1";
    int status = 0;
    QByteArray body;
    bool bad = false;
    ASSERT_TRUE(mcp::parseHttpResponse(buffer, status, body, bad));
    EXPECT_EQ(status, 200);
    EXPECT_EQ(body, QByteArray("{}"));
    EXPECT_EQ(buffer, QByteArray("HTTP/1.1"));
    EXPECT_FALSE(mcp::parseHttpResponse(buffer, status, body, bad));
    EXPECT_FALSE(bad);

    QByteArray accepted = "HTTP/1.1 202 Accepted\r\nContent-Length: 0\r\n\r\n";
    ASSERT_TRUE(mcp::parseHttpResponse(accepted, status, body, bad));
    EXPECT_EQ(status, 202);
    EXPECT_TRUE(body.isEmpty());
    QByteArray junk = "hello\r\n\r\n";
    EXPECT_FALSE(mcp::parseHttpResponse(junk, status, body, bad));
    EXPECT_TRUE(bad);

    const QByteArray error = mcp::unreachableReply(R"({"jsonrpc":"2.0","id":7,"method":"tools/list"})", QStringLiteral("off"));
    const QJsonObject o = QJsonDocument::fromJson(error).object();
    EXPECT_EQ(o.value(QStringLiteral("id")).toInt(), 7);
    EXPECT_EQ(o.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString(), QStringLiteral("off"));
    EXPECT_TRUE(mcp::unreachableReply(R"({"jsonrpc":"2.0","method":"notifications/initialized"})", QStringLiteral("off")).isEmpty());
}

TEST(Mcp, TunnelAddress) {
    const QString log = QStringLiteral(
        "2026-11-24T13:40:00Z INF |  Your quick Tunnel has been created! Visit it at (it may take some time to be reachable):  |\n"
        "2026-11-24T13:40:00Z INF |  https://quiet-river-fox-12.trycloudflare.com                                     |\n");
    EXPECT_EQ(CloudTunnel::parseUrl(log), QStringLiteral("https://quiet-river-fox-12.trycloudflare.com"));
    EXPECT_TRUE(CloudTunnel::parseUrl(QStringLiteral("failed to request https://api.trycloudflare.com/tunnel")).isEmpty());
    EXPECT_TRUE(CloudTunnel::parseUrl(QStringLiteral("https://a.trycloudflare.com.evil.example")).isEmpty());
    EXPECT_TRUE(CloudTunnel::parseUrl(QStringLiteral("https://evil.example/x.trycloudflare.com")).isEmpty());
}

TEST(Mcp, Prompts) {
    EXPECT_TRUE(mcp::isCommandPrompt(QStringLiteral("C38-SW-01#")));
    EXPECT_TRUE(mcp::isCommandPrompt(QStringLiteral("C38-SW-01(config-if-range-mgi1-6)#")));
    EXPECT_TRUE(mcp::isCommandPrompt(QStringLiteral("Switch>")));
    EXPECT_TRUE(mcp::isCommandPrompt(QStringLiteral("nathan@srv:~$ ")));
    EXPECT_TRUE(mcp::isCommandPrompt(QStringLiteral(R"(PS C:\Users\WitzN>)")));
    EXPECT_FALSE(mcp::isCommandPrompt(QStringLiteral("Password:")));
    EXPECT_FALSE(mcp::isCommandPrompt(QStringLiteral("  vlan 254")));
    EXPECT_TRUE(mcp::isErrorLine(QStringLiteral("% Invalid input detected at '^' marker.")));
    EXPECT_TRUE(mcp::isErrorLine(QStringLiteral("Unknown command")));
    EXPECT_FALSE(mcp::isErrorLine(QStringLiteral("errdisable recovery")));
    EXPECT_FALSE(mcp::isErrorLine(QStringLiteral("Success")));
}

TEST(Mcp, CompactOutput) {
    const QStringList lines{QStringLiteral("SW# show run"), QStringLiteral("!"), QStringLiteral("!"),
                            QStringLiteral("hostname SW"), QString(), QString(), QStringLiteral("snmp community public ro"),
                            QStringLiteral("interface mgi1   "), QStringLiteral("SW#")};
    mcp::Format f;
    f.command = QStringLiteral("show run");
    EXPECT_EQ(mcp::formatOutput(lines, f),
              QStringLiteral("hostname SW\n\nsnmp community ********\ninterface mgi1\nSW#"));
    f.filter = QStringLiteral("^interface");
    EXPECT_EQ(mcp::formatOutput(lines, f), QStringLiteral("interface mgi1\nSW#"));

    QStringList many;
    for (int i = 0; i < 1000; ++i) many << QStringLiteral("line %1 with some text").arg(i);
    mcp::Format small;
    small.maxChars = 2000;
    const QString capped = mcp::formatOutput(many, small);
    EXPECT_LE(capped.size(), 2200);
    EXPECT_TRUE(capped.contains(QStringLiteral("lines cut")));
    EXPECT_TRUE(capped.startsWith(QStringLiteral("line 0 ")));
    EXPECT_TRUE(capped.endsWith(QStringLiteral("line 999 with some text")));
}

TEST(Mcp, BatchHelpAndFollow) {
    app();
    FakeHost host;
    mcp::Protocol protocol(&host);
    protocol.settleMs = 50;
    protocol.promptSettleMs = 10;
    protocol.pollMs = 5;

    // A batch is one confirmation and stops at the first error.
    host.access = mcp::Access::Ask;
    QJsonObject r = call(protocol, QStringLiteral("run_commands"),
                         {{QStringLiteral("session"), 7},
                          {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version"), QStringLiteral("bad"),
                                                                  QStringLiteral("show run")}}});
    EXPECT_EQ(host.approvals, 1);
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("> show version\nKT-NOS 1.2")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Stopped at this error: 1 command")));
    EXPECT_FALSE(host.sent.contains("show run"));

    // Nothing new since that call.
    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), 7}, {QStringLiteral("new_only"), true}}))
                    .startsWith(QStringLiteral("[Nothing new.]")));

    // Help: no confirmation, the line is cleared afterwards.
    r = call(protocol, QStringLiteral("help"), {{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("spanning-tree ")}});
    EXPECT_EQ(host.approvals, 1);
    EXPECT_EQ(textOf(r), QStringLiteral("  edge   Edge port"));
    EXPECT_EQ(host.screen.last(), QStringLiteral("Switch>"));

    // A device that ignores Ctrl+U (FS S3400, FSOS 2.2.0F): Backspaces empty the line.
    host.ignoreCtrlU = true;
    r = call(protocol, QStringLiteral("help"), {{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("spanning-tree mode ")}});
    EXPECT_EQ(textOf(r), QStringLiteral("  edge   Edge port"));
    EXPECT_EQ(host.screen.last(), QStringLiteral("Switch>"));
    EXPECT_TRUE(host.sent.contains(QByteArray(19, char(0x08))));

    // Nothing clears the line: said in the result.
    host.ignoreBackspace = true;
    r = call(protocol, QStringLiteral("help"), {{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("vlan ")}});
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("WARNING: the device did not clear")));
    EXPECT_EQ(host.screen.last(), QStringLiteral("Switch>vlan "));
    host.ignoreCtrlU = host.ignoreBackspace = false;
    host.screen.last() = QStringLiteral("Switch>");

    // run_commands with "lldp ?" (C24-SW-01, 09.12): the help, never Enter on the
    // line the device types again, then the next command on a clean line.
    host.access = mcp::Access::Full;
    host.sent.clear();
    r = call(protocol, QStringLiteral("run_commands"),
             {{QStringLiteral("session"), 7}, {QStringLiteral("commands"), QJsonArray{QStringLiteral("lldp ?"), QStringLiteral("show version")}}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_FALSE(host.sent.contains("lldp \r"));
    EXPECT_FALSE(host.sent.contains("lldp ?\r"));
    EXPECT_TRUE(host.sent.contains("lldp ?\x15"));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("> lldp ?\n  edge   Edge port"))) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("KT-NOS 1.2")));
    EXPECT_TRUE(host.screen.contains(QStringLiteral("Switch>show version")));
    // send_line too, and a device that keeps the line typed: stop, say it.
    host.ignoreCtrlU = host.ignoreBackspace = true;
    r = call(protocol, QStringLiteral("run_commands"),
             {{QStringLiteral("session"), 7}, {QStringLiteral("commands"), QJsonArray{QStringLiteral("vlan ?"), QStringLiteral("show version")}}});
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("WARNING: the device did not clear")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Stopped: 1 command(s) not sent")));
    EXPECT_FALSE(host.sent.contains("vlan \r"));
    host.ignoreCtrlU = host.ignoreBackspace = false;
    host.screen.last() = QStringLiteral("Switch>");
    r = call(protocol, QStringLiteral("send_line"), {{QStringLiteral("session"), 7}, {QStringLiteral("text"), QStringLiteral("?")}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.screen.last(), QStringLiteral("Switch>"));
    EXPECT_FALSE(host.sent.endsWith("\r"));
    host.access = mcp::Access::Ask;

    // A secret in a batch: nothing is sent.
    host.access = mcp::Access::Full;
    const QByteArray before = host.sent;
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("run_commands"),
                             {{QStringLiteral("session"), 7},
                              {QStringLiteral("commands"), QJsonArray{QStringLiteral("configure"),
                                                                      QStringLiteral("username admin secret Foo")}}})));
    EXPECT_EQ(host.sent, before);
}

TEST(Mcp, WaitForUser) {
    app();
    FakeHost host;
    mcp::Protocol protocol(&host);
    protocol.settleMs = 50;
    protocol.promptSettleMs = 10;
    protocol.pollMs = 5;
    host.screen << QStringLiteral("Password:");
    QTimer::singleShot(100, [&host] {  // the user types the password
        host.screen << QStringLiteral("Switch#");
        ++host.revision;
    });
    const QJsonObject r = call(protocol, QStringLiteral("wait_for_user"),
                               {{QStringLiteral("session"), 7}, {QStringLiteral("timeout_seconds"), 3}});
    EXPECT_FALSE(isError(r));
    EXPECT_FALSE(textOf(r).contains(QStringLiteral("not answered")));
    EXPECT_TRUE(textOf(r).endsWith(QStringLiteral("Switch#")));
}

TEST(Mcp, FileServerTool) {
    app();
    struct Host : FakeHost {
        QString action;
        void fileServer(const QString &a, const QJsonObject &, std::function<void(const QString &, bool)> done) override {
            action = a;
            done(QStringLiteral("TFTP on 0.0.0.0 port 69"), false);
        }
    } host;
    mcp::Protocol protocol(&host);
    QJsonObject r = call(protocol, QStringLiteral("file_server"), {{QStringLiteral("action"), QStringLiteral("status")}});
    EXPECT_FALSE(isError(r));
    EXPECT_EQ(host.action, QStringLiteral("status"));
    EXPECT_EQ(textOf(r), QStringLiteral("TFTP on 0.0.0.0 port 69"));
    host.action.clear();
    r = call(protocol, QStringLiteral("file_server"), {{QStringLiteral("action"), QStringLiteral("delete")}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(host.action.isEmpty());  // unknown actions never reach FastShell

    FakeHost plain;  // a host without a file server
    mcp::Protocol other(&plain);
    EXPECT_TRUE(isError(call(other, QStringLiteral("file_server"), {{QStringLiteral("action"), QStringLiteral("start")}})));
}

namespace {

// Several fake switches: each echoes and answers "show version" with its name.
class FleetHost : public mcp::Host {
public:
    struct Pane {
        QString title;
        mcp::Access access = mcp::Access::Full;
        QStringList screen{QStringLiteral("SW>")};
        std::uint64_t revision = 1;
        bool running = true;
        QString saved;  // saved session name
    };
    QMap<int, Pane> panes;
    int approvals = 0;
    QString approvedText;
    QString notesText;
    QMap<int, QString> vaults;  // pane -> vault account Claude may use
    int vaultLogins = 0;
    QStringList saved{QStringLiteral("core-1"), QStringLiteral("core-2")};
    int opened = 0;
    int reconnects = 0;
    QStringList vaultAsked;  // account asked by each vault login ("" = the pane's)
    bool newPanesAskLogin = false;  // panes opened by openSaved start at "login as:"
    QMap<QString, QString> folderOf;  // saved session -> folder (default "Lab")
    // Panes whose device refuses the vault account (RADIUS reject), and whether
    // it then closes the connection (SSH after "Access denied").
    QSet<int> refuses;
    bool closeOnRefusal = false;
    bool reconnectAsksLogin = false;  // a reconnected pane starts at "login as:"
    int spaces = 0;                   // --More-- answered
    // What FastShell told the host, and what the host remembers (like the vault).
    QStringList refusedLog, acceptedLog;
    QMap<int, QString> refusedOn;  // pane -> date the pane's account was refused
    QList<mcp::VaultAccount> accounts;

    void loginRefused(int id, const QString &account) override {
        refusedLog << QStringLiteral("%1:%2").arg(id).arg(account);
        refusedOn[id] = QStringLiteral("2026-12-09 14:02");
    }
    void loginAccepted(int id, const QString &account) override {
        acceptedLog << QStringLiteral("%1:%2").arg(id).arg(account);
        refusedOn.remove(id);
    }
    QList<mcp::VaultAccount> vaultAccounts() const override { return accounts; }

    QList<mcp::SessionInfo> sessions() const override {
        QList<mcp::SessionInfo> list;
        for (auto it = panes.cbegin(); it != panes.cend(); ++it) {
            mcp::SessionInfo s;
            s.id = it.key();
            s.title = it->title;
            s.kind = QStringLiteral("ssh");
            s.running = it->running;
            s.access = it->access;
            s.vault = vaults.value(it.key());
            s.saved = it->saved;
            s.vaultAny = true;
            if (!s.vault.isEmpty()) s.vaultRefused = refusedOn.value(it.key());
            list << s;
        }
        return list;
    }
    bool isRunning(int id) const override { return panes.contains(id) && panes[id].running; }
    bool reconnect(int id) override {
        if (!panes.contains(id) || panes[id].running) return false;
        ++reconnects;
        panes[id].running = true;
        panes[id].screen << (reconnectAsksLogin ? QStringLiteral("login as:") : QStringLiteral("SW>"));
        ++panes[id].revision;
        return true;
    }
    QList<mcp::SavedSession> savedSessions() const override {
        QList<mcp::SavedSession> list;
        for (const QString &n : saved) {
            mcp::SavedSession s;
            s.name = n;
            s.folder = folderOf.value(n, QStringLiteral("Lab"));
            s.kind = QStringLiteral("ssh");
            s.target = QStringLiteral("10.0.0.") + n.right(1);
            list << s;
        }
        return list;
    }
    bool text(int id, std::int64_t from, int maxLines, mcp::Text &out) const override {
        if (!panes.contains(id)) return false;
        const Pane &p = panes[id];
        out.cursorLine = p.screen.size() - 1;
        out.revision = p.revision;
        std::int64_t first = from < 0 ? out.cursorLine - maxLines + 1 : from;
        first = std::max<std::int64_t>({first, out.cursorLine - maxLines + 1, 0});
        out.first = first;
        out.lines = p.screen.mid(int(first));
        return true;
    }
    bool send(int id, const QByteArray &data) override {
        if (!panes.contains(id)) return false;
        Pane &p = panes[id];
        if (data.endsWith('\r')) {
            const bool atPassword = mcp::isPasswordPrompt(p.screen.last());
            if (!atPassword) p.screen.last() += QString::fromUtf8(data.chopped(1));
            if (data == "show version\r") p.screen << QStringLiteral("Model of ") + p.title;
            if (data == "bad\r") p.screen << QStringLiteral("% Invalid input detected");
            if (data == "show mac\r") {  // FS: the pager right after the output, on the same line
                p.screen << QStringLiteral("0011.2233.4455 GigaEthernet0/1") << QStringLiteral("0011.2233.99A8 --More--");
                ++p.revision;
                return true;
            }
            if (data == "enable\r") {
                p.screen << QStringLiteral("Password:");
            } else if (atPassword) {
                p.screen << QStringLiteral("SW#");
            } else {
                p.screen << (p.screen.last().startsWith(QLatin1String("SW#")) ? QStringLiteral("SW#") : QStringLiteral("SW>"));
            }
            ++p.revision;
        } else if (data == " " && mcp::endsWithPager(p.screen.last())) {  // the next page
            ++spaces;
            p.screen.last() = mcp::withoutPager(p.screen.last()) + QStringLiteral(" GigaEthernet0/2");
            p.screen << QStringLiteral("SW>");
            ++p.revision;
        }
        return true;
    }
    void approve(int, const QString &, std::function<void(bool)> done) override { done(false); }
    void approveMany(const QList<int> &, const QString &what, std::function<void(bool)> done) override {
        ++approvals;
        approvedText = what;
        done(true);
    }
    // Types like FastShell: the user at "login as:", then the password.
    void vaultLogin(int id, const QString &account, std::function<void(const QString &, bool)> done) override {
        ++vaultLogins;
        vaultAsked << account;
        if (panes.contains(id) && refuses.contains(id)) {
            // The password is refused a moment after it was typed.
            Pane &p = panes[id];
            if (p.screen.last() == QLatin1String("login as:")) {
                p.screen.last() += QStringLiteral(" admin");
                p.screen << QStringLiteral("admin@10.0.0.1's password:");
                ++p.revision;
            }
            QTimer::singleShot(40, [this, id] {
                Pane &q = panes[id];
                q.screen << QStringLiteral("Access denied") << QStringLiteral("admin@10.0.0.1's password:");
                if (closeOnRefusal) q.running = false;
                ++q.revision;
            });
        } else if (panes.contains(id)) {
            Pane &p = panes[id];
            if (p.screen.last() == QLatin1String("login as:")) {
                p.screen.last() += QStringLiteral(" admin");
                p.screen << QStringLiteral("admin@10.0.0.1's password:");
                ++p.revision;
                // The password follows a moment later.
                QTimer::singleShot(30, [this, id] {
                    panes[id].screen << QStringLiteral("SW#");
                    ++panes[id].revision;
                });
            } else if (mcp::isPasswordPrompt(p.screen.last())) {
                p.screen << QStringLiteral("SW#");
                ++p.revision;
            }
        }
        done(QStringLiteral("typed"), false);
    }
    QString notes() const override { return notesText; }
    bool setNotes(const QString &text) override {
        notesText = text;
        return true;
    }
    void openSaved(const QString &name, std::function<void(int, const QString &)> done) override {
        if (!saved.contains(name)) return done(-1, QStringLiteral("unknown"));
        ++opened;
        Pane &p = panes[100 + opened];
        p.title = name;
        p.saved = name;
        p.screen = QStringList{newPanesAskLogin ? QStringLiteral("login as:") : QStringLiteral("SW>")};
        done(100 + opened, QString());
    }
};

}  // namespace

TEST(Mcp, RunOnSeveralSessions) {
    app();
    FleetHost host;
    host.panes[1].title = QStringLiteral("access-1");
    host.panes[2].title = QStringLiteral("access-2");
    host.panes[2].access = mcp::Access::Ask;
    host.panes[3].title = QStringLiteral("access-3");
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;

    const QJsonObject r = call(protocol, QStringLiteral("run_on_sessions"),
                               {{QStringLiteral("sessions"), QJsonArray{1, 2, 3}},
                                {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version")}}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    const QString out = textOf(r);
    EXPECT_TRUE(out.contains(QStringLiteral("=== 1 \"access-1\" ===")));
    EXPECT_TRUE(out.contains(QStringLiteral("Model of access-1")));
    EXPECT_TRUE(out.contains(QStringLiteral("Model of access-2")));
    EXPECT_TRUE(out.contains(QStringLiteral("Model of access-3")));
    EXPECT_LT(out.indexOf(QStringLiteral("access-1")), out.indexOf(QStringLiteral("access-3")));  // in order
    EXPECT_EQ(host.approvals, 1);  // one confirmation, only for the "ask" pane
    EXPECT_TRUE(host.approvedText.contains(QStringLiteral("access-2")));
    EXPECT_FALSE(host.approvedText.contains(QStringLiteral("access-1")));

    host.panes[3].access = mcp::Access::ReadOnly;
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("run_on_sessions"),
                             {{QStringLiteral("sessions"), QJsonArray{1, 3}},
                              {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version")}}})));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("run_on_sessions"),
                             {{QStringLiteral("sessions"), QJsonArray{1, 2}},
                              {QStringLiteral("commands"), QJsonArray{QStringLiteral("username a password x")}}})));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("run_on_sessions"),
                             {{QStringLiteral("sessions"), QJsonArray{1, 99}},
                              {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version")}}})));
}

TEST(Mcp, OpenSeveralSessions) {
    app();
    FleetHost host;
    mcp::Protocol protocol(&host);
    const QJsonObject r = call(protocol, QStringLiteral("open_sessions"),
                               {{QStringLiteral("names"), QJsonArray{QStringLiteral("core-1"), QStringLiteral("nope"),
                                                                     QStringLiteral("core-2")}}});
    ASSERT_FALSE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("\"core-1\": session 101")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("\"nope\": not opened")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("\"core-2\": session 102")));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("open_sessions"), {{QStringLiteral("names"), QJsonArray{}}})));
}

TEST(Mcp, Notes) {
    app();
    FleetHost host;
    mcp::Protocol protocol(&host);
    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("notes"), {{QStringLiteral("action"), QStringLiteral("read")}}))
                    .contains(QStringLiteral("No notes")));
    EXPECT_FALSE(isError(call(protocol, QStringLiteral("notes"),
                              {{QStringLiteral("action"), QStringLiteral("add")},
                               {QStringLiteral("text"), QStringLiteral("core-1 is the root bridge of VLAN 10")}})));
    EXPECT_FALSE(isError(call(protocol, QStringLiteral("notes"),
                              {{QStringLiteral("action"), QStringLiteral("add")},
                               {QStringLiteral("text"), QStringLiteral("access switches run KT-NOS")}})));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("notes"),
                             {{QStringLiteral("action"), QStringLiteral("add")},
                              {QStringLiteral("text"), QStringLiteral("enable secret 5 $1$abc")}})));
    const QString read = textOf(call(protocol, QStringLiteral("notes"), {{QStringLiteral("action"), QStringLiteral("read")}}));
    EXPECT_TRUE(read.contains(QStringLiteral("1. ")));
    EXPECT_TRUE(read.contains(QStringLiteral("2. ")));
    EXPECT_TRUE(read.contains(QStringLiteral("root bridge")));
    EXPECT_FALSE(isError(call(protocol, QStringLiteral("notes"),
                              {{QStringLiteral("action"), QStringLiteral("remove")}, {QStringLiteral("line"), 1}})));
    EXPECT_FALSE(host.notesText.contains(QStringLiteral("root bridge")));
    EXPECT_TRUE(host.notesText.contains(QStringLiteral("KT-NOS")));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("notes"),
                             {{QStringLiteral("action"), QStringLiteral("remove")}, {QStringLiteral("line"), 5}})));
}

TEST(Mcp, VaultLogin) {
    app();
    FleetHost host;
    host.panes[1].title = QStringLiteral("core-1");
    host.panes[1].screen = QStringList{QStringLiteral("login as:")};
    host.panes[2].title = QStringLiteral("other");
    host.vaults[1] = QStringLiteral("core admin");
    mcp::Protocol protocol(&host);
    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("list_sessions"), {})).contains(QStringLiteral("vault=\"core admin\"")));
    EXPECT_FALSE(isError(call(protocol, QStringLiteral("vault_login"), {{QStringLiteral("session"), 1}})));
    EXPECT_EQ(host.vaultLogins, 1);
    // No account Claude may use: the user logs in.
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("vault_login"), {{QStringLiteral("session"), 2}})));
    host.panes[1].access = mcp::Access::ReadOnly;
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("vault_login"), {{QStringLiteral("session"), 1}})));
    EXPECT_EQ(host.vaultLogins, 1);
}

TEST(Mcp, TerminalStatus) {
    using mcp::State;
    auto state = [](const QStringList &tail, bool running = true) { return mcp::terminalStatus(tail, running).state; };
    EXPECT_EQ(state({QStringLiteral("Switch#")}), State::Ready);
    EXPECT_EQ(mcp::terminalStatus({QStringLiteral("SW(config-if)#")}, true).mode, QStringLiteral("config"));
    EXPECT_EQ(mcp::terminalStatus({QStringLiteral("SW>")}, true).mode, QStringLiteral("user"));
    EXPECT_EQ(mcp::terminalStatus({QStringLiteral("admin@host:~$")}, true).mode, QStringLiteral("shell"));
    EXPECT_EQ(state({QStringLiteral("login as:")}), State::Login);
    EXPECT_EQ(state({QStringLiteral("User Name:")}), State::Login);
    EXPECT_EQ(state({QStringLiteral("admin@10.0.0.1's password:")}), State::Password);
    EXPECT_EQ(state({QStringLiteral("Proceed with reload? [confirm]")}), State::Confirm);
    EXPECT_EQ(state({QStringLiteral("Destination filename [startup-config]?")}), State::Confirm);
    EXPECT_EQ(state({QStringLiteral("Are you sure you want to continue connecting (yes/no/[fingerprint])?")}), State::Confirm);
    EXPECT_EQ(state({QStringLiteral("Continue? (y/n)")}), State::Confirm);
    EXPECT_EQ(state({QStringLiteral(" --More-- ")}), State::Pager);
    EXPECT_EQ(state({QStringLiteral("Building configuration...")}), State::Busy);
    EXPECT_EQ(state({QStringLiteral("Switch#")}, false), State::Disconnected);
    EXPECT_EQ(state({QStringLiteral("[admin@fw] >")}), State::Ready);
    // A refused login is told apart, and forgotten once a prompt is back.
    const mcp::Status refused = mcp::terminalStatus({QStringLiteral("Access denied"), QStringLiteral("admin@h's password:")}, true);
    EXPECT_EQ(refused.state, State::Password);
    EXPECT_TRUE(refused.refused);
    EXPECT_FALSE(mcp::terminalStatus({QStringLiteral("Access denied"), QStringLiteral("SW>")}, true).refused);
    // Secrets never show in the prompt.
    EXPECT_FALSE(mcp::terminalStatus({QStringLiteral("Password: hunter2")}, true).prompt.contains(QStringLiteral("hunter2")));
}

TEST(Mcp, ElevationAndRefusal) {
    for (const char *c : {"enable", "en", "enable 15", "su", "su -", "su root", "sudo -v", "sudo systemctl restart x"}) {
        EXPECT_TRUE(mcp::isElevationCommand(QString::fromLatin1(c))) << c;
    }
    for (const char *c : {"show running-config", "ssh admin@10.0.0.2", "end", "copy run start", "enable secret 5 x", "sudoku"}) {
        EXPECT_FALSE(mcp::isElevationCommand(QString::fromLatin1(c))) << c;
    }
    EXPECT_TRUE(mcp::isLoginRefused(QStringLiteral("Access denied")));
    EXPECT_TRUE(mcp::isLoginRefused(QStringLiteral("Permission denied, please try again.")));
    EXPECT_TRUE(mcp::isLoginRefused(QStringLiteral("% Authentication failed")));
    EXPECT_TRUE(mcp::isLoginRefused(QStringLiteral("% Bad secrets")));
    EXPECT_TRUE(mcp::isLoginRefused(QStringLiteral("Sorry, try again.")));
    EXPECT_FALSE(mcp::isLoginRefused(QStringLiteral("Last login: Tue Nov 24 10:00:00 2026")));
    EXPECT_TRUE(mcp::isUserPrompt(QStringLiteral("login as: ")));
    EXPECT_FALSE(mcp::isUserPrompt(QStringLiteral("Last login: Tue Nov 24 from 10.0.0.9")));
}

TEST(Mcp, ConnectOpensAndLogsIn) {
    app();
    FleetHost host;
    host.saved = {QStringLiteral("A41-SW-03 (10.1.4.22)"), QStringLiteral("A42-SW-01 (10.1.4.8)"), QStringLiteral("A42-SW-02 (10.1.4.9)")};
    host.newPanesAskLogin = true;
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;

    // Without a vault account Claude may use: it stops at the login prompt and says what to do.
    QJsonObject r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("A41-SW-03")}});
    ASSERT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("session 101 (opened) login")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("vault_login")));
    EXPECT_EQ(host.opened, 1);
    EXPECT_EQ(host.vaultLogins, 0);

    // With one: FastShell logs in by itself and connect returns at the prompt.
    host.vaults[101] = QStringLiteral("switches");
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("10.1.4.22")}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("session 101 (reused) ready: SW#")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("vault account \"switches\"")));
    EXPECT_EQ(host.opened, 1);  // the open tab was reused
    EXPECT_EQ(host.vaultLogins, 1);

    // A part of a name that several sessions share is not guessed.
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("A42")}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("2 saved sessions match")));
    EXPECT_EQ(host.opened, 1);

    // A disconnected pane is reconnected in place.
    host.panes[101].running = false;
    EXPECT_TRUE(textOf(call(protocol, QStringLiteral("list_sessions"), {})).contains(QStringLiteral("state=disconnected")));
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("session"), 101}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.reconnects, 1);
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("(reconnected) ready")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("device: A41-SW-03")));

    // A command on a pane that dropped (idle timeout): reconnected first, then run.
    host.panes[101].running = false;
    r = call(protocol, QStringLiteral("run_commands"),
             {{QStringLiteral("session"), 101}, {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version")}}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.reconnects, 2);
    EXPECT_TRUE(textOf(r).startsWith(QStringLiteral("[reconnected:")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Model of A41-SW-03")));

    EXPECT_TRUE(isError(call(protocol, QStringLiteral("connect"), {})));
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("nothing-like-it")}})));
}

namespace {

FleetHost &bigFleet(FleetHost &host) {
    host.saved.clear();
    for (int floor : {41, 42, 43}) {
        for (int n = 1; n <= 12; ++n) {
            const QString name = QStringLiteral("A%1-SW-%2").arg(floor).arg(n, 2, 10, QLatin1Char('0'));
            host.saved << name;
            host.folderOf[name] = QStringLiteral("EMF/Switches/A%1").arg(floor);
        }
    }
    host.saved << QStringLiteral("core-1");
    host.folderOf[QStringLiteral("core-1")] = QStringLiteral("EMF/Core");
    return host;
}

}  // namespace

TEST(Mcp, ListSavedSessionsWithManyDevices) {
    app();
    FleetHost host;
    bigFleet(host);
    host.panes[7].title = QStringLiteral("A42-SW-03");
    host.panes[7].saved = QStringLiteral("A42-SW-03");
    mcp::Protocol protocol(&host);

    // 37 sessions, more than the limit: the folders and their counts.
    QString out = textOf(call(protocol, QStringLiteral("list_saved_sessions"), {{QStringLiteral("limit"), 20}}));
    EXPECT_TRUE(out.contains(QStringLiteral("37 saved sessions"))) << out.toStdString();
    EXPECT_TRUE(out.contains(QStringLiteral("EMF/Switches/A41 (12)")));
    EXPECT_TRUE(out.contains(QStringLiteral("EMF/Core (1)")));
    EXPECT_TRUE(out.contains(QStringLiteral("\"A42-SW-03\": session 7")));  // already open
    EXPECT_FALSE(out.contains(QStringLiteral("A41-SW-05")));

    // Words in any order, without the separators and the zeros.
    out = textOf(call(protocol, QStringLiteral("list_saved_sessions"), {{QStringLiteral("filter"), QStringLiteral("sw3 a42")}}));
    EXPECT_TRUE(out.contains(QStringLiteral("[EMF/Switches/A42]"))) << out.toStdString();
    EXPECT_TRUE(out.contains(QStringLiteral("\"A42-SW-03\" ssh")));
    EXPECT_TRUE(out.contains(QStringLiteral("(open: session 7 ready)")));
    EXPECT_FALSE(out.contains(QStringLiteral("A41-SW-03")));

    // A folder, grouped, in natural order.
    out = textOf(call(protocol, QStringLiteral("list_saved_sessions"), {{QStringLiteral("folder"), QStringLiteral("a41")}}));
    EXPECT_TRUE(out.startsWith(QStringLiteral("[EMF/Switches/A41]"))) << out.toStdString();
    EXPECT_LT(out.indexOf(QStringLiteral("A41-SW-02")), out.indexOf(QStringLiteral("A41-SW-10")));
    EXPECT_FALSE(out.contains(QStringLiteral("A42-")));

    // Nothing found: the folders, to help.
    const QJsonObject none = call(protocol, QStringLiteral("list_saved_sessions"), {{QStringLiteral("filter"), QStringLiteral("b22")}});
    EXPECT_TRUE(isError(none));
    EXPECT_TRUE(textOf(none).contains(QStringLiteral("EMF/Core (1)")));
}

TEST(Mcp, ConnectAndRunByFolderOrSearch) {
    app();
    FleetHost host;
    bigFleet(host);
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;

    // Words that find one device.
    QJsonObject r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("a43 sw 7")}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.panes.value(101).saved, QStringLiteral("A43-SW-07"));

    // Too many in a folder for connect (8 at most): not opened, the names given.
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("folder"), QStringLiteral("A41")}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("12 saved sessions match")));
    EXPECT_EQ(host.opened, 1);

    // A search inside a folder.
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("folder"), QStringLiteral("A41")},
                                                    {QStringLiteral("search"), QStringLiteral("sw-1")}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.opened, 5);  // A41-SW-01, 10, 11 and 12
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("A41-SW-12")));

    // run_on_sessions on a whole folder: connects (reusing the open tabs), then runs.
    r = call(protocol, QStringLiteral("run_on_sessions"), {{QStringLiteral("folder"), QStringLiteral("Switches/A41")},
                                                            {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version")}}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.opened, 13);  // only A41-SW-10 to 12 were new
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Model of A41-SW-12")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Model of A41-SW-01")));

    // A bad command opens nothing.
    r = call(protocol, QStringLiteral("run_on_sessions"), {{QStringLiteral("folder"), QStringLiteral("A42")},
                                                            {QStringLiteral("commands"), QJsonArray{QStringLiteral("username a password x")}}});
    EXPECT_TRUE(isError(r));
    EXPECT_EQ(host.opened, 13);
}

TEST(Mcp, ConnectAskPaneDoesNotTypeWithoutConfirmation) {
    app();
    FleetHost host;
    host.panes[5].title = QStringLiteral("core-1");
    host.panes[5].saved = QStringLiteral("core-1");
    host.panes[5].access = mcp::Access::Ask;
    host.panes[5].screen = QStringList{QStringLiteral("login as:")};
    host.vaults[5] = QStringLiteral("core");
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;
    const QJsonObject r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("core-1")}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Call vault_login")));
    EXPECT_EQ(host.vaultLogins, 0);
}

TEST(Mcp, EnableIsAnsweredFromTheVault) {
    app();
    FleetHost host;
    host.panes[1].title = QStringLiteral("core-1");
    host.vaults[1] = QStringLiteral("core");
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;
    QJsonObject r = call(protocol, QStringLiteral("run_commands"),
                         {{QStringLiteral("session"), 1},
                          {QStringLiteral("commands"), QJsonArray{QStringLiteral("enable"), QStringLiteral("show version")}}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("FastShell typed the password of the vault account \"core\"")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Model of core-1")));
    EXPECT_EQ(host.vaultLogins, 1);

    // Without an account Claude may use, the batch stops at the password prompt with the next step.
    host.panes[2].title = QStringLiteral("core-2");
    r = call(protocol, QStringLiteral("run_commands"),
             {{QStringLiteral("session"), 2},
              {QStringLiteral("commands"), QJsonArray{QStringLiteral("enable"), QStringLiteral("show version")}}});
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("[state: password]")));
    EXPECT_FALSE(textOf(r).contains(QStringLiteral("Model of core-2")));
    EXPECT_EQ(host.vaultLogins, 1);
}

TEST(Mcp, VaultLoginAsksTheUserWithoutAllowedAccount) {
    app();
    FleetHost host;
    host.panes[3].title = QStringLiteral("fw");
    host.panes[3].screen = QStringList{QStringLiteral("login as:")};
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    const QJsonObject r = call(protocol, QStringLiteral("vault_login"),
                               {{QStringLiteral("session"), 3}, {QStringLiteral("account"), QStringLiteral("firewall")}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    ASSERT_EQ(host.vaultAsked.size(), 1);
    EXPECT_EQ(host.vaultAsked.first(), QStringLiteral("firewall"));  // FastShell asks the user, with this suggestion
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("SW#")));
}

TEST(Mcp, OfflineBridgeKeepsTheTools) {
    const QByteArray init = mcp::offlineReply(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})",
                                              QStringLiteral("closed"));
    EXPECT_TRUE(init.contains("\"instructions\""));
    EXPECT_TRUE(init.contains("2025-06-18"));
    const QByteArray list = mcp::offlineReply(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})", QStringLiteral("closed"));
    EXPECT_TRUE(list.contains("\"connect\""));
    EXPECT_TRUE(list.contains("\"run_commands\""));
    const QJsonObject call = QJsonDocument::fromJson(mcp::offlineReply(
        R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"list_sessions"}})", QStringLiteral("FastShell is closed"))).object();
    const QJsonObject result = call.value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(result.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(textOf(result).contains(QStringLiteral("FastShell is closed")));
    EXPECT_TRUE(mcp::offlineReply(R"({"jsonrpc":"2.0","method":"notifications/initialized"})", QStringLiteral("x")).isEmpty());
}

TEST(Mcp, LoginResultFromTheLines) {
    using mcp::LoginResult;
    auto result = [](const QStringList &lines, bool running = true) { return mcp::loginResult(lines, running); };
    // Still waiting: the password prompt answered, nothing more yet (a RADIUS server may be slow).
    EXPECT_EQ(result({QStringLiteral("login as: admin"), QStringLiteral("admin@10.1.4.42's password:")}), LoginResult::Pending);
    EXPECT_EQ(result({QStringLiteral("Username: admin")}), LoginResult::Pending);
    // Logged in: a command prompt, even after a banner that says "denied".
    EXPECT_EQ(result({QStringLiteral("Password:"), QStringLiteral("Unauthorized access denied."), QStringLiteral("A42-SW-02#")}),
              LoginResult::Accepted);
    EXPECT_EQ(result({QStringLiteral("admin@h's password:"), QStringLiteral("admin@host:~$")}), LoginResult::Accepted);
    // Refused: a message...
    for (const char *msg : {"Access denied", "% Authentication failed", "% Login invalid", "Login incorrect",
                            "Authentication failed!", "% Bad passwords", "Login failed", "Invalid username or password",
                            "Permission denied, please try again."}) {
        EXPECT_EQ(result({QStringLiteral("Password:"), QString::fromLatin1(msg), QStringLiteral("Username:")}), LoginResult::Refused) << msg;
    }
    // ...the password asked again, the user name asked again (FS, Cisco), or the connection closed.
    EXPECT_EQ(result({QStringLiteral("Password:"), QStringLiteral(""), QStringLiteral("Password:")}), LoginResult::Refused);
    EXPECT_EQ(result({QStringLiteral("User Name:admin"), QStringLiteral("Password:"), QStringLiteral(""), QStringLiteral("User Name:")}),
              LoginResult::Refused);
    EXPECT_EQ(result({QStringLiteral("login as: admin"), QStringLiteral("admin@h's password:")}, false), LoginResult::Refused);
    // The user prompt FastShell answered is not a second one.
    EXPECT_EQ(result({QStringLiteral("login as:")}), LoginResult::Pending);
    EXPECT_EQ(mcp::deviceKey(QStringLiteral(" 10.1.4.42 "), QStringLiteral("A42-SW-02")), QStringLiteral("10.1.4.42"));
    EXPECT_EQ(mcp::deviceKey(QString(), QStringLiteral("A42-SW-02")), QStringLiteral("saved:a42-sw-02"));
}

TEST(Mcp, ConnectDoesNotRetryARefusedLogin) {
    app();
    // 2026-12-09: the vault account "admin access default" refused by RADIUS on
    // three FS switches, then the connection closed. connect must not type it again.
    FleetHost host;
    host.saved = {QStringLiteral("A42-SW-02")};
    host.newPanesAskLogin = true;
    host.reconnectAsksLogin = true;
    host.refuses = {101};
    host.closeOnRefusal = true;
    host.vaults[101] = QStringLiteral("admin access default");
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;
    protocol.loginAnswerMs = 2000;

    QJsonObject r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("A42-SW-02")}});
    ASSERT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("login_refused"))) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("do not retry")));
    EXPECT_EQ(host.vaultLogins, 1);
    EXPECT_EQ(host.refusedLog, QStringList{QStringLiteral("101:admin access default")});

    // The next connect reconnects the closed pane, but does not type the account again.
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("A42-SW-02")}});
    ASSERT_TRUE(isError(r));
    EXPECT_EQ(host.reconnects, 1);
    EXPECT_EQ(host.vaultLogins, 1);
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("login_refused")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("refused here on 2026-12-09 14:02"))) << textOf(r).toStdString();
    // Nor does vault_login, nor run_on_sessions.
    r = call(protocol, QStringLiteral("vault_login"), {{QStringLiteral("session"), 101}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).startsWith(QStringLiteral("state=login_refused")));
    r = call(protocol, QStringLiteral("run_on_sessions"), {{QStringLiteral("names"), QJsonArray{QStringLiteral("A42-SW-02")}},
                                                            {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version")}}});
    EXPECT_TRUE(isError(r));
    EXPECT_EQ(host.vaultLogins, 1);
    const QString list = textOf(call(protocol, QStringLiteral("list_sessions"), {}));
    EXPECT_TRUE(list.contains(QStringLiteral("state=login_refused"))) << list.toStdString();
    EXPECT_TRUE(list.contains(QStringLiteral("vault_refused=\"2026-12-09 14:02\"")));
    EXPECT_TRUE(list.contains(QStringLiteral("failed_logins=1/3")));

    // The user fixed the account (new password = refusal forgotten): it logs in, and the success is told.
    host.refuses.clear();
    host.refusedOn.clear();
    r = call(protocol, QStringLiteral("vault_login"), {{QStringLiteral("session"), 101}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.vaultLogins, 2);
    EXPECT_EQ(host.acceptedLog, QStringList{QStringLiteral("101:")});
    EXPECT_FALSE(textOf(call(protocol, QStringLiteral("list_sessions"), {})).contains(QStringLiteral("failed_logins")));
}

TEST(Mcp, StopsAfterTooManyFailedLogins) {
    app();
    FleetHost host;
    host.panes[1].title = QStringLiteral("A43-SW-02");
    host.panes[1].saved = QStringLiteral("A43-SW-02");
    host.panes[1].screen = QStringList{QStringLiteral("login as:")};
    host.refuses = {1};
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;
    protocol.loginAnswerMs = 2000;
    protocol.maxLoginFailures = 2;

    // Accounts the user picks (no account allowed here): each refusal counts.
    for (int i = 0; i < 2; ++i) {
        const QJsonObject r = call(protocol, QStringLiteral("vault_login"),
                                   {{QStringLiteral("session"), 1}, {QStringLiteral("account"), QStringLiteral("other")}});
        ASSERT_TRUE(isError(r));
        EXPECT_TRUE(textOf(r).contains(QStringLiteral("state=login_refused"))) << textOf(r).toStdString();
    }
    EXPECT_EQ(host.vaultLogins, 2);
    EXPECT_EQ(host.refusedLog.size(), 2);
    // The limit is reached: nothing is typed any more.
    QJsonObject r = call(protocol, QStringLiteral("vault_login"),
                         {{QStringLiteral("session"), 1}, {QStringLiteral("account"), QStringLiteral("other")}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).startsWith(QStringLiteral("state=login_blocked"))) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("FS switches block SSH")));
    EXPECT_EQ(host.vaultLogins, 2);
    // Nor is the device reconnected.
    host.panes[1].running = false;
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("session"), 1}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("login_blocked")));
    EXPECT_EQ(host.reconnects, 0);
    // Once the window has passed, it may try again.
    protocol.loginFailureWindowMs = 1;
    QTimer::singleShot(5, [] {});
    const qint64 end = QDateTime::currentMSecsSinceEpoch() + 20;
    while (QDateTime::currentMSecsSinceEpoch() < end) QCoreApplication::processEvents();
    host.refuses.clear();
    host.reconnectAsksLogin = false;
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("session"), 1}});
    EXPECT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.reconnects, 1);
}

TEST(Mcp, FindsVaultAccounts) {
    app();
    FleetHost host;
    host.panes[3].title = QStringLiteral("A42-SW-02");
    host.panes[3].screen = QStringList{QStringLiteral("User Name:")};
    mcp::VaultAccount radius;
    radius.name = QStringLiteral("RADIUS AD");
    radius.user = QStringLiteral("nwitz");
    radius.claude = true;
    radius.links = {QStringLiteral("folder EMF/Switches")};
    radius.searchName = radius.name;
    radius.searchFolder = QStringLiteral("nwitz EMF/Switches A42-SW-02 C24-SW-01");
    radius.searchHost = QStringLiteral("10.1.4.42 10.1.0.60");
    radius.searchOs = QStringLiteral("fs");
    mcp::VaultAccount local;
    local.name = QStringLiteral("admin access default");
    local.user = QStringLiteral("admin");
    local.links = {QStringLiteral("folder EMF/Switches")};
    local.refused = {QStringLiteral("10.1.4.42 (2026-12-09 14:02)")};
    local.searchName = local.name;
    local.searchFolder = QStringLiteral("admin EMF/Switches A42-SW-02");
    local.searchHost = QStringLiteral("10.1.4.42");
    local.searchOs = QStringLiteral("fs");
    mcp::VaultAccount firewall;
    firewall.name = QStringLiteral("Firewall admin");
    firewall.user = QStringLiteral("fwadmin");
    firewall.searchName = firewall.name;
    firewall.searchFolder = QStringLiteral("fwadmin EMF/Firewall B22-FW-02");
    firewall.searchHost = QStringLiteral("10.0.2.1");
    firewall.searchOs = QStringLiteral("sonicwall");
    host.accounts = {radius, local, firewall};
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;
    protocol.loginAnswerMs = 1000;

    QString out = textOf(call(protocol, QStringLiteral("vault_accounts"), {{QStringLiteral("filter"), QStringLiteral("fs a42")}}));
    EXPECT_TRUE(out.contains(QStringLiteral("\"RADIUS AD\" user=nwitz claude=yes"))) << out.toStdString();
    EXPECT_TRUE(out.contains(QStringLiteral("REFUSED by: 10.1.4.42 (2026-12-09 14:02)")));
    EXPECT_FALSE(out.contains(QStringLiteral("Firewall")));
    out = textOf(call(protocol, QStringLiteral("vault_accounts"), {{QStringLiteral("filter"), QStringLiteral("10.0.2.1")}}));
    EXPECT_TRUE(out.startsWith(QStringLiteral("\"Firewall admin\""))) << out.toStdString();
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("vault_accounts"), {{QStringLiteral("filter"), QStringLiteral("cisco")}})));
    EXPECT_EQ(textOf(call(protocol, QStringLiteral("vault_accounts"), {})).count(QStringLiteral("\" user=")), 3);
    // Never a password in what Claude reads.
    EXPECT_FALSE(out.contains(QStringLiteral("password"), Qt::CaseInsensitive));

    // vault_login takes words: the account they find is suggested to the user.
    QJsonObject r = call(protocol, QStringLiteral("vault_login"), {{QStringLiteral("session"), 3}, {QStringLiteral("account"), QStringLiteral("radius")}});
    EXPECT_EQ(host.vaultAsked.value(0), QStringLiteral("RADIUS AD"));
    // Words that find several: not guessed, nothing typed.
    r = call(protocol, QStringLiteral("vault_login"), {{QStringLiteral("session"), 3}, {QStringLiteral("account"), QStringLiteral("a42")}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("2 vault accounts match"))) << textOf(r).toStdString();
    EXPECT_EQ(host.vaultLogins, 1);
}

TEST(Mcp, PagerGluedToTheOutput) {
    EXPECT_TRUE(mcp::endsWithPager(QStringLiteral("--More--")));
    EXPECT_TRUE(mcp::endsWithPager(QStringLiteral(" --More-- ")));
    EXPECT_TRUE(mcp::endsWithPager(QStringLiteral("0011.2233.99A8 --More--")));
    EXPECT_TRUE(mcp::endsWithPager(QStringLiteral("r refreshing ip 10.1--More--")));
    EXPECT_TRUE(mcp::endsWithPager(QStringLiteral("  ---- More ----")));
    EXPECT_TRUE(mcp::endsWithPager(QStringLiteral("<--- More --->")));
    EXPECT_FALSE(mcp::endsWithPager(QStringLiteral("description More stuff")));
    EXPECT_FALSE(mcp::endsWithPager(QStringLiteral("SW#")));
    EXPECT_EQ(mcp::withoutPager(QStringLiteral("0011.2233.99A8 --More--")), QStringLiteral("0011.2233.99A8"));
    EXPECT_EQ(mcp::terminalStatus({QStringLiteral("0011.2233.99A8 --More--")}, true).state, mcp::State::Pager);

    app();
    FleetHost host;
    host.panes[1].title = QStringLiteral("A44-SW-02");
    mcp::Protocol protocol(&host);
    protocol.settleMs = 300;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;
    const QJsonObject r = call(protocol, QStringLiteral("run_commands"),
                               {{QStringLiteral("session"), 1}, {QStringLiteral("commands"), QJsonArray{QStringLiteral("show mac")}}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.spaces, 1);
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("GigaEthernet0/2"))) << textOf(r).toStdString();
    EXPECT_FALSE(textOf(r).contains(QStringLiteral("More")));
    EXPECT_FALSE(textOf(r).contains(QStringLiteral("Still running")));
}

TEST(Mcp, SessionByDeviceName) {
    app();
    FleetHost host;
    host.panes[5].title = QStringLiteral("core-1");
    host.panes[5].saved = QStringLiteral("core-1");
    host.notesText = QStringLiteral("core-1 is the root bridge of VLAN 10\naccess switches run KT-NOS\nCORE-1: uplink on te1");
    mcp::Protocol protocol(&host);
    protocol.settleMs = 100;
    protocol.promptSettleMs = 20;
    protocol.pollMs = 10;

    // A name instead of an id: the open pane.
    QJsonObject r = call(protocol, QStringLiteral("run_commands"),
                         {{QStringLiteral("session"), QStringLiteral("core 1")}, {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version")}}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Model of core-1")));
    EXPECT_EQ(host.opened, 0);
    // Not open: connected first (with what Claude knows about it), then run.
    r = call(protocol, QStringLiteral("run_commands"),
             {{QStringLiteral("session"), QStringLiteral("core-2")}, {QStringLiteral("commands"), QJsonArray{QStringLiteral("show version")}}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_EQ(host.opened, 1);
    EXPECT_TRUE(textOf(r).startsWith(QStringLiteral("[connected:")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Model of core-2")));
    // An id from before a restart: the error says what is open and how to go on.
    r = call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), 99}});
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("Open now: 5 \"core-1\""))) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("session=\"<device name>\"")));
    // Words that name nothing.
    EXPECT_TRUE(isError(call(protocol, QStringLiteral("read_output"), {{QStringLiteral("session"), QStringLiteral("b22 firewall")}})));

    // connect tells what Claude's notes say about the device.
    r = call(protocol, QStringLiteral("connect"), {{QStringLiteral("name"), QStringLiteral("core-1")}});
    ASSERT_FALSE(isError(r)) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("device: core-1")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("- core-1 is the root bridge of VLAN 10")));
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("- CORE-1: uplink on te1")));
    EXPECT_FALSE(textOf(r).contains(QStringLiteral("KT-NOS")));
}
