#include "services/workflow/ExpressionEngine.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

#include <cmath>

namespace finterm::workflow {

namespace {
// An array index in a path: 0, 1, …, "last", or -1, -2, … from the end; -1 when out of range.
qsizetype array_index(const QString& part, qsizetype size) {
    if (part == QLatin1String("last"))
        return size - 1;
    bool ok = false;
    const qsizetype i = part.toLongLong(&ok);
    if (!ok)
        return -1;
    const qsizetype at = i < 0 ? size + i : i;
    return at >= 0 && at < size ? at : -1;
}
} // namespace

QJsonValue ExpressionEngine::evaluate(const QJsonValue& param_value, const QJsonObject& context) {
    if (!param_value.isString())
        return param_value;

    QString str = param_value.toString();

    // Full expression: ={{...}}
    if (str.startsWith("={{") && str.endsWith("}}")) {
        QString expr = str.mid(3, str.length() - 5).trimmed();
        return resolve_expression(expr, context);
    }

    // Template interpolation: text with {{...}} placeholders
    static QRegularExpression re("\\{\\{(.+?)\\}\\}");
    auto it = re.globalMatch(str);
    if (!it.hasNext())
        return param_value; // no templates

    QString result = str;
    while (it.hasNext()) {
        auto match = it.next();
        QString expr = match.captured(1).trimmed();
        QJsonValue resolved = resolve_expression(expr, context);

        QString replacement;
        if (resolved.isString())
            replacement = resolved.toString();
        else if (resolved.isDouble())
            replacement = QString::number(resolved.toDouble());
        else if (resolved.isBool())
            replacement = resolved.toBool() ? "true" : "false";
        else
            replacement = "null";

        result.replace(match.captured(0), replacement);
    }

    return QJsonValue(result);
}

QJsonValue ExpressionEngine::resolve_expression(const QString& expr, const QJsonValue& context) {
    // Support dotted paths: $input.key.nested
    // The context is the merged upstream output
    QString path = expr;

    // Strip $input. prefix if present
    if (path.startsWith("$input."))
        path = path.mid(7);
    else if (path.startsWith("$"))
        path = path.mid(1);

    // Walk the path
    QStringList parts = path.split('.');
    QJsonValue current = context;

    for (const auto& part : parts) {
        if (current.isObject()) {
            current = current.toObject().value(part);
        } else if (current.isArray()) {
            const qsizetype idx = array_index(part, current.toArray().size());
            if (idx >= 0)
                current = current.toArray().at(idx);
            else
                return QJsonValue(); // path not found
        } else {
            return QJsonValue(); // path not found
        }
    }

    return current;
}

QJsonObject ExpressionEngine::resolve_params(const QJsonObject& params, const QJsonValue& input, QString* error) {
    static const QRegularExpression ph(QStringLiteral(R"(\{\{\s*\$input((?:\.-?[\w]+)*)\s*\}\})"));
    static const QRegularExpression whole(QStringLiteral(R"(^=?\{\{\s*\$input((?:\.-?[\w]+)*)\s*\}\}$)"));
    auto lookup = [&input](const QString& path, bool* found) -> QJsonValue {
        QJsonValue cur = input;
        *found = true;
        for (const QString& part : path.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
            if (cur.isObject() && cur.toObject().contains(part)) {
                cur = cur.toObject().value(part);
            } else if (cur.isArray()) {
                const qsizetype i = array_index(part, cur.toArray().size());
                if (i < 0) {
                    *found = false;
                    return {};
                }
                cur = cur.toArray().at(i);
            } else {
                *found = false;
                return {};
            }
        }
        if (cur.isNull() || cur.isUndefined())
            *found = false;
        return cur;
    };
    auto missing = [&input](const QString& key, const QString& path) {
        QString have;
        if (input.isObject())
            have = QStringList(input.toObject().keys()).mid(0, 12).join(QStringLiteral(", "));
        return QStringLiteral("Parameter '%1': $input%2 is not in the data that arrived%3")
            .arg(key, path, have.isEmpty() ? QStringLiteral(" (no input)") : QStringLiteral(" (it has: %1)").arg(have));
    };
    QJsonObject out = params;
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
        if (!it.value().isString())
            continue;
        const QString s = it.value().toString();
        if (!s.contains(QLatin1String("{{")))
            continue;
        const QRegularExpressionMatch w = whole.match(s.trimmed());
        if (w.hasMatch()) {
            bool found = false;
            const QJsonValue v = lookup(w.captured(1), &found);
            if (!found) {
                if (error)
                    *error = missing(it.key(), w.captured(1));
                return {};
            }
            out.insert(it.key(), v);
            continue;
        }
        QString text;
        qsizetype at = 0;
        auto m = ph.globalMatch(s);
        while (m.hasNext()) {
            const QRegularExpressionMatch x = m.next();
            bool found = false;
            const QJsonValue v = lookup(x.captured(1), &found);
            if (!found) {
                if (error)
                    *error = missing(it.key(), x.captured(1));
                return {};
            }
            text += s.mid(at, x.capturedStart() - at);
            text += v.isString()   ? v.toString()
                    : v.isDouble() ? QString::number(v.toDouble(), 'g', 15)
                    : v.isBool()   ? QString::fromLatin1(v.toBool() ? "true" : "false")
                                   : QString::fromUtf8((v.isObject() ? QJsonDocument(v.toObject())
                                                                     : QJsonDocument(v.toArray()))
                                                           .toJson(QJsonDocument::Compact));
            at = x.capturedEnd();
        }
        if (at == 0)
            continue; // "{{" without $input: the node's own template syntax
        out.insert(it.key(), text + s.mid(at));
    }
    return out;
}

