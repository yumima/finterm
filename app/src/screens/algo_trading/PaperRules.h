#pragma once
// src/screens/algo_trading/PaperRules.h — the STRATEGY › PAPER TRADE rules that need no widgets (tested alone).

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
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

/// The date of the last price bar in a replay block; invalid when it holds none.
QDate paper_last_bar(const QJsonObject& replay);

/// How far a paper trade is, by the price bars received on or after its start day: none, one, or more.
enum class PaperStage { Waiting, FirstDay, Running };
PaperStage paper_stage(const QJsonObject& replay, QDate started);

/// What the engine says of the price bars when it refuses a run, from its reply.
struct PaperRefusal {
    int bars = -1; ///< bars in the period: 0, or 1 (at most one, when `bar` is invalid); -1: refused for another reason
    QDate bar;     ///< the date of that one bar, when named

    bool too_few() const { return bars >= 0; }
    /// Certain that there is no bar on or after `started`, a day inside the period.
    bool none_since(QDate started) const { return bars == 0 || (bars == 1 && bar.isValid() && bar < started); }
};
PaperRefusal paper_refusal(const QJsonObject& envelope);

/// The day of a symbol's only price bar, from the refusal of a run of the day `asked` alone (no warm-up bars):
/// `asked` when the bar is that day's, else the day the engine says the history ends; invalid when it says neither.
QDate paper_only_bar(const QJsonObject& envelope, QDate asked);

/// The status line once all is computed: the last bar received (by symbol; an invalid date when none came), and which
/// symbols have no bar yet for `expected`, the clock's last closed session.
QString paper_status(const QMap<QString, QDate>& last_bars, QDate expected);

/// Why a replay bought nothing; empty when it has fills, or does not say.
QString paper_no_fills(const QJsonObject& replay);

} // namespace finterm::screens
