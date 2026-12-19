#pragma once
// HTTP for the workflow's HTTP Request / API Call nodes: the method the node names, its headers,
// the status code, and a non-2xx answer as a failure. Only http(s).

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <functional>

namespace finterm::workflow {

/// Sends one request; up to `retries` more tries when no answer came — for a GET always, for any
/// other method only when the request never left (refused, host not found, TLS handshake). cb(ok, {url, method, status_code, data}, error).
void send_http(const QString& method, const QString& url, const QJsonObject& headers, const QJsonValue& body,
               int timeout_ms, int retries, std::function<void(bool, QJsonValue, QString)> cb);

} // namespace finterm::workflow
