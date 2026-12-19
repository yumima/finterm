// tests/quantlib/test_quantlib_client.cpp
//
// The QUANTLIB screen is built from what scripts/ql_local/cli.py says (the
// catalogue) and shows what it answers (values / table / chart / notes). This
// runs the real QuantLibClient against the real script in the app's venv, so
// the two sides cannot drift: the catalogue carries what the form builder
// reads, a run answers with "values", a bad input comes back as an input error
// naming the field (not a crash or "no answer"), and parse() keeps the
// engine's one-sentence reason.
//
// The runner finds the scripts the build copied beside finterm (its POST_BUILD
// step, run when finterm relinks), not app/scripts: rebuild finterm first.

#include "core/logging/Logger.h"
#include "services/quantlib/QuantLibClient.h"
#include "storage/secure/SecureStorage.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace finterm {
SecureStorage& SecureStorage::instance() {
    static SecureStorage s;
    return s;
}
Result<QString> SecureStorage::retrieve(const QString&) {
    return Result<QString>::err("not stored (test)");
}
} // namespace finterm

using finterm::services::QuantLibClient;
using finterm::services::QuantLibReply;

class TestQuantLibClient : public QObject {
    Q_OBJECT
    QTemporaryDir data_;

    QuantLibReply wait_call(const QString& endpoint, const QJsonObject& params) {
        bool done = false;
        QuantLibReply out;
        QuantLibClient::instance().call(endpoint, params, [&](QuantLibReply r) {
            out = std::move(r);
            done = true;
        });
        if (!QTest::qWaitFor([&] { return done; }, 60'000))
            out.error = QStringLiteral("timed out");
        return out;
    }

  private slots:
    void initTestCase() {
#ifndef Q_OS_LINUX
        QSKIP("the temp data root below is the Linux layout (~/.local/share/finterm)");
#endif
        const QString venv = QStringLiteral(FINTERM_TEST_VENV);
        if (!QFileInfo::exists(venv + "/pyvenv.cfg") || !QFileInfo::exists(venv + "/bin/python3"))
            QSKIP("the app's venv is not set up");
        QVERIFY(data_.isValid());
        qputenv("HOME", data_.path().toUtf8());
        const QString root = data_.path() + "/.local/share/finterm";
        QVERIFY(QDir().mkpath(root + "/runtime"));
        QVERIFY(QFile::link(venv, root + "/venv-numpy2"));
        finterm::Logger::instance().set_file(data_.path() + "/quantlib.log");
    }

    void parse_keeps_the_engines_reason() {
        auto r = QuantLibClient::parse(true, R"({"success": false, "error": "Strike must be positive", "error_kind": "input"})", {});
        QVERIFY(!r.ok);
        QVERIFY(r.input);
        QCOMPARE(r.error, QStringLiteral("Strike must be positive"));

        r = QuantLibClient::parse(true, R"({"success": false, "error": "boom", "error_kind": "runtime"})", {});
        QVERIFY(!r.ok && !r.input);

        // Nothing readable: the last line of stderr, not a JSON parse message.
        r = QuantLibClient::parse(false, "", "Traceback\n  ...\nModuleNotFoundError: No module named 'QuantLib'\n");
        QVERIFY(!r.ok);
        QVERIFY2(r.error.contains("No module named 'QuantLib'"), qPrintable(r.error));

        r = QuantLibClient::parse(true, R"({"success": true, "values": []})", {});
        QVERIFY(r.ok);
    }

    void catalogue_carries_what_the_form_reads() {
        bool done = false;
        QuantLibReply cat;
        QuantLibClient::instance().catalog([&](QuantLibReply r) {
            cat = std::move(r);
            done = true;
        });
        QVERIFY(QTest::qWaitFor([&] { return done; }, 60'000));
        if (!cat.ok && cat.error.contains("QuantLib", Qt::CaseSensitive) && cat.error.contains("install"))
            QSKIP("QuantLib is not installed in the app's venv");
        QVERIFY2(cat.ok, qPrintable(cat.error));
        QVERIFY(!cat.data.value("quantlib_version").toString().isEmpty());

        QSet<QString> groups;
        for (const auto& g : cat.data.value("groups").toArray())
            groups.insert(g.toString());
        QVERIFY(!groups.isEmpty());

        const QSet<QString> kinds{"number", "int", "choice", "date", "numbers", "texts"};
        const QJsonArray eps = cat.data.value("endpoints").toArray();
        QVERIFY(eps.size() >= 40);
        for (const auto& v : eps) {
            const QJsonObject e = v.toObject();
            const QString id = e.value("id").toString();
            QVERIFY2(!id.isEmpty() && !e.value("name").toString().isEmpty(), qPrintable(id));
            QVERIFY2(!e.value("summary").toString().isEmpty(), qPrintable(id));
            QVERIFY2(groups.contains(e.value("group").toString()), qPrintable(id)); // it lands in the tree
            for (const auto& pv : e.value("params").toArray()) {
                const QJsonObject p = pv.toObject();
                const QString where = id + "." + p.value("name").toString();
                QVERIFY2(kinds.contains(p.value("type").toString()), qPrintable(where));
                QVERIFY2(!p.value("label").toString().isEmpty(), qPrintable(where));
                if (p.value("type").toString() == "choice")
                    QVERIFY2(!p.value("choices").toArray().isEmpty(), qPrintable(where));
            }
        }
    }

    void a_run_answers_with_values() {
        // What the form sends: numbers as numbers, a choice as its text. None of these is the
        // example value, so a name the engine dropped could not pass on its default.
        const auto r = wait_call("pricing/bs/price",
                                 {{"spot", 110.0}, {"strike", 100.0}, {"risk_free_rate", 0.03}, {"dividend_yield", 0.01},
                                  {"volatility", 0.25}, {"time_to_maturity", 0.5}, {"option_type", "put"}});
        QVERIFY2(r.ok, qPrintable(r.error));
        const QJsonArray values = r.data.value("values").toArray();
        QVERIFY(!values.isEmpty());
        const QJsonObject price = values.first().toObject();
        QCOMPARE(price.value("label").toString(), QStringLiteral("Price"));
        QCOMPARE(qRound(price.value("value").toDouble() * 1e4), 31112); // Black-Scholes closed form: 3.1112
        QVERIFY(!r.data.value("chart").toObject().value("series").toArray().isEmpty());
    }

    void a_bad_input_is_an_input_error() {
        // A field the user mistyped goes as text (the form does that): the engine names it.
        const auto r = wait_call("pricing/bs/price", {{"spot", 100.0}, {"strike", "abc"}});
        QVERIFY(!r.ok);
        QVERIFY2(r.input, qPrintable(r.error));
        QVERIFY2(r.error.contains("Strike", Qt::CaseInsensitive), qPrintable(r.error));

        // A name the calculation does not take is refused, not ignored for its default.
        const auto stray = wait_call("pricing/bs/price", {{"vol", 0.5}});
        QVERIFY(!stray.ok && stray.input);
        QVERIFY2(stray.error.contains("'vol'"), qPrintable(stray.error));

        const auto unknown = wait_call("no/such/endpoint", {});
        QVERIFY(!unknown.ok);
        QVERIFY(!unknown.error.isEmpty());
    }
};

QTEST_MAIN(TestQuantLibClient)
#include "test_quantlib_client.moc"
