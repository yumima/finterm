#pragma once
// The arithmetic behind the insider panel: what was bought and sold inside a
// period, month by month and person by person.
//
// Kept apart from the widgets so it can be tested without one. Two rules run
// through all of it, and both come from plans/research/ownership_research:
//
//   * Only open-market trades in the common stock (codes P and S) are counted.
//     A grant vesting, an option exercised, shares withheld for tax — none is
//     a decision about price, and a net figure that includes them reads as
//     constant selling at every company that pays in stock.
//   * A buy by a 10% owner or under a 10b5-1 plan is counted apart, never in
//     the headline: on our own universe both are followed by negative median
//     returns (plans/research/form4_forward_returns). Sells are kept whole,
//     with the part sold under a plan stated, because a plan sale is the
//     routine kind and the reader should see how much of the selling it is.

#include "screens/ownership/OwnershipTypes.h"

#include <QDate>
#include <QHash>
#include <QSet>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>

namespace finterm::ownership {

/// An open-market trade in the stock itself — the only rows the panel counts.
inline bool is_decision(const InsiderTransaction& t) {
    return t.open_market && !t.derivative && t.date.isValid();
}

inline bool in_period(const InsiderTransaction& t, const QDate& from, const QDate& to) {
    return t.date.isValid() && (!from.isValid() || t.date >= from) && (!to.isValid() || t.date <= to);
}

/// The size of a trade against what the insider held before it.
///
/// A director selling 2% of a holding and one selling 80% file the same form.
/// Absent when the filing gives no holding, and absent for a first purchase:
/// a rise from nothing has no percentage.
inline std::optional<double> holding_change(const InsiderTransaction& t) {
    if (!t.shares || !t.shares_held_after || *t.shares <= 0.0)
        return std::nullopt;
    const double before = t.acquired ? *t.shares_held_after - *t.shares : *t.shares_held_after + *t.shares;
    if (before <= 0.0)
        return std::nullopt;
    return (t.acquired ? *t.shares : -*t.shares) / before;
}

/// The last close on or before a day, from a series sorted oldest first.
inline std::optional<double> close_on_or_before(const QVector<DailyClose>& closes, const QDate& day) {
    auto it = std::upper_bound(closes.begin(), closes.end(), day,
                               [](const QDate& d, const DailyClose& c) { return d < c.date; });
    if (it == closes.begin())
        return std::nullopt;
    return std::prev(it)->close;
}

/// Open-market trades in the period whose filed price is not in the unit the
/// stock is quoted in — more than double the close that day, or under half.
///
/// Found on Alibaba: some insiders file in ordinary shares at $14 and others
/// in ADSs at $95, eight to one. The dollar value of each trade is right
/// either way; an average of the two prices, set beside the quote, says the
/// insiders bought at a sixth of the market. The same happens to trades
/// filed before a split against split-adjusted closes. Trades the price
/// history does not reach are not counted either way.
inline int trades_priced_off_quote(const QVector<InsiderTransaction>& tx, const QVector<DailyClose>& closes,
                                   const QDate& from, const QDate& to) {
    int n = 0;
    for (const auto& t : tx) {
        if (!is_decision(t) || !in_period(t, from, to) || !t.price || *t.price <= 0.0)
            continue;
        const auto close = close_on_or_before(closes, t.date);
        if (!close || *close <= 0.0)
            continue;
        const double ratio = *t.price / *close;
        if (ratio > 2.0 || ratio < 0.5)
            ++n;
    }
    return n;
}

/// What happened inside one period.
struct ActivitySummary {
    // Buys by insiders deciding for themselves.
    int buys = 0;
    int buyers = 0;
    double buy_value = 0.0;
    double buy_shares = 0.0;
    QDate last_buy;
    // Buys shown but kept out of the figures above.
    int unscored_buys = 0;
    double unscored_buy_value = 0.0;

    int sells = 0;
    int sellers = 0;
    double sell_value = 0.0;
    double sell_shares = 0.0;
    QDate last_sell;
    double plan_sell_value = 0.0; ///< the part of sell_value under a 10b5-1 plan

    /// The largest single buy and single sale by dollar value, by pointer into
    /// the vector summarised — valid only while that vector is.
    const InsiderTransaction* largest_buy = nullptr;
    const InsiderTransaction* largest_sell = nullptr;

