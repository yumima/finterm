// test_ownership_flags.cpp — the interpretive layer of Ownership.
//
// derive_header() and derive_flags() turn a register into figures and three
// findings, and a finding is much easier to believe than a number. The cases
// that matter most are the negative ones: a flag that fires when its input is
// missing is a fabricated claim about a real company, and a cluster that
// counts a 10% owner or a plan trade is the exact mistake the evidence says
// turns the one real insider signal into noise.

#include <QJsonArray>
#include <QTest>

#include "screens/ownership/InsiderActivity.h"
#include "screens/ownership/OwnershipFlags.h"

using namespace finterm::ownership;

namespace {

const QDate kToday(2026, 9, 6);

OwnershipSnapshot blank() {
    OwnershipSnapshot s;
    s.symbol = QStringLiteral("EXC");
    return s;
}

InsiderTransaction buy(const QString& who, const QDate& when, double value = 100'000.0) {
    InsiderTransaction t;
    t.insider = who;
    t.date = when;
    t.code = QStringLiteral("P");
    t.open_market = true;
    t.acquired = true;
    t.shares = 1000.0;
    t.price = value / 1000.0;
    t.value = value;
    return t;
}

InsiderTransaction sell(const QString& who, const QDate& when, double shares, double price, double held_after) {
    InsiderTransaction t;
    t.insider = who;
    t.date = when;
    t.code = QStringLiteral("S");
    t.open_market = true;
    t.acquired = false;
    t.shares = shares;
    t.price = price;
    t.value = shares * price;
    t.shares_held_after = held_after;
    return t;
}

bool has(const QVector<Flag>& flags, FlagKind k) {
    for (const auto& f : flags)
        if (f.kind == k) return true;
    return false;
}

/// A daily close series with one price per calendar day.
QJsonArray closes(const QDate& from, int days, double start, double step) {
    QJsonArray a;
    for (int i = 0; i < days; ++i)
        a.append(QJsonArray{from.addDays(i).toString(Qt::ISODate), start + step * i});
    return a;
}

} // namespace

class TestOwnershipFlags : public QObject {
    Q_OBJECT

private slots:
    // ── nothing from nothing ────────────────────────────────────────────────

    void an_empty_snapshot_produces_no_flags_and_no_figures() {
        const auto s = blank();
        QVERIFY(derive_flags(s, kToday).isEmpty());
        const auto h = derive_header(s, kToday);
        QVERIFY(!h.inst_pct_out);
        QVERIFY(!h.si_pct_float);
        QVERIFY(!h.sirio);
        QVERIFY(!h.top10_pct_out);
        QCOMPARE(h.insider_buys, 0);
    }

    void half_reported_inputs_never_produce_a_figure() {
        // Institutional shares without a share count, a short position
        // without a float — each is a ratio with one side missing.
        OwnershipSnapshot s = blank();
        s.holders_ok = true;
        s.summary.total_shares = 5e8;
        auto h = derive_header(s, kToday);
        QVERIFY2(!h.inst_pct_out, "institutional % needs the vendor's share count");

        OwnershipSnapshot t = blank();
        ShortReading r;
        r.settlement = QDate(2026, 8, 14);
        r.shares_short = 1e7;
        t.short_history.rows.push_back(r);
        h = derive_header(t, kToday);
        QVERIFY2(!h.si_pct_float, "% of float needs the float");
        QVERIFY2(!h.sirio, "SI ÷ 13F needs the 13F shares");
        QVERIFY(derive_flags(t, kToday).isEmpty());
    }

    // ── institutional ownership: computed, both denominators, sane vendor ───

    void institutional_percentages_use_both_denominators() {
        OwnershipSnapshot s = blank();
        s.holders_ok = true;
        s.summary.total_shares = 620.0;
        s.vendor.shares_outstanding = 1000.0;
        s.vendor.float_shares = 960.0;
        s.vendor.held_pct_institutions = 0.664;
        const auto h = derive_header(s, kToday);
        QVERIFY(h.inst_pct_out);
        QCOMPARE(*h.inst_pct_out, 0.62);
        QVERIFY(h.inst_pct_float);
        QVERIFY(std::abs(*h.inst_pct_float - 620.0 / 960.0) < 1e-9);
        QVERIFY(h.vendor_inst_pct);
    }

