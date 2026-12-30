// tests/screens/algo_trading/tst_factor_words.cpp — ALGO › FACTORS: the $10,000 results in words. The stocks known
// at the start, today's whole list with the difference, SPY, and what is said when one of them is missing.
// And the list of stocks the page starts with, read from qlib_universes.json.
#include "screens/algo_trading/FactorWords.h"
#include "ui/formatting/FormatSettings.h"

#include <QFile>
#include <QSet>
#include <QTest>

namespace fmt = finterm::ui::formatting;
using finterm::screens::factor_choice_refusal;
using finterm::screens::factor_universe;
using finterm::screens::factor_words;
using finterm::screens::FactorWords;

namespace {

/// A reply of factor_research.py, as far as the sentences read it.
QJsonObject reply(double chosen, double whole, const QJsonValue& t, const QJsonValue& whole_t) {
    const QJsonArray symbols{"A", "B", "C"};
    const QJsonObject list{{"endValue", whole}};
    return QJsonObject{{"icT", t},
                       {"portfolio", QJsonObject{{"capital", 10000.0}, {"endValue", chosen}}},
                       {"choice", QJsonObject{{"eligible", 230}, {"listed", 240}, {"symbols", symbols}}},
                       {"wholeList", QJsonObject{{"names", 238}, {"icT", whole_t}, {"portfolio", list}}},
                       {"spy", QJsonObject{{"endValue", 25288.0}}}};
}

} // namespace

class TstFactorWords : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        auto& s = fmt::FormatSettings::instance();
        s.reset_to_defaults();
        s.set_values(fmt::FormatSettings::Values{});
        s.set_locale(QLocale(QLocale::English, QLocale::UnitedStates));
    }

    void whole_list_ended_higher() {
        const FactorWords w = factor_words(reply(47607, 235611, 0.94, 0.33));
        QCOMPARE(w.chosen, QString("10,000 became 47,607 in the 3 stocks most traded in the year before the start "
                                   "(230 of the 240 on the list traded all of that year)."));
        QCOMPARE(w.signal, QString("The ranking showed no reliable signal (t 0.94): this result may be chance."));
        QCOMPARE(w.whole, QString("Today's whole list of 238, flattered by hindsight: 235,611. That is 188,004 more "
                                  "(4.9 times as much), from the choice of stocks alone. Its ranking showed no "
                                  "reliable signal either (t 0.33)."));
        QCOMPARE(w.spy, QString("SPY bought and held over the same dates: 25,288."));
        QCOMPARE(w.missing, QString("Companies that failed or were taken over are missing from the list, so even the "
                                    "first result is flattered."));
    }

    void whole_list_ended_lower_or_equal() {
        QVERIFY(factor_words(reply(50716, 42213, 2.5, 2.5))
                    .whole.endsWith("42,213. That is 8,503 less, from the choice of stocks alone."));
        QVERIFY(factor_words(reply(50716, 50716.4, 2.5, 2.5)).whole.endsWith("The two are the same."));
    }

    void reliable_signal() {
        const FactorWords w = factor_words(reply(47607, 235611, 2.5, 1.0));
        QVERIFY(w.signal.isEmpty());
        QVERIFY(w.whole.endsWith("Its ranking showed no reliable signal (t 1.00)."));
        // A ranking that worked backwards is not chance either.
        QVERIFY(factor_words(reply(47607, 235611, -2.5, 1.0)).signal.isEmpty());
    }

    void missing_t() {
        const FactorWords w = factor_words(reply(47607, 235611, QJsonValue::Null, QJsonValue::Null));
        QCOMPARE(w.signal, QString::fromUtf8("The ranking showed no reliable signal (t —): this result may be chance."));
        QVERIFY(w.whole.endsWith(QString::fromUtf8("Its ranking showed no reliable signal either (t —).")));
    }

    void missing_whole_list_and_spy() {
        QJsonObject none = reply(47607, 235611, 0.94, 0.33);
        none["wholeList"] = QJsonValue::Null;
        none["spy"] = QJsonValue::Null;
        // The object is there, its end value is not.
        QJsonObject no_value = none;
        no_value["wholeList"] =
            QJsonObject{{"names", 238}, {"icT", 0.33}, {"portfolio", QJsonObject{{"endValue", QJsonValue::Null}}}};
        no_value["spy"] = QJsonObject{{"endValue", QJsonValue::Null}};
        for (const QJsonObject& r : {none, no_value}) {
            const FactorWords w = factor_words(r);
            QCOMPARE(w.whole, QString("Today's whole list: not measured, see the notes."));
            QCOMPARE(w.spy, QString("SPY: not loaded, see the notes."));
            QVERIFY(w.chosen.contains("47,607"));
        }
    }

    void no_portfolio() {
        QJsonObject r = reply(47607, 235611, 0.94, 0.33);
        r["portfolio"] = QJsonValue::Null;
        const FactorWords w = factor_words(r);
        QCOMPARE(w.chosen + w.whole + w.spy + w.signal + w.missing, QString());
    }

    void too_few_chosen_for_the_groups() {
        QCOMPARE(factor_choice_refusal(10, 6), QString("10 stocks are too few for 6 groups, which need at least 12: "
                                                       "raise STOCKS CHOSEN or lower GROUPS."));
        QVERIFY(!factor_choice_refusal(19, 10).isEmpty());
        QVERIFY(factor_choice_refusal(20, 10).isEmpty());
        QVERIFY(factor_choice_refusal(10, 5).isEmpty());
        QVERIFY(factor_choice_refusal(50, 5).isEmpty()); // the page's defaults
    }

    void universe_of_the_real_file() {
        QFile f(qEnvironmentVariable("FINTERM_UNIVERSES"));
        QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(f.fileName()));
        const QByteArray json = f.readAll();
        const QStringList symbols = factor_universe(json, "us_large");
        QVERIFY(symbols.size() > 200);
        QCOMPARE(symbols.first(), QString("AAPL"));
        QCOMPARE(QSet<QString>(symbols.begin(), symbols.end()).size(), symbols.size());
    }

    void universe_upper_case_once_in_order() {
        const QByteArray json = R"({"universes": {"mine": {"tickers": ["msft", "AAPL", "MSFT", "brk-b", "aapl"]}}})";
        QCOMPARE(factor_universe(json, "mine"), QStringList({"MSFT", "AAPL", "BRK-B"}));
    }

    void universe_missing() {
        const QByteArray json = R"({"universes": {"mine": {"tickers": ["MSFT"]}}})";
        QVERIFY(factor_universe(json, "us_large").isEmpty());
        QVERIFY(factor_universe(json.chopped(3), "mine").isEmpty());
        QVERIFY(factor_universe(QByteArray(), "mine").isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstFactorWords)
#include "tst_factor_words.moc"