    /// Average price paid and received, weighted by shares — the figure to set
    /// against today's price. Absent when nothing was traded on that side.
    std::optional<double> avg_buy_price() const {
        return buy_shares > 0.0 ? std::optional<double>(buy_value / buy_shares) : std::nullopt;
    }
    std::optional<double> avg_sell_price() const {
        return sell_shares > 0.0 ? std::optional<double>(sell_value / sell_shares) : std::nullopt;
    }

    bool any() const { return buys + sells + unscored_buys > 0; }
    double net_value() const { return buy_value - sell_value; }
    double net_shares() const { return buy_shares - sell_shares; }
    /// Share of the selling that was scheduled in advance; absent with no sells.
    std::optional<double> plan_sell_share() const {
        return sell_value > 0.0 ? std::optional<double>(plan_sell_value / sell_value) : std::nullopt;
    }
};

inline ActivitySummary summarize_activity(const QVector<InsiderTransaction>& tx, const QDate& from, const QDate& to) {
    ActivitySummary s;
    QSet<QString> buyers, sellers;
    for (const auto& t : tx) {
        if (!is_decision(t) || !in_period(t, from, to))
            continue;
        const double value = t.value.value_or(0.0);
        const double shares = t.shares.value_or(0.0);
        if (t.acquired) {
            if (!t.scorable_buy()) {
                ++s.unscored_buys;
                s.unscored_buy_value += value;
                continue;
            }
            ++s.buys;
            // Value and shares move together or not at all, so the average
            // price is never a value divided by somebody else's shares.
            if (t.value && t.shares) {
                s.buy_value += value;
                s.buy_shares += shares;
            }
            if (t.value && (!s.largest_buy || value > s.largest_buy->value.value_or(0.0)))
                s.largest_buy = &t;
            buyers.insert(t.insider);
            s.last_buy = std::max(s.last_buy, t.date);
        } else {
            ++s.sells;
            if (t.value && t.shares) {
                s.sell_value += value;
                s.sell_shares += shares;
            }
            if (t.value && (!s.largest_sell || value > s.largest_sell->value.value_or(0.0)))
                s.largest_sell = &t;
            sellers.insert(t.insider);
            s.last_sell = std::max(s.last_sell, t.date);
            if (t.plan_10b5_1.value_or(false) && t.value && t.shares)
                s.plan_sell_value += value;
        }
    }
    s.buyers = static_cast<int>(buyers.size());
    s.sellers = static_cast<int>(sellers.size());
    return s;
}

/// One calendar month of the bars under the price chart.
struct MonthActivity {
    QDate month; ///< the first of the month
    double buy_value = 0.0;
    double sell_value = 0.0;
    double unscored_buy_value = 0.0;
    int buys = 0;
    int sells = 0;
};

/// Every month from @p from to @p to, oldest first, including the empty ones:
/// a quiet stretch is part of the picture and must take up its width.
inline QVector<MonthActivity> monthly_activity(const QVector<InsiderTransaction>& tx, const QDate& from,
                                               const QDate& to) {
    QVector<MonthActivity> out;
    if (!from.isValid() || !to.isValid() || from > to)
        return out;
    const QDate first(from.year(), from.month(), 1);
    for (QDate m = first; m <= to; m = m.addMonths(1)) {
        MonthActivity a;
        a.month = m;
        out.push_back(a);
    }
    for (const auto& t : tx) {
        if (!is_decision(t) || !in_period(t, from, to))
            continue;
        const int i = (t.date.year() - first.year()) * 12 + (t.date.month() - first.month());
        if (i < 0 || i >= out.size())
            continue;
        const double value = t.value.value_or(0.0);
        if (!t.acquired) {
            out[i].sell_value += value;
            ++out[i].sells;
        } else if (t.scorable_buy()) {
            out[i].buy_value += value;
            ++out[i].buys;
        } else {
            out[i].unscored_buy_value += value;
        }
    }
    return out;
}

/// One person on the roster: what they did in the period and what they hold.
struct InsiderActivityRow {
    QString insider;
    QStringList roles;
    bool ten_percent_owner = false;
    int buys = 0;        ///< every open-market buy, plan or not — this row is one person's record
    int scored_buys = 0; ///< those of them the totals count (not a 10% owner's, not under a plan)
    int sells = 0;
    double buy_value = 0.0;
    double sell_value = 0.0;
    double net_shares = 0.0;
    QDate last_trade;
    /// Shares after their newest filed row in the common stock. One line of a
    /// filing: an insider who holds through a trust as well reports that on
    /// another line, so this is a floor on the holding, not the whole of it.
    std::optional<double> held;
    QDate held_as_of;
    /// net_shares against what they held before the period's first trade.
    std::optional<double> change;