    void an_impossible_vendor_percentage_is_dropped() {
        // Yahoo's figure is institutions ÷ float in practice and exceeds 1.0
        // on a closely held name. Shown, it destroys trust in every other number.
        OwnershipSnapshot s = blank();
        s.market_ok = true;
        s.vendor.held_pct_institutions = 1.18;
        s.vendor.held_pct_insiders = 0.02;
        const auto h = derive_header(s, kToday);
        QVERIFY(!h.vendor_inst_pct);
        QVERIFY(h.insiders_pct);
    }

    // ── concentration: of the company, not of the value; a level rule ───────

    void concentration_flag_needs_the_share_count_and_fires_at_forty_percent() {
        OwnershipSnapshot s = blank();
        s.holders_ok = true;
        s.summary.holder_count = 300;
        s.summary.top10_share = 0.70;      // of institutional value
        s.summary.total_shares = 600.0;
        // No share count yet: 70% of value is not 70% of the company.
        QVERIFY(!derive_header(s, kToday).top10_pct_out);
        QVERIFY(!has(derive_flags(s, kToday), FlagKind::Concentrated));

        s.vendor.shares_outstanding = 1000.0;   // 0.70 * 0.60 = 42% of the company
        const auto h = derive_header(s, kToday);
        QVERIFY(h.top10_pct_out);
        QVERIFY(std::abs(*h.top10_pct_out - 0.42) < 1e-9);
        const auto flags = derive_flags(s, kToday);
        QVERIFY(has(flags, FlagKind::Concentrated));
        for (const auto& f : flags)
            if (f.kind == FlagKind::Concentrated) {
                QVERIFY(f.detail.contains(QStringLiteral("42%")));
                QVERIFY(f.basis.contains(QStringLiteral("40%")));
                QVERIFY(f.basis.contains(QStringLiteral("not a forecast")));
            }
    }

    void a_mega_cap_dominated_by_index_books_is_not_concentrated() {
        // Apple: the ten largest hold 51% of 13F value, institutions own 62%
        // of the company — 32% of shares out, below the line. The old screen
        // printed 93% for this name from a truncated list.
        OwnershipSnapshot s = blank();
        s.holders_ok = true;
        s.summary.holder_count = 6004;
        s.summary.top10_share = 0.513;
        s.summary.total_shares = 9.0e9;
        s.vendor.shares_outstanding = 14.59e9;
        QVERIFY(!has(derive_flags(s, kToday), FlagKind::Concentrated));
    }

    // ── the short side: levels from FINRA, decile from the ranking ──────────

    void short_constrained_needs_both_levels_or_the_top_decile() {
        OwnershipSnapshot s = blank();
        s.vendor.float_shares = 1e8;
        ShortReading r;
        r.settlement = QDate(2026, 8, 14);
        r.shares_short = 1.5e7;   // 15% of float
        r.days_to_cover = 3.0;    // but liquid
        s.short_history.rows.push_back(r);
        QVERIFY2(!has(derive_flags(s, kToday), FlagKind::ShortConstrained),
                 "15% short with 3 days to cover is heavily shorted, not constrained");

        s.short_history.rows[0].days_to_cover = 6.0;
        auto flags = derive_flags(s, kToday);
        QVERIFY(has(flags, FlagKind::ShortConstrained));
        for (const auto& f : flags)
            if (f.kind == FlagKind::ShortConstrained)
                QCOMPARE(f.as_of, QDate(2026, 8, 14));

        // Alternatively: the ranking places SI ÷ 13F shares in the top decile.
        OwnershipSnapshot t = blank();
        t.holders_ok = true;
        t.summary.total_shares = 1e7;
        ShortReading r2;
        r2.settlement = QDate(2026, 8, 14);
        r2.shares_short = 4e6;
        t.short_history.rows.push_back(r2);
        t.sirio_percentile = 0.95;
        t.sirio_universe = 2800;
        QVERIFY(has(derive_flags(t, kToday), FlagKind::ShortConstrained));
        t.sirio_percentile = 0.80;
        QVERIFY(!has(derive_flags(t, kToday), FlagKind::ShortConstrained));
    }

