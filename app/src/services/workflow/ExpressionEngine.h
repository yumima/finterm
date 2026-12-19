#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace finterm::workflow {

/// Evaluates simple template expressions in node parameters.
/// Supports ={{$input.key}} variable substitution from upstream data.
class ExpressionEngine {
  public:
    /// Evaluate a parameter value. If it starts with "={{" and ends with "}}",
    /// resolve it against the input data context. Otherwise return as-is.
    static QJsonValue evaluate(const QJsonValue& param_value, const QJsonObject& context);

    /// Every "{{$input.path}}" in the node's text parameters filled from the data that arrived (the
    /// first input). A parameter that is exactly one placeholder ("{{$input.qty}}" or "={{$input.qty}}")
    /// takes the value with its type (a number stays a number). A path that is not in the input is an
    /// error naming the parameter — never an empty string or a 0 in, say, an order's quantity.
    static QJsonObject resolve_params(const QJsonObject& params, const QJsonValue& input, QString* error);

    /// If / Else: `cond` is "path op number" (op one of > < >= <= == !=, path like $input.rsi) or a
    /// single path read as true / false; "={{…}}" or "{{…}}" around it is allowed. Empty: a bool,
    /// number or text input decides by itself. Returns an error (and leaves *result) when the data
    /// lacks the field or it is not a number — a missing value is never 0 — or the condition is
    /// empty on a record.
    static QString evaluate_condition(const QString& cond, const QJsonValue& data, bool* result);

  private:
    /// Resolve a single expression string like "$input.key" or "$input.nested.key".
    static QJsonValue resolve_expression(const QString& expr, const QJsonValue& context);
};

} // namespace finterm::workflow
