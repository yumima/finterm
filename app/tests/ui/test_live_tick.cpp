// test_live_tick.cpp — the rules every live price passes through.
//
// apply_live_price: one number (the price) is stored, everything else derives
// from the quote's own previous close. Extended-hours and futures prints are
// taken as (price, price − change) pairs from ONE print, never mixed with a
// close from elsewhere.

#include <QTest>

#include "screens/dashboard/widgets/ExtendedHoursMath.h"
#include "services/markets/IndexFutures.h"
#include "services/markets/LivePrice.h"
#include "ui/tables/TickFlashDelegate.h"

#include <cmath>
#include <limits>

namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
struct Q {
    double price = kNaN, change = kNaN, change_pct = kNaN, high = kNaN, low = kNaN, volume = kNaN;
};
double parsed(const QString& s) {
    double v = kNaN;
    return finterm::ui::TickFlashDelegate::parse_number(s, &v) ? v : kNaN;
}
} // namespace

class TestLiveTick : public QObject {
    Q_OBJECT
  private slots:
    void change_derives_from_prev_close() {
        Q q{100, 2, 2.04, 101, 97, 1e6};
        finterm::services::apply_live_price(q, 98.0, 102.0, 2e6);
        QCOMPARE(q.price, 102.0);
        QCOMPARE(q.change, 4.0);
        QVERIFY(std::abs(q.change_pct - 4.0 / 98.0 * 100.0) < 1e-12);
        QCOMPARE(q.high, 102.0); // stretched
        QCOMPARE(q.low, 97.0);
        QCOMPARE(q.volume, 2e6);
    }
    void unknown_baseline_keeps_change() {
        Q q{100, 2, 2.0, 101, 97, 1e6};
        finterm::services::apply_live_price(q, kNaN, 103.0, kNaN);
        QCOMPARE(q.price, 103.0);
        QCOMPARE(q.change, 2.0);
        QCOMPARE(q.volume, 1e6); // no tick volume → kept
    }
    void missing_range_stays_missing() {
        Q q{100, 2, 2.0, 0, kNaN, 1e6};
        finterm::services::apply_live_price(q, 98.0, 103.0, kNaN);
        QCOMPARE(q.high, 0.0); // a tick is one print, not a day range
        QVERIFY(std::isnan(q.low));
    }
    // ── live prints on numbers measured against a close ──────────────────
    void tick_pairs_only_with_its_own_close() {
        using finterm::services::tick_pairs_with;
        // ESZ26.CME on the wire: 7641.5, change 26.25 (float32) → close 7615.25
        QVERIFY(tick_pairs_with(7615.25, 7641.5, double(26.25f)));
        // AAPL overnight print: 355.9 / +1.019989 (float32 noise) vs the 354.88 close
        QVERIFY(tick_pairs_with(354.88, double(355.9f), double(1.019989f)));
        // after the bell: a post print (vs TODAY's close) on a quote still
        // measured against YESTERDAY's
        QVERIFY(!tick_pairs_with(355.36, 355.9, 1.02));
        // ex-dividend reference: 27 cents apart is a different close
        QVERIFY(!tick_pairs_with(355.63, 355.9, 0.54));
        // nothing to pair with
        QVERIFY(!tick_pairs_with(354.88, 355.9, kNaN));
        QVERIFY(!tick_pairs_with(0, 355.9, 1.0));
    }
    void ext_side_by_session() {
        namespace ex = finterm::screens::widgets::exthours;
        QVERIFY(ex::side_of_market_hours(0) == ex::ExtSide::Pre);
        QVERIFY(ex::side_of_market_hours(2) == ex::ExtSide::Post);
        QVERIFY(ex::side_of_market_hours(4) == ex::ExtSide::Overnight); // 20:00-04:00 ET
        QVERIFY(!ex::side_of_market_hours(1)); // regular session: not an extended print
    }
    void ext_print_moves_only_forward() {
        namespace ex = finterm::screens::widgets::exthours;
        QHash<QString, ex::SymbolExt> all;
        QVERIFY(ex::apply_print(all, "X", 2, 101.0, 1.0, 1'000'000, 2000));
        // older print (a reconnect replay): ignored
        QVERIFY(!ex::apply_print(all, "X", 2, 99.0, -1.0, 999'000, 2000));
        QCOMPARE(all["X"].at(ex::ExtSide::Post)->price, 101.0);
        // same price: nothing to repaint
        QVERIFY(!ex::apply_print(all, "X", 2, 101.0, 1.0, 1'001'000, 2000));
        // newer print against this close
        QVERIFY(ex::apply_print(all, "X", 2, 98.0, -2.0, 1'002'000, 2000));
        QCOMPARE(all["X"].at(ex::ExtSide::Post)->pct(), -2.0);
        QCOMPARE(all["X"].at(ex::ExtSide::Post)->print_ts, qint64(1002));
        // change 0 (proto3 omits it) names no close: measured against the held one
        QVERIFY(ex::apply_print(all, "X", 2, 100.0, 0.0, 1'003'000, 2000));
        QCOMPARE(all["X"].at(ex::ExtSide::Post)->pct(), 0.0);
    }
    void ext_reading_from_one_print() {
        namespace ex = finterm::screens::widgets::exthours;
        // AAPL overnight: 355.90, Yahoo's change +1.02 against the 354.88 close
        QHash<QString, ex::SymbolExt> all;
        QVERIFY(ex::apply_print(all, "AAPL", 4, 355.9, 1.02, 1794538210000, 1794538300));
        const auto q = ex::latest(all["AAPL"]);
        QVERIFY(q && q->side == ex::ExtSide::Overnight);
        QVERIFY(std::abs(q->regular - 354.88) < 1e-9);
        QVERIFY(std::abs(q->pct - 1.02 / 354.88 * 100.0) < 1e-12);
        QVERIFY(!ex::apply_print(all, "MSFT", 1, 355.9, 1.02, 0, 0)); // regular session: not this column
        QVERIFY(!ex::apply_print(all, "MSFT", 2, 355.9, kNaN, 0, 0)); // no change: no pair
    }
    // Proto3 omits a zero, so a print with no change names no close: only the
    // close already held from the same CME session can measure it.
    void future_zero_change_borrows_only_its_sessions_close() {
        using finterm::services::future_print_close;
        constexpr qint64 kThu1500 = 1796932800; // Thu 2026-12-10 15:00 ET (CME day Dec 10)
        constexpr qint64 kThu1805 = 1796943900; // Thu 18:05 ET (CME day Dec 11)
        QCOMPARE(future_print_close(7641.5, 26.25, 0, 0, kThu1500), 7615.25);
        QCOMPARE(future_print_close(7641.5, 0.0, 7615.25, kThu1500 - 60, kThu1500), 7615.25);
        QVERIFY(std::isnan(future_print_close(7641.5, 0.0, 7615.25, kThu1500, kThu1805))); // a new session
        QVERIFY(std::isnan(future_print_close(7641.5, 0.0, 0, 0, kThu1500)));             // nothing held
        QVERIFY(std::isnan(future_print_close(7641.5, 0.0, 7615.25, kThu1500, 0)));       // undated print
        QVERIFY(std::isnan(future_print_close(7641.5, kNaN, 7615.25, kThu1500, kThu1500)));
        // ROOT=F alias: the held close lends only to the same contract.
        using finterm::services::alias_print_close;
        QCOMPARE(alias_print_close(2650.0, 0.0, "GCG27.CMX", "GCG27.CMX", 2640.0, kThu1500 - 60, kThu1500), 2640.0);
        QVERIFY(std::isnan(alias_print_close(2671.0, 0.0, "GCG27.CMX", "GCZ26.CMX", 2650.0, kThu1500 - 60, kThu1500)));
        QVERIFY(std::isnan(alias_print_close(2671.0, 0.0, "", "", 2650.0, kThu1500 - 60, kThu1500)));
        QCOMPARE(alias_print_close(2671.0, 1.0, "GCG27.CMX", "GCZ26.CMX", 2650.0, kThu1500 - 60, kThu1500), 2670.0);

        finterm::services::IndexFutureQuote q;
        q.contract = "ESZ26.CME";
        q.price = 7639.25;
        q.ref_price = 7615.25;
        q.change = 24.0;
        q.pct = 24.0 / 7615.25 * 100.0;
        q.ts = kThu1500;
        using finterm::services::apply_future_tick;
        // Same session, no change sent: measured against the held close, not 0.00%.
        QVERIFY(apply_future_tick(q, "ESZ26.CME", 7600.0, 0.0, (kThu1500 + 60) * 1000));
        QCOMPARE(q.ref_price, 7615.25);
        QVERIFY(std::abs(q.pct - (7600.0 / 7615.25 - 1.0) * 100.0) < 1e-12);
        // After the settle, a new session: no close to borrow.
        QVERIFY(!apply_future_tick(q, "ESZ26.CME", 7605.0, 0.0, kThu1805 * 1000));
        QCOMPARE(q.price, 7600.0);
    }
    void future_tick_needs_its_contract_and_close() {
        finterm::services::IndexFutureQuote q;
        q.index = "^GSPC";
        q.contract = "ESZ26.CME";
        q.price = 7639.25;
        q.ref_price = 7615.25;
        q.change = 24.0;
        q.pct = 24.0 / 7615.25 * 100.0;
        q.ts = 1794537600;
        using finterm::services::apply_future_tick;
        QVERIFY(!apply_future_tick(q, "ESH27.CME", 7650.0, 34.75, 1794537700000)); // another month
        QVERIFY(!apply_future_tick(q, "ESZ26.CME", 7650.0, 34.75, 1794537500000)); // older than shown
        QVERIFY(!apply_future_tick(q, "ESZ26.CME", 7650.0, kNaN, 1794537700000));  // no pair
        QVERIFY(apply_future_tick(q, "ESZ26.CME", 7641.5, 26.25, 1794537611000));
        QCOMPARE(q.price, 7641.5);
        QCOMPARE(q.change, 26.25);
        QCOMPARE(q.ref_price, 7615.25);
        QVERIFY(std::abs(q.pct - 26.25 / 7615.25 * 100.0) < 1e-12);
        QCOMPARE(q.ts, qint64(1794537611));
        // After the 18:00 ET reopen the print's close rolls with it: price and
        // close are taken as the print's pair, never mixed.
        QVERIFY(apply_future_tick(q, "ESZ26.CME", 7650.0, 9.5, 1794540000000));
        QCOMPARE(q.ref_price, 7640.5);
        // A pending row (quote refused) is filled by its first print.
        finterm::services::IndexFutureQuote p;
        p.index = "^GSPC";
        p.contract = "ESZ26.CME";
        QVERIFY(finterm::services::is_pending(p));
        QVERIFY(apply_future_tick(p, "ESZ26.CME", 7641.5, 26.25, 1794537611000));
        QVERIFY(!finterm::services::is_pending(p));
        QCOMPARE(p.session_date, QDate(2026, 11, 13)); // 21:00 ET Thu → the Fri 13 Nov session
    }
    // The flash's direction is the SIGNED number a cell shows ("▼ 1.25" = -1.25).
    void flash_reads_the_signed_number() {
        QCOMPARE(parsed(QString::fromUtf8("\xe2\x96\xbc 1.25")), -1.25);
        QCOMPARE(parsed(QString::fromUtf8("1.25 \xe2\x96\xbe")), 1.25); // trailing arrow: decoration
        QCOMPARE(parsed("+1.25%"), 1.25);
        QCOMPARE(parsed("-0.35"), -0.35);
        QCOMPARE(parsed("$1,234.50"), 1234.5);
        QCOMPARE(parsed("999.5K"), 999500.0);
        QVERIFY(std::isnan(parsed("--")));
    }
};

QTEST_MAIN(TestLiveTick)
#include "test_live_tick.moc"