    void the_newest_finra_reading_is_the_one_used() {
        OwnershipSnapshot s = blank();
        s.vendor.float_shares = 1e8;
        ShortReading newest, older;
        newest.settlement = QDate(2026, 8, 14);
        newest.shares_short = 2e6;
        newest.days_to_cover = 1.2;
        older.settlement = QDate(2026, 7, 31);
        older.shares_short = 3e7;
        older.days_to_cover = 12.0;
        s.short_history.rows = {newest, older};   // newest first, as the service stores it
        const auto h = derive_header(s, kToday);
        QCOMPARE(h.si_settlement, QDate(2026, 8, 14));
        QVERIFY(std::abs(*h.days_to_cover - 1.2) < 1e-9);
        QVERIFY(!has(derive_flags(s, kToday), FlagKind::ShortConstrained));
    }

    void vendor_short_figures_are_a_fallback_only() {
        OwnershipSnapshot s = blank();
        s.market_ok = true;
        s.vendor.short_pct_float = 0.12;
        s.vendor.short_ratio = 7.0;
        s.vendor.short_as_of = QDate(2026, 8, 14);
        auto h = derive_header(s, kToday);
        QVERIFY(h.si_pct_float);
        QCOMPARE(h.si_settlement, QDate(2026, 8, 14));
        QVERIFY(has(derive_flags(s, kToday), FlagKind::ShortConstrained));

        // The moment FINRA has a row, the vendor figure is not consulted.
        ShortReading r;
        r.settlement = QDate(2026, 8, 28);
        r.shares_short = 1e6;
        r.days_to_cover = 1.0;
        s.vendor.float_shares = 1e8;
        s.short_history.rows.push_back(r);
        h = derive_header(s, kToday);
        QCOMPARE(h.si_settlement, QDate(2026, 8, 28));
        QVERIFY(std::abs(*h.si_pct_float - 0.01) < 1e-9);
    }

    // ── insiders: clusters, and the two exclusions ──────────────────────────