QString ExpressionEngine::evaluate_condition(const QString& cond, const QJsonValue& data, bool* result) {
    QString expr = cond.trimmed();
    if (expr.isEmpty()) {
        if (data.isBool())
            *result = data.toBool();
        else if (data.isDouble())
            *result = data.toDouble() != 0.0;
        else if (data.isString())
            *result = !data.toString().isEmpty();
        else if (data.isObject() || data.isArray())
            return QStringLiteral("If / Else: set a condition, e.g. $input.rsi < 30"); // a record is always "there"
        else
            *result = false;
        return {};
    }
    if (expr.startsWith(QLatin1Char('=')))
        expr = expr.mid(1).trimmed();
    if (expr.startsWith(QLatin1String("{{")) && expr.endsWith(QLatin1String("}}")))
        expr = expr.mid(2, expr.length() - 4).trimmed();

    // Paths read the input itself (a record, or rows: $input.last.rsi); a plain value is $input.value.
    const QJsonValue context =
        data.isObject() || data.isArray() ? data : QJsonValue(QJsonObject{{QStringLiteral("value"), data}});
    QString have;
    if (context.isObject())
        have = QStringLiteral(" (it has: %1)").arg(QStringList(context.toObject().keys()).mid(0, 12).join(QStringLiteral(", ")));
    else if (data.isArray())
        have = QStringLiteral(" (it is %1 rows; the latest is $input.last)").arg(data.toArray().size());
    if (have == QStringLiteral(" (it has: )"))
        have.clear();

    static const QRegularExpression cmp_re(QStringLiteral(R"(^\s*(\$?[\w.-]+?)\s*(>=|<=|!=|==|>|<)\s*(.+?)\s*$)"));
    const QRegularExpressionMatch m = cmp_re.match(expr);
    if (m.hasMatch()) {
        const QString lhs_path = m.captured(1);
        const QString op = m.captured(2);
        const QString rhs_str = m.captured(3);
        const QJsonValue lv = resolve_expression(lhs_path, context);
        bool lhs_ok = lv.isDouble();
        double lhs = lv.toDouble();
        if (!lhs_ok && lv.isString())
            lhs = lv.toString().trimmed().toDouble(&lhs_ok);
        if (!lhs_ok || !std::isfinite(lhs))
            return QStringLiteral("Condition: %1 is not a number in the data that arrived%2").arg(lhs_path, have);
        bool rhs_ok = false;
        const double rhs = rhs_str.toDouble(&rhs_ok);
        if (!rhs_ok || !std::isfinite(rhs))
            return QStringLiteral("Condition: %1 is not a number").arg(rhs_str);
        *result = op == QLatin1String(">")    ? lhs > rhs
                  : op == QLatin1String("<")  ? lhs < rhs
                  : op == QLatin1String(">=") ? lhs >= rhs
                  : op == QLatin1String("<=") ? lhs <= rhs
                  : op == QLatin1String("==") ? lhs == rhs
                                              : lhs != rhs;
        return {};
    }
    const QJsonValue v = resolve_expression(expr, context);
    if (v.isNull() || v.isUndefined())
        return QStringLiteral("Condition: %1 is not in the data that arrived%2").arg(expr, have);
    if (v.isBool())
        *result = v.toBool();
    else if (v.isDouble())
        *result = v.toDouble() != 0.0;
    else if (v.isString())
        *result = !v.toString().isEmpty() && v.toString() != QLatin1String("false");
    else
        *result = true;
    return {};
}

} // namespace finterm::workflow
