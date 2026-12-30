// tests/screens/algo_trading/tst_paper_rules.cpp — ALGO › PAPER: which close a paper trade runs to, what the
// rules ask for at the next open, and what is said when a price bar or a fill is missing.
#include "screens/algo_trading/PaperRules.h"

#include <QJsonArray>
#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace finterm::screens;

namespace {
QDateTime ny(int y, int m, int d, int h, int min) {
    return QDateTime(QDate(y, m, d), QTime(h, min), QTimeZone("America/New_York"));
}
QJsonObject block(QJsonArray entry, QJsonArray exit, QJsonArray position) {
    return {{"entry", entry}, {"exit", exit}, {"position", position}};
}
} // namespace

class TstPaperRules : public QObject {
    Q_OBJECT
  private slots:
    void last_closed_session() {
        // Thursday 2026-12-17, Friday 12-18, Saturday 12-19, Monday 12-21
        QCOMPARE(paper_last_closed_session(ny(2026, 12, 18, 15, 59)), QDate(2026, 12, 17)); // Friday, open
        QCOMPARE(paper_last_closed_session(ny(2026, 12, 18, 16, 9)), QDate(2026, 12, 17));  // closing auction
        QCOMPARE(paper_last_closed_session(ny(2026, 12, 18, 16, 10)), QDate(2026, 12, 18)); // final
        QCOMPARE(paper_last_closed_session(ny(2026, 12, 19, 12, 0)), QDate(2026, 12, 18));  // Saturday
        QCOMPARE(paper_last_closed_session(ny(2026, 12, 21, 9, 0)), QDate(2026, 12, 18));   // Monday morning
        // New York's clock, not the machine's: 2026-12-18 22:00 UTC is 17:00 in New York (final);
        // 2026-12-19 01:00 in Sydney's evening of the 19th is still the 18th in New York.
        QCOMPARE(paper_last_closed_session(QDateTime(QDate(2026, 12, 18), QTime(22, 0), QTimeZone::UTC)),
                 QDate(2026, 12, 18));
        QCOMPARE(paper_last_closed_session(QDateTime(QDate(2026, 12, 19), QTime(7, 0), QTimeZone("Australia/Sydney"))),
                 QDate(2026, 12, 17)); // = 2026-12-18 15:00 New York: Friday's bar is not final yet
        // Summer time: 2026-07-10 20:15 UTC = 16:15 New York (EDT)
        QCOMPARE(paper_last_closed_session(QDateTime(QDate(2026, 7, 10), QTime(20, 15), QTimeZone::UTC)),
                 QDate(2026, 7, 10));
    }

    void rehearsal_range() {
        const auto check = [](const QDateTime& now, QDate start, QDate end) {
            const PaperRehearsal r = paper_rehearsal(now);
            QCOMPARE(r.end, end);
            QCOMPARE(r.start, start);
        };
        check(ny(2026, 12, 18, 16, 10), QDate(2025, 12, 18), QDate(2026, 12, 18)); // Friday, final
        check(ny(2026, 12, 18, 15, 59), QDate(2025, 12, 17), QDate(2026, 12, 17)); // Friday, open
        check(ny(2026, 8, 28, 17, 0), QDate(2025, 8, 28), QDate(2026, 8, 28));
        check(ny(2026, 3, 2, 17, 0), QDate(2025, 3, 3), QDate(2026, 3, 2)); // 2025-03-02 is a Sunday: the Monday
    }

    void next_action() {
        QCOMPARE(paper_next_action(block({0, 1}, {0, 0}, {0.0, 0.0})), PaperNext::Buy);
        QCOMPARE(paper_next_action(block({0, 1}, {0, 1}, {0.0, 0.0})), PaperNext::Wait); // flat and exiting: no entry
        QCOMPARE(paper_next_action(block({0, 0}, {0, 0}, {0.0, 0.0})), PaperNext::Wait);
        QCOMPARE(paper_next_action(block({1, 0}, {0, 0}, {0.0, 12.5})), PaperNext::Hold);
        QCOMPARE(paper_next_action(block({1, 1}, {0, 0}, {0.0, 12.5})), PaperNext::Hold); // already in
        QCOMPARE(paper_next_action(block({1, 0}, {0, 1}, {0.0, 12.5})), PaperNext::Sell);
        QCOMPARE(paper_next_action(block({}, {}, {})), PaperNext::Unknown);
        QCOMPARE(paper_next_action(block({1}, {0}, {QJsonValue()})), PaperNext::Unknown); // a null position
    }

