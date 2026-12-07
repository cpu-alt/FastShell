// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Finding a device among many saved sessions, the same way in the Sessions
// panel and for Claude:
// - words in any order, each found in the name, the folder, the host, the
//   system (cisco, fs, ubuntu...) or the type (ssh, serial...);
// - separators and leading zeros do not matter: "a41 sw3" finds "A41-SW-03",
//   and the last word may be unfinished ("A41-SW-0");
// - addresses: "10.1.4.22", a prefix "10.1.4." or a subnet "10.1.4.0/24".
// No GUI here: tested.
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace search {

struct Item {
    QString name;
    QString folder;  // "EMFNet/Switches/A41"
    QString host;    // address or COM port
    QString os;      // "cisco", "fs", "ubuntu"... (may be empty)
    QString kind;    // "ssh", "serial", "telnet", "local"
};

// How well the query names the item: 0 = no match, higher is better.
// 100 exact name, 95 exact host, 70 address in the prefix / subnet, 60 all
// words in the name, 50 all words somewhere. An empty query matches (1).
int score(const QString &query, const Item &item);

// Indexes of the matching items, best first (then by folder and name).
QList<int> rank(const QString &query, const QList<Item> &items);

// The item a query names without doubt: an exact name or host, or a single
// best match. -1 if none; ambiguous (when not null) gets the tied indexes.
int pick(const QString &query, const QList<Item> &items, QList<int> *ambiguous = nullptr);

// Lower case words, letters and numbers apart, numbers without leading
// zeros: "A41-SW-03" -> a, 41, sw, 3.
QStringList tokens(const QString &text);

}  // namespace search
