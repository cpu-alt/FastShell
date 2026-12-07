// Copyright 2026 FastShell contributors. Apache-2.0.
#include "app/SessionSearch.h"

#include <QHostAddress>
#include <QRegularExpression>

#include <algorithm>

namespace search {

namespace {

// Raw tokens (as typed) and normalized ones side by side.
struct Words {
    QStringList raw;
    QStringList norm;
};

Words split(const QString &text) {
    static const QRegularExpression re(QStringLiteral(R"([A-Za-z]+|\d+)"));
    Words w;
    for (auto it = re.globalMatch(text); it.hasNext();) {
        QString t = it.next().captured(0).toLower();
        w.raw << t;
        if (t.at(0).isDigit()) {
            qsizetype i = 0;
            while (i + 1 < t.size() && t.at(i) == QLatin1Char('0')) ++i;
            t = t.mid(i);
        }
        w.norm << t;
    }
    return w;
}

// The query word's tokens appear one after the other in the target; the
// last one may be the start of a target token ("sw-0" in "SW-03").
bool containsRun(const Words &target, const Words &word) {
    if (word.norm.isEmpty()) return true;
    const qsizetype n = word.norm.size();
    for (qsizetype start = 0; start + n <= target.norm.size(); ++start) {
        bool ok = true;
        for (qsizetype k = 0; k < n && ok; ++k) {
            const qsizetype t = start + k;
            ok = target.norm.at(t) == word.norm.at(k) ||
                 (k == n - 1 && (target.raw.at(t).startsWith(word.raw.at(k)) || target.norm.at(t).startsWith(word.norm.at(k))));
        }
        if (ok) return true;
    }
    return false;
}

bool looksLikeAddress(const QString &word) {
    static const QRegularExpression re(QStringLiteral(R"(^\d{1,3}(\.\d{1,3}){1,3}\.?(/\d{1,2})?$)"));
    return re.match(word).hasMatch();
}

// IPv4 addresses written in the host and the name ("A41-SW-03 (10.1.4.22)").
QStringList addressesOf(const Item &item) {
    static const QRegularExpression re(QStringLiteral(R"(\b\d{1,3}(\.\d{1,3}){3}\b)"));
    QStringList out;
    for (const QString &text : {item.host, item.name}) {
        for (auto it = re.globalMatch(text); it.hasNext();) out << it.next().captured(0);
    }
    return out;
}

// "10.1.4.22" (exact), "10.1.4." / "10.1.4" (prefix on whole bytes) or "10.1.4.0/24".
bool addressMatches(const QString &word, const QStringList &addresses) {
    if (word.contains(QLatin1Char('/'))) {
        const std::pair<QHostAddress, int> subnet = QHostAddress::parseSubnet(word);
        if (subnet.first.isNull()) return false;
        return std::any_of(addresses.cbegin(), addresses.cend(),
                           [&](const QString &a) { return QHostAddress(a).isInSubnet(subnet); });
    }
    QString prefix = word;
    const bool whole = prefix.count(QLatin1Char('.')) == 3 && !prefix.endsWith(QLatin1Char('.'));
    if (!prefix.endsWith(QLatin1Char('.')) && !whole) prefix += QLatin1Char('.');
    return std::any_of(addresses.cbegin(), addresses.cend(),
                       [&](const QString &a) { return whole ? a == prefix : a.startsWith(prefix); });
}

}  // namespace

QStringList tokens(const QString &text) {
    return split(text).norm;
}

int score(const QString &query, const Item &item) {
    const QString q = query.trimmed();
    if (q.isEmpty()) return 1;
    if (item.name.compare(q, Qt::CaseInsensitive) == 0) return 100;
    if (!item.host.isEmpty() && item.host.compare(q, Qt::CaseInsensitive) == 0) return 95;

    const Words name = split(item.name);
    Words other = split(item.folder + QLatin1Char(' ') + item.host);  // folder and host
    const Words os = split(item.os + QLatin1Char(' ') + item.kind);
    const QStringList addresses = addressesOf(item);
    const QStringList words = q.split(QRegularExpression(QStringLiteral(R"(\s+)")), Qt::SkipEmptyParts);

    bool allInName = true;
    bool addressOnly = true;
    for (const QString &w : words) {
        if (looksLikeAddress(w)) {
            if (!addressMatches(w, addresses)) return 0;
            continue;
        }
        addressOnly = false;
        const Words word = split(w);
        if (word.norm.isEmpty()) continue;  // punctuation only
        if (containsRun(name, word)) continue;
        allInName = false;
        // The system and the type must be named whole ("fs" is not "fsos").
        const bool isOs = word.norm.size() == 1 && os.norm.contains(word.norm.first());
        if (!isOs && !containsRun(other, word)) return 0;
    }
    if (addressOnly) return 70;
    int s = allInName ? 60 : 50;
    // The name starts with the query: a little higher ("SW-1" before "CORE-SW-1").
    const Words whole = split(q);
    if (!whole.norm.isEmpty() && !name.norm.isEmpty() && containsRun(Words{name.raw.mid(0, whole.norm.size()), name.norm.mid(0, whole.norm.size())}, whole)) {
        s += 5;
    }
    return s;
}

QList<int> rank(const QString &query, const QList<Item> &items) {
    QList<int> scores(items.size());
    QList<int> order;
    for (qsizetype i = 0; i < items.size(); ++i) {
        scores[i] = score(query, items.at(i));
        if (scores.at(i) > 0) order << int(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        if (scores.at(a) != scores.at(b)) return scores.at(a) > scores.at(b);
        const int folder = items.at(a).folder.compare(items.at(b).folder, Qt::CaseInsensitive);
        if (folder != 0) return folder < 0;
        // Natural order of the names: "SW-2" before "SW-10".
        const QStringList ta = tokens(items.at(a).name), tb = tokens(items.at(b).name);
        for (qsizetype i = 0; i < std::min(ta.size(), tb.size()); ++i) {
            if (ta.at(i) == tb.at(i)) continue;
            bool na = false, nb = false;
            const qlonglong va = ta.at(i).toLongLong(&na), vb = tb.at(i).toLongLong(&nb);
            if (na && nb) return va < vb;
            return ta.at(i) < tb.at(i);
        }
        return ta.size() < tb.size();
    });
    return order;
}

int pick(const QString &query, const QList<Item> &items, QList<int> *ambiguous) {
    const QList<int> order = rank(query, items);
    if (order.isEmpty() || query.trimmed().isEmpty()) return -1;
    const int best = score(query, items.at(order.first()));
    QList<int> tied;
    for (int i : order) {
        if (score(query, items.at(i)) == best) tied << i;
    }
    if (tied.size() == 1) return tied.first();
    // Several sessions with exactly that name or host: the first (same device).
    if (best >= 95) return tied.first();
    if (ambiguous) *ambiguous = tied;
    return -1;
}

}  // namespace search
