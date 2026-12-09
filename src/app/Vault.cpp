// Copyright 2026 FastShell contributors. Apache-2.0.
#include "app/Vault.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>

#include <algorithm>

#include "app/McpProtocol.h"
#include "app/SessionStore.h"

namespace vault {

QString Entry::password() const {
    return unprotectSecret(protectedPassword);
}

void Entry::setPassword(const QString &password) {
    protectedPassword = protectSecret(password);
}

QString Entry::enablePassword() const {
    return protectedEnable.isEmpty() ? QString() : unprotectSecret(protectedEnable);
}

void Entry::setEnablePassword(const QString &password) {
    protectedEnable = password.isEmpty() ? QByteArray() : protectSecret(password);
}

int Entry::linkStrength(const QString &sessionId, const QString &folder) const {
    if (!sessionId.isEmpty() && sessions.contains(sessionId)) return 2;
    for (const QString &f : folders) {
        if (!f.isEmpty() && (folder == f || folder.startsWith(f + QLatin1Char('/')))) return 1;
    }
    return 0;
}

Prompt promptKind(const QString &line) {
    const QString l = line.trimmed();
    if (l.isEmpty() || l.size() > 80) return Prompt::None;
    if (mcp::isPasswordPrompt(l)) return Prompt::Password;
    // "login as:", "Username:", "User Name:", "login:", "User:", "Nom d'utilisateur :"...
    return mcp::isUserPrompt(l) ? Prompt::User : Prompt::None;
}

QString promptUser(const QString &line) {
    static const QRegularExpression re(
        QStringLiteral(R"((?:^|\s)([\w.\-]+)@[\w.:\-\[\]]+'s password:\s*$|password for ([\w.\-]+)\s*:\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(line.trimmed());
    if (!m.hasMatch()) return {};
    return m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
}

bool wantsEnable(const QStringList &tail) {
    if (tail.isEmpty() || !mcp::isPasswordPrompt(tail.last()) || !promptUser(tail.last()).isEmpty()) return false;
    // "Switch>enable" then "Password:", or both on one line ("Switch>en Password:").
    static const QRegularExpression elevate(QStringLiteral(R"((^|[>#$%\]\s])(en|ena|enab|enabl|enable)(\s+\d{1,2})?\s*$|(^|[>#$%\]\s])su(\s+-)?(\s+[\w.-]+)?\s*$)"),
                                            QRegularExpression::CaseInsensitiveOption);
    QString before = tail.last();
    before = before.left(before.lastIndexOf(QRegularExpression(QStringLiteral(R"(pass)"), QRegularExpression::CaseInsensitiveOption)))
                 .trimmed();
    if (before.isEmpty()) {
        for (qsizetype i = tail.size() - 2; i >= 0 && before.isEmpty(); --i) before = tail.at(i).trimmed();
    }
    return elevate.match(before).hasMatch();
}

QList<Device> covered(const Entry &entry, const QList<Device> &devices) {
    QList<Device> out;
    for (const Device &d : devices) {
        if (entry.linkStrength(d.id, d.folder) > 0) out << d;
    }
    return out;
}

search::Item searchItem(const Entry &entry, const QList<Device> &devices) {
    search::Item item;
    item.name = entry.name;
    QStringList folder{entry.user, entry.note};
    folder << entry.folders;
    QStringList hosts, os;
    for (const Device &d : covered(entry, devices)) {
        folder << d.name;
        if (!d.host.isEmpty()) hosts << d.host;
        if (!d.os.isEmpty() && !os.contains(d.os, Qt::CaseInsensitive)) os << d.os;
    }
    item.folder = folder.join(QLatin1Char(' '));
    item.host = hosts.join(QLatin1Char(' '));
    item.os = os.join(QLatin1Char(' '));
    return item;
}

QList<int> find(const QString &query, const QList<Entry> &entries, const QList<Device> &devices) {
    if (query.trimmed().isEmpty()) {
        QList<int> all;
        for (int i = 0; i < int(entries.size()); ++i) all << i;
        return all;
    }
    QList<search::Item> items;
    items.reserve(entries.size());
    for (const Entry &e : entries) items << searchItem(e, devices);
    // Also the user name exactly ("admin" is not an unfinished "administrator" here).
    QList<int> order = search::rank(query, items);
    for (int i = 0; i < int(entries.size()); ++i) {
        if (!order.contains(i) && entries.at(i).user.compare(query.trimmed(), Qt::CaseInsensitive) == 0) order << i;
    }
    return order;
}

QString shortDate(const QString &iso) {
    const QDateTime when = QDateTime::fromString(iso, Qt::ISODate);
    return when.isValid() ? when.toString(QStringLiteral("yyyy-MM-dd HH:mm")) : iso;
}

QByteArray answer(Prompt prompt, const QString &user, const QString &password) {
    switch (prompt) {
    case Prompt::User: return user.isEmpty() ? QByteArray() : user.toUtf8() + '\r';
    case Prompt::Password: return password.toUtf8() + '\r';
    case Prompt::None: break;
    }
    return {};
}

// --- store -----------------------------------------------------------------

Store::Store(QObject *parent) : QObject(parent) {}

const Entry *Store::find(const QString &id) const {
    for (const Entry &e : m_entries) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

void Store::upsert(Entry entry) {
    if (entry.id.isEmpty()) entry.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    for (Entry &e : m_entries) {
        if (e.id == entry.id) {
            // A new password: the devices that refused the old one may accept it.
            if (e.protectedPassword != entry.protectedPassword || e.protectedEnable != entry.protectedEnable) entry.refused.clear();
            e = std::move(entry);
            save();
            Q_EMIT changed();
            return;
        }
    }
    m_entries.append(std::move(entry));
    save();
    Q_EMIT changed();
}

void Store::remove(const QString &id) {
    for (qsizetype i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).id == id) {
            m_entries.removeAt(i);
            save();
            Q_EMIT changed();
            return;
        }
    }
}

void Store::move(int from, int to) {
    if (from < 0 || to < 0 || from >= m_entries.size() || to >= m_entries.size() || from == to) return;
    m_entries.move(from, to);
    save();
    Q_EMIT changed();
}

const Entry *Store::forSession(const QString &sessionId, const QString &folder, bool claudeOnly) const {
    const Entry *best = nullptr;
    int bestStrength = 0;
    qsizetype bestDepth = -1;
    for (const Entry &e : m_entries) {
        if (claudeOnly && !e.claude) continue;
        const int strength = e.linkStrength(sessionId, folder);
        if (strength == 0) continue;
        qsizetype depth = 0;  // deepest matching folder wins
        if (strength == 1) {
            for (const QString &f : e.folders) {
                if (folder == f || folder.startsWith(f + QLatin1Char('/'))) depth = std::max(depth, f.size());
            }
        }
        if (strength > bestStrength || (strength == bestStrength && depth > bestDepth)) {
            best = &e;
            bestStrength = strength;
            bestDepth = depth;
        }
    }
    return best;
}

void Store::renameFolder(const QString &from, const QString &to) {
    bool changed = false;
    for (Entry &e : m_entries) {
        for (QString &f : e.folders) {
            if (f == from || f.startsWith(from + QLatin1Char('/'))) {
                f = to + f.mid(from.size());
                changed = true;
            }
        }
    }
    if (changed) {
        save();
        Q_EMIT this->changed();
    }
}

void Store::markRefused(const QString &id, const QString &device, const QDateTime &when) {
    for (Entry &e : m_entries) {
        if (e.id != id || device.isEmpty()) continue;
        e.refused.insert(device, when.toString(Qt::ISODate));
        save();
        Q_EMIT changed();
        return;
    }
}

void Store::clearRefused(const QString &id, const QString &device) {
    for (Entry &e : m_entries) {
        if (e.id != id) continue;
        const bool had = device.isEmpty() ? !e.refused.isEmpty() : e.refused.remove(device) > 0;
        if (device.isEmpty()) e.refused.clear();
        if (had) {
            save();
            Q_EMIT changed();
        }
        return;
    }
}

QString Store::refusedOn(const QString &id, const QString &device) const {
    const Entry *e = find(id);
    return e && !device.isEmpty() ? e->refused.value(device) : QString();
}

QString Store::filePath() const {
    return SessionStore::dataDirectory() + QStringLiteral("/vault.json");
}

void Store::load() {
    m_entries.clear();
    QFile file(filePath());
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonArray list = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("entries")).toArray();
        for (const QJsonValue &v : list) {
            const QJsonObject o = v.toObject();
            Entry e;
            e.id = o.value(QStringLiteral("id")).toString();
            e.name = o.value(QStringLiteral("name")).toString();
            e.user = o.value(QStringLiteral("user")).toString();
            e.protectedPassword = o.value(QStringLiteral("password")).toString().toLatin1();
            e.protectedEnable = o.value(QStringLiteral("enable")).toString().toLatin1();
            e.note = o.value(QStringLiteral("note")).toString();
            for (const QJsonValue &f : o.value(QStringLiteral("folders")).toArray()) e.folders << f.toString();
            for (const QJsonValue &id : o.value(QStringLiteral("sessions")).toArray()) e.sessions << id.toString();
            e.claude = o.value(QStringLiteral("claude")).toBool();
            const QJsonObject refused = o.value(QStringLiteral("refused")).toObject();
            for (auto it = refused.begin(); it != refused.end(); ++it) e.refused.insert(it.key(), it.value().toString());
            if (e.id.isEmpty()) e.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            m_entries.append(std::move(e));
        }
    }
    Q_EMIT changed();
}

