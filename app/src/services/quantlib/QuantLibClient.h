#pragma once
// QuantLibClient.h — runs the QUANTLIB screen's calculations on this computer:
// scripts/ql_local/cli.py, on the QuantLib library (BSD) in the numpy2 environment.
//
//   catalog()  every calculation, its group, what it computes and its inputs
//              (ql_local/registry.py is the one list; the screen is built from it)
//   call()     one calculation: {"values", "table"?, "chart"?, "notes"?}

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>

#include <functional>

namespace finterm::services {

struct QuantLibReply {
    bool ok = false;
    QJsonObject data;   ///< the whole answer when ok
    QString error;      ///< one sentence when !ok
    bool input = false; ///< the error names an input to fix (not a failed calculation)
};

using QuantLibCallback = std::function<void(QuantLibReply)>;

class QuantLibClient : public QObject {
    Q_OBJECT
  public:
    static QuantLibClient& instance();

    /// The catalogue: {"groups": [...], "endpoints": [{id, group, name, summary, params}],
    /// "quantlib_version"}. Kept after the first success; a failure is asked again next time.
    void catalog(QuantLibCallback callback);

    /// One calculation with `params` (the endpoint's input names → values).
    void call(const QString& endpoint, const QJsonObject& params, QuantLibCallback callback);

    /// Parses what cli.py printed (exposed for the test).
    static QuantLibReply parse(bool process_ok, const QString& output, const QString& error);

    QuantLibClient(const QuantLibClient&) = delete;
    QuantLibClient& operator=(const QuantLibClient&) = delete;

  private:
    explicit QuantLibClient(QObject* parent = nullptr);
    QJsonObject catalog_;
};

} // namespace finterm::services
