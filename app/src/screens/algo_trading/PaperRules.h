#pragma once
// src/screens/algo_trading/PaperRules.h — the ALGO › PAPER rules that need no widgets (tested alone).

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <cmath>
#include <limits>

namespace finterm::screens {

/// The last US session whose daily bar is final at `now`: today's after 16:10 New York time on a weekday,
/// else the weekday before. Holidays are not known here; the engine then ends at the last bar there is.
QDate paper_last_closed_session(const QDateTime& now);

/// The year a rehearsal replays: up to the last closed session, from the same day a year before (or the Monday
/// after it, on a weekend).
struct PaperRehearsal {
    QDate start;
    QDate end;
};

inline PaperRehearsal paper_rehearsal(const QDateTime& now) {
    const QDate end = paper_last_closed_session(now);
    QDate start = end.addYears(-1);
    while (start.dayOfWeek() > 5)
        start = start.addDays(1);
    return {start, end};
}

/// What the rules ask for at the next open, from the replay block of a run that ends at the last close.
enum class PaperNext { Unknown, Buy, Sell, Hold, Wait };
PaperNext paper_next_action(const QJsonObject& replay);

/// the fake money a new paper trade starts with
inline constexpr double kPaperStartCapital = 10000.0;

/// A paper trade as an account at the last close. What the replay does not say is NaN, never 0.
struct PaperAccount {
    double start;
    double value;
    double cash;
    double shares;
    double profit;
};

inline PaperAccount paper_account(const QJsonObject& replay, double capital) {
    const auto last = [&replay](const QString& key) {
        const QJsonArray a = replay.value(key).toArray();
        for (qsizetype i = a.size() - 1; i >= 0; --i)
            if (a.at(i).isDouble() && std::isfinite(a.at(i).toDouble()))
                return a.at(i).toDouble();
        return std::numeric_limits<double>::quiet_NaN();
    };
    const double value = last(QStringLiteral("equity"));
    return {capital, value, last(QStringLiteral("cash")), last(QStringLiteral("position")), value - capital};
}

} // namespace finterm::screens
