#pragma once
// HTTP for the workflow's HTTP Request / API Call nodes: the method the node names, its headers,
// the status code, and a non-2xx answer as a failure. Only http(s).

#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkReply>
#include <QString>

#include <functional>

namespace finterm::workflow {

/// Whether a request that got no answer may be sent again: a GET always; any other method only
/// when the request never left (refused, host not found, TLS handshake) — a timeout can strike
/// after the server took it.
bool http_may_retry(const QString& method, QNetworkReply::NetworkError err);

/// Sends one request; up to `retries` more tries when no answer came — for a GET always, for any
/// other method only when the request never left (refused, host not found, TLS handshake). cb(ok, {url, method, status_code, data}, error).
void send_http(const QString& method, const QString& url, const QJsonObject& headers, const QJsonValue& body,
               int timeout_ms, int retries, std::function<void(bool, QJsonValue, QString)> cb);

} // namespace finterm::workflow
