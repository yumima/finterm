// test_workflow_http.cpp — the API Call node's retries never send a request twice
// once the server may have received it (a timeout is not "no request").

#include "services/workflow/adapters/WorkflowHttp.h"

#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

using finterm::workflow::send_http;

class TestWorkflowHttp : public QObject {
    Q_OBJECT

    struct Result {
        bool done = false;
        bool ok = false;
        QString error;
    };

    // A server that reads each request and never answers; counts the requests it got.
    static int listen_silent(QTcpServer& srv, int& requests) {
        QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, &requests]() {
            while (QTcpSocket* s = srv.nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, &requests]() {
                    if (s->readAll().contains("HTTP/1.1"))
                        ++requests;
                });
            }
        });
        srv.listen(QHostAddress::LocalHost);
        return srv.serverPort();
    }

    static Result send(const QString& method, const QString& url, int retries) {
        Result r;
        send_http(method, url, {}, QJsonObject{{"order", 1}}, 1000, retries, [&r](bool ok, QJsonValue, QString err) {
            r.done = true;
            r.ok = ok;
            r.error = err;
        });
        QDeadlineTimer deadline(15000);
        while (!r.done && !deadline.hasExpired())
            QTest::qWait(20);
        return r;
    }

  private slots:
    void post_timed_out_is_not_sent_again() {
        QTcpServer srv;
        int requests = 0;
        const int port = listen_silent(srv, requests);
        const Result r = send("POST", QStringLiteral("http://127.0.0.1:%1/order").arg(port), 2);
        QVERIFY(r.done);
        QVERIFY(!r.ok);
        QTest::qWait(300);
        QCOMPARE(requests, 1);
    }

    void get_timed_out_is_retried() {
        QTcpServer srv;
        int requests = 0;
        const int port = listen_silent(srv, requests);
        const Result r = send("GET", QStringLiteral("http://127.0.0.1:%1/quote").arg(port), 2);
        QVERIFY(r.done);
        QVERIFY(!r.ok);
        QTest::qWait(300);
        QCOMPARE(requests, 3);
    }

    void retry_rule() {
        // A POST timed out: the server may have it. Refused / not found / TLS: it never left.
        // (Checked here, not over a socket: how long a refusal takes differs by system.)
        using E = QNetworkReply::NetworkError;
        QVERIFY(finterm::workflow::http_may_retry("GET", E::OperationCanceledError));
        QVERIFY(!finterm::workflow::http_may_retry("POST", E::OperationCanceledError));
        QVERIFY(!finterm::workflow::http_may_retry("PUT", E::RemoteHostClosedError));
        QVERIFY(!finterm::workflow::http_may_retry("DELETE", E::TimeoutError));
        QVERIFY(finterm::workflow::http_may_retry("POST", E::ConnectionRefusedError));
        QVERIFY(finterm::workflow::http_may_retry("PATCH", E::HostNotFoundError));
        QVERIFY(finterm::workflow::http_may_retry("POST", E::SslHandshakeFailedError));
    }
};

QTEST_MAIN(TestWorkflowHttp)
#include "test_workflow_http.moc"
