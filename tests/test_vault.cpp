// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Password vault: prompt detection, what is typed, storage.
#include <gtest/gtest.h>

#include <QFile>
#include <QTemporaryDir>

#include "app/SessionStore.h"
#include "app/Vault.h"

using vault::Prompt;

TEST(Vault, RecognisesUserPrompts) {
    for (const char *line : {"login as:", "login as: ", "Username:", "User Name:", "login:", "router login:",
                             "User:", "Nom d'utilisateur :"}) {
        EXPECT_EQ(vault::promptKind(QString::fromUtf8(line)), Prompt::User) << line;
    }
}

TEST(Vault, RecognisesPasswordPrompts) {
    for (const char *line : {"Password:", "admin@10.0.0.1's password:", "Password: ", "Mot de passe :",
                             "Enter passphrase for key 'id':"}) {
        EXPECT_EQ(vault::promptKind(QString::fromUtf8(line)), Prompt::Password) << line;
    }
}

TEST(Vault, IgnoresOtherLines) {
    for (const char *line : {"", "Switch#", "admin@host:~$", "Last login: Tue Nov 24 14:00:01 2026 from 10.0.0.2",
                             "login as: admin", "show users", "Password: changed successfully"}) {
        EXPECT_EQ(vault::promptKind(QString::fromUtf8(line)), Prompt::None) << line;
    }
    // A long line ending with "user:" is output, not a prompt.
    EXPECT_EQ(vault::promptKind(QString(100, QLatin1Char('x')) + QStringLiteral(" user:")), Prompt::None);
}

TEST(Vault, TypesTheRightThing) {
    EXPECT_EQ(vault::answer(Prompt::User, QStringLiteral("admin"), QStringLiteral("s3cret")), QByteArray("admin\r"));
    EXPECT_EQ(vault::answer(Prompt::Password, QStringLiteral("admin"), QStringLiteral("s3cret")), QByteArray("s3cret\r"));
    EXPECT_TRUE(vault::answer(Prompt::User, QString(), QStringLiteral("s3cret")).isEmpty());
    EXPECT_TRUE(vault::answer(Prompt::None, QStringLiteral("admin"), QStringLiteral("s3cret")).isEmpty());
}

TEST(Vault, SavesAndLoadsWithoutClearPasswords) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    SessionStore::setDataDirectory(dir.path());
    {
        vault::Store store;
        vault::Entry e;
        e.name = QStringLiteral("Core switches");
        e.user = QStringLiteral("admin");
        e.setPassword(QStringLiteral("Sup3r-Secret!"));
        e.setEnablePassword(QStringLiteral("En4ble-Secret!"));
        e.note = QStringLiteral("building A");
        store.upsert(e);
        ASSERT_EQ(store.entries().size(), 1);
        EXPECT_FALSE(store.entries().first().id.isEmpty());
    }
    QFile file(dir.path() + QStringLiteral("/vault.json"));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const QByteArray saved = file.readAll();
    EXPECT_FALSE(saved.contains("Sup3r-Secret!"));
    EXPECT_FALSE(saved.contains("En4ble-Secret!"));

    vault::Store loaded;
    loaded.load();
    ASSERT_EQ(loaded.entries().size(), 1);
    const vault::Entry &e = loaded.entries().first();
    EXPECT_EQ(e.name, QStringLiteral("Core switches"));
    EXPECT_EQ(e.user, QStringLiteral("admin"));
    EXPECT_EQ(e.note, QStringLiteral("building A"));
#ifdef _WIN32
    EXPECT_EQ(e.password(), QStringLiteral("Sup3r-Secret!"));
    EXPECT_EQ(e.enablePassword(), QStringLiteral("En4ble-Secret!"));
#endif
    loaded.remove(e.id);
    EXPECT_TRUE(loaded.entries().isEmpty());
    SessionStore::setDataDirectory(QString());
}

