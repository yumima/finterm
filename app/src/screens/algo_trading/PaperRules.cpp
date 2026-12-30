// src/screens/algo_trading/PaperRules.cpp
#include "screens/algo_trading/PaperRules.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace finterm::screens {

namespace {

/// A replay date ("2026-12-28", or with a time after it).
QDate bar_date(const QJsonValue& v) {
    return QDate::fromString(v.toString().left(10), Qt::ISODate);
}

} // namespace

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

QDate paper_last_bar(const QJsonObject& replay) {
    const QJsonArray dates = replay.value(QStringLiteral("dates")).toArray();
    return dates.isEmpty() ? QDate() : bar_date(dates.last());
}

PaperStage paper_stage(const QJsonObject& replay, QDate started) {
    const QJsonArray dates = replay.value(QStringLiteral("dates")).toArray();
    const auto bars = std::count_if(dates.begin(), dates.end(), [started](const QJsonValue& v) {
        const QDate d = bar_date(v);
        return d.isValid() && d >= started;
    });
    return bars == 0 ? PaperStage::Waiting : bars == 1 ? PaperStage::FirstDay : PaperStage::Running;
}

PaperRefusal paper_refusal(const QJsonObject& envelope) {
    // The sentences of vbt_engine.py and price_store.py: only the one-bar refusal also carries a number.
    static const QRegularExpression none(QStringLiteral("^No bars from | has no (\\w+ )?bars between "));
    static const QRegularExpression dated(QStringLiteral("^The period has 1 bar\\(s\\) \\((\\d{4}-\\d{2}-\\d{2})\\)"));
    const QString text = envelope.value(QStringLiteral("error")).toString();
    const int bars = envelope.value(QStringLiteral("periodBars")).toInt(-1);
    if (bars == 0 || text.contains(none))
        return {0, {}};
    if (bars == 1)
        return {1, QDate::fromString(dated.match(text).captured(1), Qt::ISODate)};
    if (text.contains(QLatin1String("fewer than 2 bars in the period")))
        return {1, {}};
    return {};
}

QDate paper_only_bar(const QJsonObject& envelope, QDate asked) {
    static const QRegularExpression ends(QStringLiteral("its history (?:on Yahoo )?ends (\\d{4}-\\d{2}-\\d{2})"));
    const PaperRefusal refusal = paper_refusal(envelope);
    if (refusal.bars == 1)
        return refusal.bar.isValid() ? refusal.bar : asked;
    return QDate::fromString(ends.match(envelope.value(QStringLiteral("error")).toString()).captured(1), Qt::ISODate);
}

QString paper_status(const QMap<QString, QDate>& last_bars, QDate expected) {
    if (last_bars.isEmpty())
        return QCoreApplication::translate("PaperPanel", "No price bar received yet.");
    QStringList all;
    QStringList late;
    QDate first;
    bool same = true;
    for (auto it = last_bars.cbegin(); it != last_bars.cend(); ++it) {
        if (!it.value().isValid() || it.value() < expected)
            late << it.key();
        if (!it.value().isValid())
            continue;
        all << it.key() + QLatin1Char(' ') + it.value().toString(Qt::ISODate);
        if (!first.isValid())
            first = it.value();
        same = same && it.value() == first;
    }
    QString text;
    if (all.isEmpty())
        text = QCoreApplication::translate("PaperPanel", "No recent price bar received.");
    else if (same)
        text = QCoreApplication::translate("PaperPanel", "To the close of %1, the last price bar received.")
                   .arg(first.toString(Qt::ISODate));
    else
        text = QCoreApplication::translate("PaperPanel", "Last price bars received: %1.").arg(all.join(QStringLiteral(", ")));
    if (!late.isEmpty())
        text += QLatin1Char(' ') + QCoreApplication::translate("PaperPanel", "The close of %1 is not available yet for %2 "
                                                                             "(late, or the market was closed).")
                                       .arg(expected.toString(Qt::ISODate), late.join(QStringLiteral(", ")));
    return text;
}

QString paper_no_fills(const QJsonObject& replay) {
    const QJsonValue fills = replay.value(QStringLiteral("fills"));
    if (!fills.isArray() || !fills.toArray().isEmpty())
        return {};
    const QJsonArray entry = replay.value(QStringLiteral("entry")).toArray();
    const bool signal = std::any_of(entry.begin(), entry.end(), [](const QJsonValue& v) { return v.toInt() != 0; });
    return signal ? QCoreApplication::translate("PaperPanel", "The buy rules were met, but no order was filled in this "
                                                              "period. Try another strategy or symbol.")
                  : QCoreApplication::translate("PaperPanel", "The buy rules never triggered in this period, so nothing "
                                                              "was bought. Try another strategy or symbol.");
}

} // namespace finterm::screens