    void account() {
        QCOMPARE(kPaperStartCapital, 10000.0);
        QJsonObject replay{{"equity", QJsonArray{10000, 10100, 10250.5}},
                           {"cash", QJsonArray{10000, 50, 50}},
                           {"position", QJsonArray{0, 20, 20}}};
        const PaperAccount a = paper_account(replay, 10000);
        QCOMPARE(a.start, 10000.0);
        QCOMPARE(a.value, 10250.5);
        QCOMPARE(a.cash, 50.0);
        QCOMPARE(a.shares, 20.0);
        QCOMPARE(a.profit, 250.5);

        replay["equity"] = QJsonArray{10000, 10100, QJsonValue()}; // a null last entry: the one before it
        QCOMPARE(paper_account(replay, 10000).value, 10100.0);
        QCOMPARE(paper_account(replay, 10000).profit, 100.0);

        const PaperAccount none = paper_account({}, 10000); // not known is not 0
        QCOMPARE(none.start, 10000.0);
        QVERIFY(std::isnan(none.value));
        QVERIFY(std::isnan(none.cash));
        QVERIFY(std::isnan(none.shares));
        QVERIFY(std::isnan(none.profit));
    }

    void feed_one_session_late() {
        const QDate expected(2026, 12, 29); // the clock's last close, a Tuesday; the feed ends on Monday
        const QDate monday(2026, 12, 28);
        const QJsonObject late{{"dates", QJsonArray{"2026-12-24", "2026-12-28"}}};
        QCOMPARE(paper_last_bar(late), monday);
        QCOMPARE(paper_last_bar({{"dates", QJsonArray{"2026-12-28 09:30"}}}), monday);
        QVERIFY(!paper_last_bar({}).isValid());

        QCOMPARE(paper_stage(late, expected), PaperStage::Waiting);
        QCOMPARE(paper_stage(late, monday), PaperStage::FirstDay);
        QCOMPARE(paper_stage(late, QDate(2026, 12, 26)), PaperStage::FirstDay); // a Saturday
        QCOMPARE(paper_stage(late, QDate(2026, 12, 24)), PaperStage::Running);
        QCOMPARE(paper_stage({}, monday), PaperStage::Waiting);

        QCOMPARE(paper_status({{"SPY", paper_last_bar(late)}}, expected),
                 QStringLiteral("To the close of 2026-12-28, the last price bar received. The close of 2026-12-29 is not "
                                "available yet for SPY (late, or the market was closed)."));
        QCOMPARE(paper_status({{"SPY", expected}}, expected),
                 QStringLiteral("To the close of 2026-12-29, the last price bar received."));
        QCOMPARE(paper_status({{"SPY", expected}, {"KO", monday}}, expected),
                 QStringLiteral("Last price bars received: KO 2026-12-28, SPY 2026-12-29. The close of 2026-12-29 is not "
                                "available yet for KO (late, or the market was closed)."));
        QCOMPARE(paper_status({{"SPY", monday}, {"KO", monday}}, expected),
                 QStringLiteral("To the close of 2026-12-28, the last price bar received. The close of 2026-12-29 is not "
                                "available yet for KO, SPY (late, or the market was closed)."));
        QCOMPARE(paper_status({}, expected), QStringLiteral("No price bar received yet."));
    }

