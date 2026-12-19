// src/screens/algo_trading/PaperRules.cpp
#include "screens/algo_trading/PaperRules.h"

#include <QJsonArray>
#include <QTimeZone>

#include <cmath>

namespace finterm::screens {

QDate paper_last_closed_session(const QDateTime& now) {
    const QDateTime ny = now.toTimeZone(QTimeZone("America/New_York"));
    QDate d = ny.date();
    if (d.dayOfWeek() > 5 || ny.time() < QTime(16, 10))
        d = d.addDays(-1);
    while (d.dayOfWeek() > 5)
        d = d.addDays(-1);
    return d;
}

PaperNext paper_next_action(const QJsonObject& replay) {
    const QJsonArray entry = replay.value(QStringLiteral("entry")).toArray();
    const QJsonArray exit = replay.value(QStringLiteral("exit")).toArray();
    const QJsonArray position = replay.value(QStringLiteral("position")).toArray();
    if (entry.isEmpty() || position.isEmpty() || !position.last().isDouble())
        return PaperNext::Unknown;
    const bool e = entry.last().toInt() != 0;
    const bool x = !exit.isEmpty() && exit.last().toInt() != 0;
    if (position.last().toDouble() > 0)
        return x ? PaperNext::Sell : PaperNext::Hold;
    return e && !x ? PaperNext::Buy : PaperNext::Wait;
}

} // namespace finterm::screens
