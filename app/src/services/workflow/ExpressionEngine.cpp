#include "services/workflow/ExpressionEngine.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace finterm::workflow {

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

QJsonValue ExpressionEngine::resolve_expression(const QString& expr, const QJsonObject& context) {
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
    QJsonValue current = QJsonValue(context);

    for (const auto& part : parts) {
        if (current.isObject()) {
            current = current.toObject().value(part);
        } else if (current.isArray()) {
            bool ok = false;
            int idx = part.toInt(&ok);
            if (ok && idx >= 0 && idx < current.toArray().size())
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
    static const QRegularExpression ph(QStringLiteral(R"(\{\{\s*\$input((?:\.[\w-]+)*)\s*\}\})"));
    static const QRegularExpression whole(QStringLiteral(R"(^=?\{\{\s*\$input((?:\.[\w-]+)*)\s*\}\}$)"));
    auto lookup = [&input](const QString& path, bool* found) -> QJsonValue {
        QJsonValue cur = input;
        *found = true;
        for (const QString& part : path.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
            if (cur.isObject() && cur.toObject().contains(part)) {
                cur = cur.toObject().value(part);
            } else if (cur.isArray()) {
                bool ok = false;
                const int i = part.toInt(&ok);
                if (!ok || i < 0 || i >= cur.toArray().size()) {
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

} // namespace finterm::workflow