bool Store::save() const {
    QJsonArray list;
    for (const Entry &e : m_entries) {
        QJsonObject o{{QStringLiteral("id"), e.id}, {QStringLiteral("name"), e.name}, {QStringLiteral("user"), e.user}};
        if (!e.protectedPassword.isEmpty()) o.insert(QStringLiteral("password"), QString::fromLatin1(e.protectedPassword));
        if (!e.protectedEnable.isEmpty()) o.insert(QStringLiteral("enable"), QString::fromLatin1(e.protectedEnable));
        if (!e.note.isEmpty()) o.insert(QStringLiteral("note"), e.note);
        if (!e.folders.isEmpty()) o.insert(QStringLiteral("folders"), QJsonArray::fromStringList(e.folders));
        if (!e.sessions.isEmpty()) o.insert(QStringLiteral("sessions"), QJsonArray::fromStringList(e.sessions));
        if (e.claude) o.insert(QStringLiteral("claude"), true);
        if (!e.refused.isEmpty()) {
            QJsonObject refused;
            for (auto it = e.refused.cbegin(); it != e.refused.cend(); ++it) refused.insert(it.key(), it.value());
            o.insert(QStringLiteral("refused"), refused);
        }
        list.append(o);
    }
    const QJsonObject root{{QStringLiteral("version"), 1}, {QStringLiteral("entries"), list}};
    QDir().mkpath(QFileInfo(filePath()).absolutePath());
    QSaveFile file(filePath());  // atomic
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
}

}  // namespace vault
