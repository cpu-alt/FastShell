// Copyright 2026 FastShell contributors. Apache-2.0.
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>

#include "app/EditorWindow.h"
#include "app/Logo.h"
#include "app/MainWindow.h"
#include "app/McpStdioBridge.h"
#include "app/Style.h"

namespace {

// The app used to be called "EMF Hexa". Bring its
// sessions and settings along the first time FastShell starts, so
// nothing has to be re-entered (passwords are DPAPI blobs of the Windows
// user, they stay readable).
int savedItemCount(const QString &file) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) return 0;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    return int(root.value(QStringLiteral("sessions")).toArray().size()
               + root.value(QStringLiteral("credentials")).toArray().size());
}

void migrateFromOldNames() {
    struct OldName {
        const char *organization;
        const char *application;
    };
    const OldName oldNames[] = {{"EMF NET", "EMFHexa"}};

    // Settings: keys missing here are taken from the old names, once each.
    QSettings current;
    for (const OldName &old : oldNames) {
        const QString flag = QStringLiteral("migratedFrom") + QLatin1String(old.application);
        if (current.value(flag).toBool()) continue;
        QSettings settings(QLatin1String(old.organization), QLatin1String(old.application));
        for (const QString &key : settings.allKeys()) {
            if (!key.startsWith(QLatin1String("migratedFrom")) && !current.contains(key)) {
                current.setValue(key, settings.value(key));
            }
        }
        current.setValue(flag, true);
    }

    // Sessions: as long as FastShell has none of its own, take the newest old
    // ones (an old window may still be open and saving them).
    const QString newDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString newFile = newDir + QStringLiteral("/sessions.json");
    if (savedItemCount(newFile) > 0) return;
    const QString here = QStringLiteral("%1/%2").arg(QApplication::organizationName(), QApplication::applicationName());
    for (const OldName &old : oldNames) {
        QString oldDir = newDir;
        oldDir.replace(here, QStringLiteral("%1/%2").arg(QLatin1String(old.organization), QLatin1String(old.application)));
        const QString oldFile = oldDir + QStringLiteral("/sessions.json");
        if (oldDir != newDir && savedItemCount(oldFile) > 0) {
            QDir().mkpath(newDir);
            QFile::remove(newFile);
            QFile::copy(oldFile, newFile);
            return;
        }
    }
}

// Portable copy (e.g. on D:): a file named "portable" next to FastShell.exe
// keeps sessions and settings in the "data" folder beside it, never in
// %APPDATA% or the registry. Empty when there is no such file.
QString portableDataDir() {
    const QString exeDir = QCoreApplication::applicationDirPath();
    if (!QFile::exists(exeDir + QStringLiteral("/portable"))) return {};
    return exeDir + QStringLiteral("/data");
}

// "--mcp-stdio [--data-dir DIR]": bridge for the Claude desktop app, without
// any window (see McpStdioBridge.h).
int runStdioBridge(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("EMF NET"));
    QCoreApplication::setApplicationName(QStringLiteral("FastShell"));
    const QStringList args = QCoreApplication::arguments();
    if (const QString portable = portableDataDir(); !portable.isEmpty()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, portable);
    }
    for (qsizetype i = 1; i < args.size(); ++i) {
        QString dir;
        if (args.at(i) == QLatin1String("--data-dir") && i + 1 < args.size()) {
            dir = args.at(i + 1);
        } else if (args.at(i).startsWith(QLatin1String("--data-dir="))) {
            dir = args.at(i).mid(11);
        }
        if (!dir.isEmpty()) {
            QSettings::setDefaultFormat(QSettings::IniFormat);
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir(dir).absolutePath());
        }
    }
    const int port = QSettings().value(QStringLiteral("claude/port"), 47821).toInt();
    mcp::BridgeOptions options;
    options.port = port > 1024 && port < 65536 ? quint16(port) : quint16(47821);
    options.token = [] { return QSettings().value(QStringLiteral("claude/token")).toByteArray(); };
    options.enabled = [] { return QSettings().value(QStringLiteral("claude/enabled"), false).toBool(); };
    options.start = [args] {
        // The same FastShell, with the same data folder (portable mode).
        QStringList startArgs;
        for (qsizetype i = 1; i < args.size(); ++i) {
            if (args.at(i) == QLatin1String("--data-dir") && i + 1 < args.size()) {
                startArgs << args.at(i) << args.at(i + 1);
            } else if (args.at(i).startsWith(QLatin1String("--data-dir="))) {
                startArgs << args.at(i);
            }
        }
        // Its standard handles must not be the bridge's: they carry Claude's JSON-RPC.
        QProcess process;
        process.setProgram(QCoreApplication::applicationFilePath());
        process.setArguments(startArgs);
        process.setStandardInputFile(QProcess::nullDevice());
        process.setStandardOutputFile(QProcess::nullDevice());
        process.setStandardErrorFile(QProcess::nullDevice());
        return process.startDetached();
    };
    return mcp::runStdioBridge(options);
}

}  // namespace