TEST(Vault, LinksToFoldersAndSessions) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    SessionStore::setDataDirectory(dir.path());
    vault::Store store;
    vault::Entry network;
    network.name = QStringLiteral("network admin");
    network.folders << QStringLiteral("Network");
    vault::Entry core;
    core.name = QStringLiteral("core admin");
    core.folders << QStringLiteral("Network/Core");
    core.claude = true;
    vault::Entry special;
    special.name = QStringLiteral("special");
    special.sessions << QStringLiteral("sw-42");
    store.upsert(network);
    store.upsert(core);
    store.upsert(special);

    auto nameFor = [&](const QString &id, const QString &folder, bool claudeOnly = false) {
        const vault::Entry *e = store.forSession(id, folder, claudeOnly);
        return e ? e->name : QString();
    };
    EXPECT_EQ(nameFor(QStringLiteral("x"), QStringLiteral("Network/Access")), QStringLiteral("network admin"));
    EXPECT_EQ(nameFor(QStringLiteral("x"), QStringLiteral("Network/Core/Room 2")), QStringLiteral("core admin"));  // deepest
    EXPECT_EQ(nameFor(QStringLiteral("sw-42"), QStringLiteral("Network/Core")), QStringLiteral("special"));  // direct link
    EXPECT_EQ(nameFor(QStringLiteral("x"), QStringLiteral("Networking")), QString());  // not a sub-folder
    EXPECT_EQ(nameFor(QStringLiteral("x"), QStringLiteral("Network/Access"), true), QString());
    EXPECT_EQ(nameFor(QStringLiteral("sw-42"), QStringLiteral("Network/Core"), true), QStringLiteral("core admin"));

    store.renameFolder(QStringLiteral("Network"), QStringLiteral("LAN"));
    EXPECT_EQ(nameFor(QStringLiteral("x"), QStringLiteral("LAN/Core")), QStringLiteral("core admin"));
    vault::Store loaded;
    loaded.load();
    ASSERT_EQ(loaded.entries().size(), 3);
    EXPECT_EQ(loaded.entries().at(1).folders, QStringList{QStringLiteral("LAN/Core")});
    EXPECT_TRUE(loaded.entries().at(1).claude);
    EXPECT_EQ(loaded.entries().at(2).sessions, QStringList{QStringLiteral("sw-42")});
    SessionStore::setDataDirectory(QString());
}

TEST(Vault, NamesTheUserOfAPasswordPrompt) {
    EXPECT_EQ(vault::promptUser(QStringLiteral("admin@10.0.0.1's password:")), QStringLiteral("admin"));
    EXPECT_EQ(vault::promptUser(QStringLiteral("[sudo] password for admin-emf: ")), QStringLiteral("admin-emf"));
    EXPECT_EQ(vault::promptUser(QStringLiteral("Password:")), QString());
    EXPECT_EQ(vault::promptUser(QStringLiteral("Enter passphrase for key 'id':")), QString());
}

TEST(Vault, KnowsWhenEnableIsAsked) {
    EXPECT_TRUE(vault::wantsEnable({QStringLiteral("SW>enable"), QStringLiteral("Password:")}));
    EXPECT_TRUE(vault::wantsEnable({QStringLiteral("SW>en"), QStringLiteral("Password: ")}));
    EXPECT_TRUE(vault::wantsEnable({QStringLiteral("user@host:~$ su -"), QStringLiteral("Password:")}));
    EXPECT_FALSE(vault::wantsEnable({QStringLiteral("login as: admin"), QStringLiteral("admin@h's password:")}));
    EXPECT_FALSE(vault::wantsEnable({QStringLiteral("User Name:admin"), QStringLiteral("Password:")}));
    EXPECT_FALSE(vault::wantsEnable({QStringLiteral("user@host:~$ sudo -v"), QStringLiteral("[sudo] password for user:")}));
    EXPECT_FALSE(vault::wantsEnable({QStringLiteral("SW>enable")}));
}

TEST(Vault, RemembersRefusedDevices) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    SessionStore::setDataDirectory(dir.path());
    vault::Store store;
    vault::Entry e;
    e.name = QStringLiteral("admin access default");
    e.user = QStringLiteral("admin");
    e.setPassword(QStringLiteral("old-Secret1"));
    store.upsert(e);
    const QString id = store.entries().first().id;
    const QDateTime when(QDate(2026, 12, 9), QTime(14, 2));
    store.markRefused(id, QStringLiteral("10.1.4.42"), when);
    store.markRefused(id, QStringLiteral("10.1.4.43"), when);
    EXPECT_EQ(vault::shortDate(store.refusedOn(id, QStringLiteral("10.1.4.42"))), QStringLiteral("2026-12-09 14:02"));
    EXPECT_TRUE(store.refusedOn(id, QStringLiteral("10.1.4.99")).isEmpty());

    // Kept in vault.json, without any secret in clear.
    {
        vault::Store loaded;
        loaded.load();
        ASSERT_EQ(loaded.entries().size(), 1);
        EXPECT_EQ(loaded.entries().first().refused.size(), 2);
        EXPECT_FALSE(loaded.refusedOn(id, QStringLiteral("10.1.4.43")).isEmpty());
    }
    // One device accepted it.
    store.clearRefused(id, QStringLiteral("10.1.4.43"));
    EXPECT_TRUE(store.refusedOn(id, QStringLiteral("10.1.4.43")).isEmpty());
    EXPECT_FALSE(store.refusedOn(id, QStringLiteral("10.1.4.42")).isEmpty());

    // Editing the account without a new password keeps the refusals...
    vault::Entry edited = *store.find(id);
    edited.note = QStringLiteral("RADIUS only");
    store.upsert(edited);
    EXPECT_FALSE(store.refusedOn(id, QStringLiteral("10.1.4.42")).isEmpty());
    // ...a new password forgets them.
    edited = *store.find(id);
    edited.setPassword(QStringLiteral("new-Secret2"));
    store.upsert(edited);
    EXPECT_TRUE(store.find(id)->refused.isEmpty());

    store.markRefused(id, QStringLiteral("10.1.4.42"), when);
    store.clearRefused(id);
    EXPECT_TRUE(store.find(id)->refused.isEmpty());
    SessionStore::setDataDirectory(QString());
}

