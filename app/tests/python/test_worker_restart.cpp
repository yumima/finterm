// tests/python/test_worker_restart.cpp
//
// PythonWorker::restart() relaunches the data daemon on a new environment
// (after the background package sync, or a proxy change). The daemon answers
// "shutdown" at once and abandons what its workers are computing, so every
// request in flight is lost to the old process. Those requests are ours to
// ask again, not failures: before 88c0d4df5 they were answered "daemon
// exited", which the UI shows as "data service failed, restart finterm".
//
// Runs the real worker and daemon (yfinance_data.py) in the app's venv, under
// a temp HOME (the Linux data root is ~/.local/share/finterm) so the user's
// runtime folder and profile are untouched; SecureStorage is stubbed so no
// keyring is read. A compute_technicals over 10 000 candles (~1 s, a ~24 MB
// answer: under the worker's 64 MB frame cap) is the request in flight.

#include "core/logging/Logger.h"
#include "python/PythonWorker.h"
#include "storage/secure/SecureStorage.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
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

using finterm::python::PythonWorker;

namespace {
QJsonObject candles(int n) {
    QJsonArray arr;
    for (int i = 0; i < n; ++i)
        arr.append(QJsonObject{{"timestamp", 1600000000LL + i * 86400LL},
                               {"open", 100 + i % 7},
                               {"high", 101 + i % 7},
                               {"low", 99 + i % 7},
                               {"close", 100 + (i % 13) * 0.5},
                               {"volume", 1000 + i}});
    return QJsonObject{{"candles", arr}};
}
} // namespace

class TestWorkerRestart : public QObject {
    Q_OBJECT
    QTemporaryDir data_;

  private slots:
    void initTestCase() {
#ifndef Q_OS_LINUX
        QSKIP("the temp data root below is the Linux layout (~/.local/share/finterm)");
#endif
        // The app's own venv (yfinance, pandas), not whatever python3 CMake
        // found: on a CI runner without one, FINTERM_TEST_VENV is the system
        // prefix, where the daemon cannot start.
        const QString venv = QStringLiteral(FINTERM_TEST_VENV);
        if (!QFileInfo::exists(venv + "/pyvenv.cfg") || !QFileInfo::exists(venv + "/bin/python3"))
            QSKIP("the app's venv is not set up");
        QVERIFY(data_.isValid());
        qputenv("HOME", data_.path().toUtf8());
        const QString root = data_.path() + "/.local/share/finterm";
        QVERIFY(QDir().mkpath(root + "/runtime")); // the app's startup (AppPaths::ensure_all) makes it
        QVERIFY(QFile::link(venv, root + "/venv-numpy2"));
        finterm::Logger::instance().set_file(data_.path() + "/worker.log");
        data_.setAutoRemove(qEnvironmentVariableIsEmpty("KEEP_TEST_DATA"));
        qInfo("data root: %s", qPrintable(data_.path()));
    }

    void a_request_in_flight_is_answered_across_a_restart() {
        auto& w = PythonWorker::instance();
        bool done = false, ok = false;
        QString err;
        QJsonObject result;
        auto cb = [&](bool o, QJsonObject r, QString e) {
            done = true;
            ok = o;
            result = std::move(r);
            err = std::move(e);
        };

        // The daemon up and answering.
        w.submit("compute_technicals", candles(50), cb, 60'000);
        QTRY_VERIFY_WITH_TIMEOUT(done, 120'000);
        QVERIFY2(ok, qPrintable(err));

        // In flight (a worker computing) when the restart lands.
        done = false;
        w.submit("compute_technicals", candles(10'000), cb, 60'000);
        QTest::qWait(300);
        QVERIFY(!done);
        w.restart();
        QTRY_VERIFY_WITH_TIMEOUT(done, 120'000);
        QVERIFY2(ok, qPrintable(err)); // answered by the new daemon, not "daemon exited"
        QVERIFY(result.value("success").toBool());
    }

    void cleanupTestCase() { PythonWorker::instance().stop(); }
};

QTEST_GUILESS_MAIN(TestWorkerRestart)
#include "test_worker_restart.moc"
