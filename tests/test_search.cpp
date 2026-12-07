// Copyright 2026 FastShell contributors. Apache-2.0.
#include <gtest/gtest.h>

#include "app/SessionSearch.h"

namespace {

search::Item item(const QString &name, const QString &folder = {}, const QString &host = {}, const QString &os = {},
                  const QString &kind = QStringLiteral("ssh")) {
    return search::Item{name, folder, host, os, kind};
}

QStringList names(const QList<int> &order, const QList<search::Item> &items) {
    QStringList out;
    for (int i : order) out << items.at(i).name;
    return out;
}

const QList<search::Item> &fleet() {
    static const QList<search::Item> items{
        item(QStringLiteral("A41-SW-03"), QStringLiteral("EMF/A41"), QStringLiteral("10.1.4.22"), QStringLiteral("fs")),
        item(QStringLiteral("A41-SW-10"), QStringLiteral("EMF/A41"), QStringLiteral("10.1.4.30"), QStringLiteral("fs")),
        item(QStringLiteral("A41-SW-2"), QStringLiteral("EMF/A41"), QStringLiteral("10.1.4.21"), QStringLiteral("fs")),
        item(QStringLiteral("A42-SW-01"), QStringLiteral("EMF/A42"), QStringLiteral("10.1.4.8"), QStringLiteral("cisco")),
        item(QStringLiteral("CORE-SW-1"), QStringLiteral("EMF/B22"), QStringLiteral("10.0.2.1"), QStringLiteral("fsos")),
        item(QStringLiteral("Console USB"), QStringLiteral("Lab"), QStringLiteral("COM3"), {}, QStringLiteral("serial")),
        item(QStringLiteral("srv-web (192.168.10.5)"), QStringLiteral("Servers"), {}, QStringLiteral("ubuntu")),
    };
    return items;
}

}  // namespace

TEST(SessionSearch, Tokens) {
    EXPECT_EQ(search::tokens(QStringLiteral("A41-SW-03")), (QStringList{"a", "41", "sw", "3"}));
    EXPECT_EQ(search::tokens(QStringLiteral("port 00")), (QStringList{"port", "0"}));
}

TEST(SessionSearch, ExactNameAndHostFirst) {
    const auto &items = fleet();
    EXPECT_EQ(search::score(QStringLiteral("a41-sw-03"), items.at(0)), 100);
    EXPECT_EQ(search::score(QStringLiteral("10.1.4.22"), items.at(0)), 95);
    EXPECT_EQ(search::score(QStringLiteral("com3"), items.at(5)), 95);
    EXPECT_EQ(search::pick(QStringLiteral("A42-SW-01"), items), 3);
    EXPECT_EQ(search::pick(QStringLiteral("10.0.2.1"), items), 4);
}

TEST(SessionSearch, WordsInAnyOrderWithoutSeparatorsOrZeros) {
    const auto &items = fleet();
    EXPECT_GT(search::score(QStringLiteral("a41 sw3"), items.at(0)), 0);
    EXPECT_GT(search::score(QStringLiteral("sw 3 a41"), items.at(0)), 0);
    EXPECT_GT(search::score(QStringLiteral("A41SW03"), items.at(0)), 0) << "letters and numbers apart";
    EXPECT_EQ(search::score(QStringLiteral("a41 sw4"), items.at(0)), 0);
    EXPECT_EQ(search::pick(QStringLiteral("a41 sw 3"), items), 0);
    // The last word may be unfinished, the others are whole.
    EXPECT_GT(search::score(QStringLiteral("A41-SW-0"), items.at(0)), 0);
    EXPECT_EQ(search::score(QStringLiteral("a5 sw"), items.at(0)), 0);
}

TEST(SessionSearch, FolderSystemAndType) {
    const auto &items = fleet();
    EXPECT_EQ(names(search::rank(QStringLiteral("cisco"), items), items), QStringList{"A42-SW-01"});
    // "fs" is a whole system name: not "fsos".
    EXPECT_EQ(names(search::rank(QStringLiteral("fs"), items), items),
              (QStringList{"A41-SW-2", "A41-SW-03", "A41-SW-10"}));
    EXPECT_EQ(names(search::rank(QStringLiteral("serial"), items), items), QStringList{"Console USB"});
    EXPECT_EQ(names(search::rank(QStringLiteral("b22 sw"), items), items), QStringList{"CORE-SW-1"});
    EXPECT_EQ(names(search::rank(QStringLiteral("ubuntu web"), items), items), QStringList{"srv-web (192.168.10.5)"});
}

TEST(SessionSearch, Addresses) {
    const auto &items = fleet();
    EXPECT_EQ(names(search::rank(QStringLiteral("10.1.4."), items), items),
              (QStringList{"A41-SW-2", "A41-SW-03", "A41-SW-10", "A42-SW-01"}));
    EXPECT_EQ(names(search::rank(QStringLiteral("10.1.4.0/24"), items), items).size(), 4);
    EXPECT_EQ(names(search::rank(QStringLiteral("10.1.4.20/30"), items), items),
              (QStringList{"A41-SW-2", "A41-SW-03"}));
    // "10.1.4.2" is a whole address: not 10.1.4.22.
    EXPECT_TRUE(search::rank(QStringLiteral("10.1.4.2"), items).isEmpty());
    // An address written in the name.
    EXPECT_EQ(search::pick(QStringLiteral("192.168.10.5"), items), 6);
    // An address and words together.
    EXPECT_EQ(names(search::rank(QStringLiteral("10.1.4.0/24 cisco"), items), items), QStringList{"A42-SW-01"});
}

TEST(SessionSearch, RankAndPick) {
    const auto &items = fleet();
    // Natural order: 2 before 3 before 10.
    EXPECT_EQ(names(search::rank(QStringLiteral("a41"), items), items), (QStringList{"A41-SW-2", "A41-SW-03", "A41-SW-10"}));
    // Everything for an empty query, by folder then name.
    EXPECT_EQ(search::rank(QString(), items).size(), items.size());
    EXPECT_EQ(search::pick(QString(), items), -1);
    // "sw-1": the name that starts with it before the one that only contains it.
    QList<int> tied;
    EXPECT_EQ(search::pick(QStringLiteral("a41"), items, &tied), -1);
    EXPECT_EQ(tied.size(), 3);
    const QList<search::Item> two{item(QStringLiteral("CORE-SW-1")), item(QStringLiteral("SW-1"))};
    EXPECT_EQ(search::pick(QStringLiteral("sw-1"), two), 1);  // exact name
    const QList<search::Item> prefix{item(QStringLiteral("CORE-SW-1")), item(QStringLiteral("SW-1-BACKUP"))};
    EXPECT_EQ(search::pick(QStringLiteral("sw 1"), prefix), 1);
    EXPECT_EQ(search::pick(QStringLiteral("nothing"), items, &tied), -1);
}