    double net_value() const { return buy_value - sell_value; }
};

/// Everyone with an open-market trade in the period, largest by money moved.
/// The holding is read from the whole filing history given, not only the
/// period, so a person who traded once still shows what they hold now.
///
/// The routine/opportunistic label on InsiderProfile is deliberately not
/// carried here. It is read from every Form 4 the person has filed, at any
/// company and for any reason, so a director whose grant at another company
/// vests each September comes out "routine — September" beside an open-market
/// purchase made in April. True of the filings, false of the trade.
inline QVector<InsiderActivityRow> insider_roster(const QVector<InsiderTransaction>& tx, const QDate& from,
                                                  const QDate& to) {
    QVector<InsiderActivityRow> rows;
    QHash<QString, int> at;
    QHash<QString, QDate> first_trade;
    QHash<QString, double> held_before;
    for (const auto& t : tx) {
        if (!is_decision(t) || !in_period(t, from, to))
            continue;
        if (!at.contains(t.insider)) {
            at.insert(t.insider, static_cast<int>(rows.size()));
            InsiderActivityRow r;
            r.insider = t.insider;
            rows.push_back(r);
        }
        auto& r = rows[at.value(t.insider)];
        if (r.roles.isEmpty())
            r.roles = t.roles;
        r.ten_percent_owner = r.ten_percent_owner || t.ten_percent_owner;
        const double value = t.value.value_or(0.0);
        const double shares = t.shares.value_or(0.0);
        if (t.acquired) {
            ++r.buys;
            if (t.scorable_buy())
                ++r.scored_buys;
            r.buy_value += value;
            r.net_shares += shares;
        } else {
            ++r.sells;
            r.sell_value += value;
            r.net_shares -= shares;
        }
        r.last_trade = std::max(r.last_trade, t.date);
        // The holding before the period's earliest trade, for the change
        // column. Rows arrive in no promised order, so the earliest is kept.
        if (t.shares && t.shares_held_after) {
            const double before = t.acquired ? *t.shares_held_after - *t.shares : *t.shares_held_after + *t.shares;
            const auto seen = first_trade.constFind(t.insider);
            if (seen == first_trade.constEnd() || t.date < *seen) {
                first_trade.insert(t.insider, t.date);
                held_before.insert(t.insider, before);
            } else if (t.date == *seen) {
                // Several lots on one day: the day opened at the largest
                // "before" of a run of sales, the smallest of a run of buys.
                const double had = held_before.value(t.insider);
                held_before.insert(t.insider, t.acquired ? std::min(had, before) : std::max(had, before));
            }
        }
    }
    for (const auto& t : tx) {
        if (t.derivative || !t.date.isValid() || !t.shares_held_after)
            continue;
        const auto it = at.constFind(t.insider);
        if (it == at.constEnd())
            continue;
        auto& r = rows[*it];
        if (!r.held_as_of.isValid() || t.date > r.held_as_of) {
            r.held = t.shares_held_after;
            r.held_as_of = t.date;
        } else if (t.date == r.held_as_of && r.held) {
            // Several lots on one day: the day closed at the smallest figure
            // of a run of sales, the largest of a run of buys.
            r.held = t.acquired ? std::max(*r.held, *t.shares_held_after) : std::min(*r.held, *t.shares_held_after);
        }
    }
    for (auto& r : rows) {
        const auto before = held_before.constFind(r.insider);
        if (before != held_before.constEnd() && *before > 0.0)
            r.change = r.net_shares / *before;
    }
    std::sort(rows.begin(), rows.end(), [](const InsiderActivityRow& a, const InsiderActivityRow& b) {
        const double av = a.buy_value + a.sell_value, bv = b.buy_value + b.sell_value;
        return av != bv ? av > bv : a.insider < b.insider;
    });
    return rows;
}

} // namespace finterm::ownership