TEST(Vault, SearchesAccountsByNameUserFolderAndDevice) {
    QList<vault::Entry> entries(4);
    entries[0].name = QStringLiteral("admin access default");
    entries[0].user = QStringLiteral("admin");
    entries[0].sessions << QStringLiteral("s-old");
    entries[1].name = QStringLiteral("RADIUS AD");
    entries[1].user = QStringLiteral("nwitz");
    entries[1].folders << QStringLiteral("EMF/Switches");
    entries[2].name = QStringLiteral("Firewall");
    entries[2].user = QStringLiteral("fwadmin");
    entries[2].sessions << QStringLiteral("s-fw");
    entries[3].name = QStringLiteral("Linux servers");
    entries[3].user = QStringLiteral("root");
    entries[3].folders << QStringLiteral("EMF/Servers");
    const QList<vault::Device> devices{
        {QStringLiteral("s-a42"), QStringLiteral("A42-SW-02"), QStringLiteral("EMF/Switches/A42"), QStringLiteral("10.1.4.42"), QStringLiteral("fs")},
        {QStringLiteral("s-c24"), QStringLiteral("C24-SW-01"), QStringLiteral("EMF/Switches/C24"), QStringLiteral("10.1.0.60"), QStringLiteral("fs")},
        {QStringLiteral("s-old"), QStringLiteral("300-SW-01"), QStringLiteral("EMF/Cisco"), QStringLiteral("10.1.4.30"), QStringLiteral("cisco")},
        {QStringLiteral("s-fw"), QStringLiteral("B22-FW-02"), QStringLiteral("EMF/Firewall"), QStringLiteral("10.0.2.1"), QStringLiteral("sonicwall")},
        {QStringLiteral("s-web"), QStringLiteral("web-01"), QStringLiteral("EMF/Servers"), QStringLiteral("10.1.0.10"), QStringLiteral("ubuntu")},
    };
    auto names = [&](const QString &query) {
        QStringList out;
        for (int i : vault::find(query, entries, devices)) out << entries.at(i).name;
        return out;
    };
    EXPECT_EQ(names(QString()).size(), 4);  // no search: all, in order
    EXPECT_EQ(names(QStringLiteral("radius")), QStringList{QStringLiteral("RADIUS AD")});
    EXPECT_EQ(names(QStringLiteral("a42 sw2")), QStringList{QStringLiteral("RADIUS AD")});      // a device in its folder
    EXPECT_EQ(names(QStringLiteral("fs")), QStringList{QStringLiteral("RADIUS AD")});           // the system of its devices
    EXPECT_EQ(names(QStringLiteral("cisco")), QStringList{QStringLiteral("admin access default")});
    EXPECT_EQ(names(QStringLiteral("10.0.2.1")), QStringList{QStringLiteral("Firewall")});      // an address
    EXPECT_EQ(names(QStringLiteral("10.1.0.0/24")), (QStringList{QStringLiteral("RADIUS AD"), QStringLiteral("Linux servers")}));
    EXPECT_EQ(names(QStringLiteral("root")), QStringList{QStringLiteral("Linux servers")});     // the user
    EXPECT_EQ(names(QStringLiteral("servers web")), QStringList{QStringLiteral("Linux servers")});
    EXPECT_TRUE(names(QStringLiteral("b22 switch")).isEmpty());
    // The name first: "admin" names an account before the users that start with it.
    EXPECT_EQ(names(QStringLiteral("admin")).value(0), QStringLiteral("admin access default"));
}