    void too_few_bars() {
        const QDate started(2026, 12, 9);
        const PaperRefusal none = paper_refusal({{"error", "No bars from 2026-12-15 on."}, {"errorCode", "DATA"}});
        QCOMPARE(none.bars, 0);
        QVERIFY(none.too_few());
        QVERIFY(none.none_since(started));
        const PaperRefusal ended = paper_refusal(
            {{"error", "Market data could not be loaded for KO (KO: KO has no bars between 2026-12-15 and 2026-12-29: "
                       "its history ends 2026-12-01.). Refusing to run on synthetic prices"}});
        QCOMPARE(ended.bars, 0);

        const auto one = [](const QString& day) {
            const QString text = QStringLiteral("The period has 1 bar(s) (%1): a backtest needs at least 2.").arg(day);
            return paper_refusal(QJsonObject{{"error", text}, {"periodBars", 1}});
        };
        const PaperRefusal first_day = one(QStringLiteral("2026-12-09"));
        QCOMPARE(first_day.bar, started);
        QVERIFY(first_day.too_few());
        QVERIFY(!first_day.none_since(started)); // a decision to show, not a wait
        QVERIFY(one(QStringLiteral("2026-12-08")).none_since(started));

        const PaperRefusal undated = paper_refusal(
            {{"error", "Market data could not be loaded for KO (KO: fewer than 2 bars in the period). Refusing to run"}});
        QVERIFY(undated.too_few());
        QVERIFY(!undated.none_since(started));

        const PaperRefusal other = paper_refusal({{"error", "Could not reach Yahoo Finance for KO."}});
        QVERIFY(!other.too_few()); // not known is not "no bar"
        QVERIFY(!other.none_since(started));

        // a symbol that gave no bar is named, beside one that is on time and alone
        const QDate expected(2026, 12, 29);
        QCOMPARE(paper_status({{"SPY", expected}, {"KO", QDate()}}, expected),
                 QStringLiteral("To the close of 2026-12-29, the last price bar received. The close of 2026-12-29 is not "
                                "available yet for KO (late, or the market was closed)."));
        QCOMPARE(paper_status({{"KO", QDate()}}, expected),
                 QStringLiteral("No recent price bar received. The close of 2026-12-29 is not available yet for KO "
                                "(late, or the market was closed)."));
    }

    void only_bar() {
        // A symbol with one bar in all: a run of the clock's last session alone tells the day of that bar.
        const QDate asked(2026, 12, 28);
        const auto refused = [](const QString& why) {
            const QString text = QStringLiteral("Market data could not be loaded for NEW (NEW: %1). Refusing to run").arg(why);
            return QJsonObject{{"error", text}, {"errorCode", "DATA"}};
        };
        QCOMPARE(paper_only_bar(refused("fewer than 2 bars in the period"), asked), asked);
        QCOMPARE(paper_only_bar(refused("NEW has no bars between 2026-12-28 and 2026-12-28: its history ends 2026-12-24."),
                                asked),
                 QDate(2026, 12, 24));
        QCOMPARE(paper_only_bar(refused("NEW has no bars between 2026-12-28 and 2026-12-28: its history on Yahoo ends "
                                        "2026-12-24 (delisted or renamed?)."),
                                asked),
                 QDate(2026, 12, 24));
        QVERIFY(!paper_only_bar(refused("NEW has no 1d bars between 2026-12-28 and 2026-12-28."), asked).isValid());

        // The same error code, but nothing is known of the bars: no day, and not "too few".
        for (const char* why : {"Could not reach Yahoo Finance for NEW (timeout). Check the connection.",
                                "Yahoo Finance is rate-limiting requests for NEW; try again in a minute.",
                                "Yahoo Finance has no symbol NEW. Check the ticker and its exchange suffix."}) {
            QVERIFY(!paper_only_bar(refused(why), asked).isValid());
            QVERIFY(!paper_refusal(refused(why)).too_few());
        }
    }

    void no_fills() {
        QCOMPARE(paper_no_fills({{"fills", QJsonArray{}}, {"entry", QJsonArray{0, 0}}}),
                 QStringLiteral("The buy rules never triggered in this period, so nothing was bought. Try another "
                                "strategy or symbol."));
        QCOMPARE(paper_no_fills({{"fills", QJsonArray{}}, {"entry", QJsonArray{0, 1}}}),
                 QStringLiteral("The buy rules were met, but no order was filled in this period. Try another strategy or "
                                "symbol."));
        const QJsonObject fill{{"side", "buy"}, {"bar", 1}};
        QCOMPARE(paper_no_fills({{"fills", QJsonArray{fill}}, {"entry", QJsonArray{1, 0}}}), QString());
        QCOMPARE(paper_no_fills({{"entry", QJsonArray{0, 0}}}), QString()); // not said: no claim
    }
};

QTEST_GUILESS_MAIN(TstPaperRules)
#include "tst_paper_rules.moc"
