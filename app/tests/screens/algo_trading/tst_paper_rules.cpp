// tests/screens/algo_trading/tst_paper_rules.cpp — ALGO › PAPER: which close a paper trade runs to, and what
// the rules ask for at the next open.
#include "screens/algo_trading/PaperRules.h"

#include <QJsonArray>
#include <QTest>
#include <QTimeZone>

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
};

QTEST_GUILESS_MAIN(TstPaperRules)
#include "tst_paper_rules.moc"