int main(int argc, char *argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (qstrcmp(argv[i], "--mcp-stdio") == 0) return runStdioBridge(argc, argv);
    }
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("EMF NET"));
    QApplication::setApplicationName(QStringLiteral("FastShell"));
    QApplication::setApplicationDisplayName(QStringLiteral("FastShell"));
    QApplication::setApplicationVersion(QStringLiteral(FASTSHELL_VERSION));
    QApplication::setWindowIcon(logo::icon());

    // Command line: targets in quick-connect syntax ("admin@10.0.0.1",
    // "COM3 115200", "rdp host", "local"), optionally all in one tab side by side.
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("FastShell terminal"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption sideBySide(QStringLiteral("side-by-side"),
                                        QStringLiteral("Open all targets side by side in one tab."));
    parser.addOption(sideBySide);
    const QCommandLineOption dataDir(QStringLiteral("data-dir"),
                                     QStringLiteral("Portable mode: keep sessions and settings in this folder."),
                                     QStringLiteral("folder"));
    parser.addOption(dataDir);
    const QCommandLineOption editFile(QStringLiteral("edit"),
                                      QStringLiteral("Open a local file in the built-in editor."),
                                      QStringLiteral("file"));
    parser.addOption(editFile);
    parser.addPositionalArgument(QStringLiteral("targets"),
                                 QStringLiteral("user@host[:port], telnet host, rdp host, \"COM3 115200\" or local"));
    parser.process(app);

    const QString portable = portableDataDir();
    if (parser.isSet(dataDir) || !portable.isEmpty()) {
        // Portable: settings in an .ini file and sessions in that folder; the
        // installed copy's data (registry, %APPDATA%) is left untouched.
        const QString dir = QDir(parser.isSet(dataDir) ? parser.value(dataDir) : portable).absolutePath();
        QDir().mkpath(dir);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);
        SessionStore::setDataDirectory(dir);
    } else {
        migrateFromOldNames();
    }

    // Modern dark look that matches the terminal and the logo.
    style::apply(app);

    QList<SessionInfo> targets;
    for (const QString &arg : parser.positionalArguments()) {
        if (arg.compare(QLatin1String("local"), Qt::CaseInsensitive) == 0) {
            SessionInfo s;
            s.type = SessionInfo::Type::Local;
            s.name = QStringLiteral("local");
            targets << s;
        } else if (auto s = SessionStore::parseQuickConnect(arg)) {
            targets << *s;
        }
    }

    if (parser.isSet(editFile) && targets.isEmpty()) {
        // Editor alone (e.g. "Open with" from Explorer); quits when it closes.
        EditorWindow::openLocal(QDir(parser.value(editFile)).absolutePath());
        return app.exec();
    }

    MainWindow window;
    window.show();
    if (targets.isEmpty()) {
        window.newLocalTab();
    } else if (parser.isSet(sideBySide) && targets.size() > 1) {
        window.openSideBySide(targets);
    } else {
        for (const SessionInfo &s : targets) window.openSession(s);
    }
    return app.exec();
}