    void two_distinct_buyers_inside_a_month_are_a_cluster() {
        OwnershipSnapshot s = blank();
        s.edgar_ok = true;
        s.transactions = {buy(QStringLiteral("A"), QDate(2026, 8, 3)),
                          buy(QStringLiteral("B"), QDate(2026, 8, 20))};
        const auto clusters = find_cluster_buys(s.transactions);
        QCOMPARE(clusters.size(), 1);
        QCOMPARE(clusters[0].insiders.size(), 2);
        QCOMPARE(clusters[0].start, QDate(2026, 8, 3));
        QCOMPARE(clusters[0].end, QDate(2026, 8, 20));
        QCOMPARE(clusters[0].total_value, 200'000.0);
        const auto flags = derive_flags(s, kToday);
        QVERIFY(has(flags, FlagKind::InsiderClusterBuy));
        QCOMPARE(flags.first().as_of, QDate(2026, 8, 20));
    }

    void the_same_person_buying_twice_is_not_a_cluster() {
        QVector<InsiderTransaction> tx = {buy(QStringLiteral("A"), QDate(2026, 8, 3)),
                                          buy(QStringLiteral("A"), QDate(2026, 8, 10))};
        QVERIFY(find_cluster_buys(tx).isEmpty());
    }

    void buys_more_than_a_month_apart_are_not_a_cluster() {
        QVector<InsiderTransaction> tx = {buy(QStringLiteral("A"), QDate(2026, 6, 1)),
                                          buy(QStringLiteral("B"), QDate(2026, 7, 15))};
        QVERIFY(find_cluster_buys(tx).isEmpty());
        // …but a chain of buys each within the window is one cluster.
        tx.push_back(buy(QStringLiteral("C"), QDate(2026, 6, 25)));
        const auto c = find_cluster_buys(tx);
        QCOMPARE(c.size(), 1);
        QCOMPARE(c[0].insiders.size(), 3);
    }

    void ten_percent_owners_and_plan_trades_never_count_toward_a_cluster() {
        auto owner = buy(QStringLiteral("HoldCo"), QDate(2026, 8, 5));
        owner.ten_percent_owner = true;
        auto plan = buy(QStringLiteral("CFO"), QDate(2026, 8, 6));
        plan.plan_10b5_1 = true;
        QVector<InsiderTransaction> tx = {owner, plan, buy(QStringLiteral("Director"), QDate(2026, 8, 7))};
        QVERIFY2(find_cluster_buys(tx).isEmpty(),
                 "one real buyer plus a 10% owner plus a plan trade is not two insiders");
        // The pre-2023 filing with no checkbox at all is unknown, and unknown
        // is not excluded — otherwise every historical cluster disappears.
        auto old = buy(QStringLiteral("Chair"), QDate(2026, 8, 8));
        old.plan_10b5_1 = std::nullopt;
        tx.push_back(old);
        QCOMPARE(find_cluster_buys(tx).size(), 1);
    }

    void sells_grants_and_derivatives_are_never_buys() {
        auto sell = buy(QStringLiteral("A"), QDate(2026, 8, 3));
        sell.acquired = false;
        auto grant = buy(QStringLiteral("B"), QDate(2026, 8, 4));
        grant.open_market = false;
        grant.code = QStringLiteral("A");
        auto option = buy(QStringLiteral("C"), QDate(2026, 8, 5));
        option.derivative = true;
        QVector<InsiderTransaction> tx = {sell, grant, option};
        QVERIFY(find_cluster_buys(tx).isEmpty());
        OwnershipSnapshot s = blank();
        s.edgar_ok = true;
        s.transactions = tx;
        const auto h = derive_header(s, kToday);
        QCOMPARE(h.insider_buys, 0);
        QCOMPARE(h.insider_sells, 1);
    }

    void header_counts_only_the_six_month_window_and_scorable_buys() {
        OwnershipSnapshot s = blank();
        s.edgar_ok = true;
        auto stale = buy(QStringLiteral("A"), kToday.addMonths(-8));
        auto fresh = buy(QStringLiteral("B"), kToday.addMonths(-1), 50'000.0);
        auto owner = buy(QStringLiteral("HoldCo"), kToday.addDays(-3), 9'000'000.0);
        owner.ten_percent_owner = true;
        s.transactions = {stale, fresh, owner};
        const auto h = derive_header(s, kToday);
        QCOMPARE(h.insider_buys, 1);
        QCOMPARE(h.insider_buy_value, 50'000.0);
    }

    // ── activists ───────────────────────────────────────────────────────────

    void activist_filings_are_counted_and_dated_passive_ones_are_not() {
        OwnershipSnapshot s = blank();
        BeneficialStake d, g;
        d.form = QStringLiteral("SC 13D");
        d.activist = true;
        d.filed_date = QDate(2026, 5, 2);
        g.form = QStringLiteral("SC 13G");
        g.filed_date = QDate(2026, 7, 9);
        s.stakes = {d, g};
        const auto h = derive_header(s, kToday);
        QCOMPARE(h.activist_filings, 1);
        QCOMPARE(h.latest_activist, QDate(2026, 5, 2));
    }

    // ── forward returns: after the fact, never before ───────────────────────

    void forward_returns_are_absent_until_the_window_has_elapsed() {
        const QDate trade(2026, 8, 20);
        const auto series = closes(QDate(2026, 8, 1), 60, 100.0, 1.0);   // +1/day
        // Today is 17 days after the trade: a week has elapsed, a month has not.
        const auto r = forward_returns(series, trade, kToday);
        QVERIFY(r.r1w);
        QVERIFY(std::abs(*r.r1w - 7.0 / 119.0) < 1e-9);   // 126/119 - 1
        QVERIFY2(!r.r1m, "the one-month window ends after today");
        QVERIFY(!r.r3m);
    }

    void forward_returns_use_the_last_close_on_or_before_each_mark() {
        const QDate trade(2026, 8, 22);   // a Saturday: no close that day
        QJsonArray series;
        series.append(QJsonArray{QStringLiteral("2026-08-21"), 50.0});
        series.append(QJsonArray{QStringLiteral("2026-08-28"), 55.0});
        series.append(QJsonArray{QStringLiteral("2026-09-01"), 60.0});
        const auto r = forward_returns(series, trade, kToday);
        QVERIFY(r.r1w);
        QVERIFY(std::abs(*r.r1w - 0.10) < 1e-9);   // 55 (28 Aug, on-or-before 29 Aug) over 50
    }

    void forward_returns_need_a_base_close() {
        const auto r = forward_returns(closes(QDate(2026, 9, 1), 5, 10.0, 0.0), QDate(2026, 8, 1), kToday);
        QVERIFY(!r.r1w);
        QVERIFY(!r.r1m);
    }
    // ── the insider panel's arithmetic ──────────────────────────────────────
    void the_period_summary_counts_decisions_and_nothing_else() {
        const QDate from(2026, 3, 6);
        QVector<InsiderTransaction> tx;
        tx << buy(QStringLiteral("Ada"), QDate(2026, 8, 1), 200'000.0);
        tx << buy(QStringLiteral("Ada"), QDate(2026, 8, 3), 100'000.0);
        tx << buy(QStringLiteral("Ben"), QDate(2026, 7, 1), 50'000.0);
        tx << buy(QStringLiteral("Old"), QDate(2025, 1, 1), 9'000'000.0); // before the period
        auto fund = buy(QStringLiteral("Fund"), QDate(2026, 8, 2), 5'000'000.0);
        fund.ten_percent_owner = true;
        tx << fund;
        auto grant = buy(QStringLiteral("Cy"), QDate(2026, 8, 2), 700'000.0);
        grant.code = QStringLiteral("A");
        grant.open_market = false;
        tx << grant;
        auto planned = sell(QStringLiteral("Cy"), QDate(2026, 6, 1), 1000.0, 300.0, 9000.0);
        planned.plan_10b5_1 = true;
        tx << planned;
        tx << sell(QStringLiteral("Dee"), QDate(2026, 6, 2), 1000.0, 100.0, 0.0);

        const auto a = summarize_activity(tx, from, kToday);
        QCOMPARE(a.buys, 3);
        QCOMPARE(a.buyers, 2);
        QCOMPARE(a.buy_value, 350'000.0);
        QCOMPARE(a.last_buy, QDate(2026, 8, 3));
        QCOMPARE(a.unscored_buys, 1); // the 10% owner: shown, never in the total
        QCOMPARE(a.unscored_buy_value, 5'000'000.0);
        QCOMPARE(a.sells, 2);
        QCOMPARE(a.sellers, 2);
        QCOMPARE(a.sell_value, 400'000.0);
        QCOMPARE(a.net_value(), -50'000.0);
        QCOMPARE(*a.plan_sell_share(), 0.75);
        QCOMPARE(*a.avg_sell_price(), 200.0);
        QVERIFY(a.largest_buy && a.largest_buy->insider == QStringLiteral("Ada"));
        QCOMPARE(*a.largest_buy->value, 200'000.0);
        QVERIFY(a.largest_sell && a.largest_sell->insider == QStringLiteral("Cy"));
    }

    void a_quiet_period_has_no_averages_and_no_plan_share() {
        const auto a = summarize_activity({}, kToday.addMonths(-6), kToday);
        QVERIFY(!a.any());
        QVERIFY(!a.avg_buy_price());
        QVERIFY(!a.avg_sell_price());
        QVERIFY(!a.plan_sell_share());
        QVERIFY(!a.largest_buy && !a.largest_sell);
    }

    void a_trade_with_no_price_is_counted_but_never_averaged() {
        auto t = buy(QStringLiteral("Ada"), QDate(2026, 8, 1));
        t.price.reset();
        t.value.reset();
        const auto a = summarize_activity({t}, kToday.addMonths(-6), kToday);
        QCOMPARE(a.buys, 1);
        QCOMPARE(a.buy_value, 0.0);
        QVERIFY(!a.avg_buy_price()); // not 0 ÷ 1000 shares
    }

    void the_trade_is_measured_against_the_holding_it_came_out_of() {
        // Sold 1,000 and holds 9,000 after: a tenth of 10,000.
        QCOMPARE(*holding_change(sell(QStringLiteral("Cy"), kToday, 1000.0, 10.0, 9000.0)), -0.1);
        auto b = buy(QStringLiteral("Ada"), kToday);
        b.shares_held_after = 5000.0; // bought 1,000 on top of 4,000
        QCOMPARE(*holding_change(b), 0.25);
        b.shares_held_after = 1000.0; // a first purchase has no percentage
        QVERIFY(!holding_change(b));
        b.shares_held_after.reset();
        QVERIFY(!holding_change(b));
    }

    void every_month_of_the_period_gets_a_bar_including_the_empty_ones() {
        QVector<InsiderTransaction> tx;
        tx << buy(QStringLiteral("Ada"), QDate(2026, 6, 30), 100'000.0);
        tx << sell(QStringLiteral("Cy"), QDate(2026, 8, 1), 100.0, 50.0, 900.0);
        auto fund = buy(QStringLiteral("Fund"), QDate(2026, 8, 20), 1'000'000.0);
        fund.ten_percent_owner = true;
        tx << fund;
        const auto m = monthly_activity(tx, QDate(2026, 6, 6), kToday);
        QCOMPARE(m.size(), 4); // Jun, Jul, Aug, Sep
        QCOMPARE(m[0].month, QDate(2026, 6, 1));
        QCOMPARE(m[0].buy_value, 100'000.0);
        QCOMPARE(m[1].buys + m[1].sells, 0);
        QCOMPARE(m[2].sell_value, 5000.0);
        QCOMPARE(m[2].buy_value, 0.0);
        QCOMPARE(m[2].unscored_buy_value, 1'000'000.0);
        QVERIFY(monthly_activity(tx, kToday, kToday.addDays(-1)).isEmpty());
    }

    void the_roster_is_one_row_a_person_with_what_they_hold_now() {
        QVector<InsiderTransaction> tx;
        // Cy sold twice in the period, in lots filed newest first.
        tx << sell(QStringLiteral("Cy"), QDate(2026, 8, 1), 2000.0, 10.0, 6000.0);
        tx << sell(QStringLiteral("Cy"), QDate(2026, 7, 1), 1000.0, 10.0, 9000.0);
        tx << sell(QStringLiteral("Cy"), QDate(2026, 7, 1), 1000.0, 10.0, 8000.0);
        // A grant after the last sale is not a decision but does change the holding.
        auto grant = buy(QStringLiteral("Cy"), QDate(2026, 8, 20));
        grant.code = QStringLiteral("A");
        grant.open_market = false;
        grant.shares_held_after = 6500.0;
        tx << grant;
        auto b = buy(QStringLiteral("Ada"), QDate(2026, 8, 5), 500'000.0);
        b.shares_held_after = 3000.0;
        tx << b;

        const auto rows = insider_roster(tx, kToday.addMonths(-6), kToday);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[0].insider, QStringLiteral("Ada")); // most money moved first
        QCOMPARE(rows[0].buys, 1);
        QCOMPARE(*rows[0].held, 3000.0);
        QCOMPARE(*rows[0].change, 0.5); // 1,000 on top of 2,000
        const auto& cy = rows[1];
        QCOMPARE(cy.sells, 3);
        QCOMPARE(cy.sell_value, 40'000.0);
        QCOMPARE(cy.net_shares, -4000.0);
        QCOMPARE(*cy.change, -0.4); // of the 10,000 held before the first lot
        QCOMPARE(*cy.held, 6500.0); // the grant's line is the newest
        QCOMPARE(cy.held_as_of, QDate(2026, 8, 20));
    }

    void a_price_in_another_unit_than_the_quote_is_counted() {
        // Alibaba: ordinary shares at $14 and ADSs at $95 against a $90 quote.
        QVector<DailyClose> px;
        for (int i = 0; i < 30; ++i)
            px.push_back({QDate(2026, 8, 1).addDays(i), 90.0});
        QVector<InsiderTransaction> tx;
        tx << sell(QStringLiteral("Ads"), QDate(2026, 8, 10), 100.0, 95.0, 900.0);
        tx << sell(QStringLiteral("Ord"), QDate(2026, 8, 11), 800.0, 14.0, 9000.0);
        tx << sell(QStringLiteral("Ord"), QDate(2026, 8, 15), 800.0, 200.0, 9000.0); // or pre-split
        QCOMPARE(trades_priced_off_quote(tx, px, QDate(2026, 8, 1), kToday), 2);
        // A weekend trade is measured against Friday, not skipped.
        QCOMPARE(*close_on_or_before(px, QDate(2026, 9, 5)), 90.0);
        // Before the price history starts there is nothing to compare with,
        // and nothing is claimed.
        tx << sell(QStringLiteral("Early"), QDate(2026, 7, 1), 800.0, 14.0, 9000.0);
        QCOMPARE(trades_priced_off_quote(tx, px, QDate(2026, 6, 1), kToday), 2);
        QCOMPARE(trades_priced_off_quote(tx, {}, QDate(2026, 6, 1), kToday), 0);
    }

    void someone_with_only_grants_is_not_on_the_roster() {
        auto grant = buy(QStringLiteral("Cy"), QDate(2026, 8, 20));
        grant.code = QStringLiteral("A");
        grant.open_market = false;
        QVERIFY(insider_roster({grant}, kToday.addMonths(-6), kToday).isEmpty());
    }
};

QTEST_APPLESS_MAIN(TestOwnershipFlags)
#include "test_ownership_flags.moc"
