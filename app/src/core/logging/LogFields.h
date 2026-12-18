#pragma once
// logf(): one log line as a sentence plus key=value fields, so the fields read the same
// everywhere and a value can never break the line:
//
//   LOG_INFO("Backtesting", logf("Run finished", {{"engine", slug}, {"ms", elapsed}}));
//   → Run finished: engine=vectorbt ms=1234
//
// A text value with a space, '=' or a quote is quoted ("a b"), and any value is cut at
// kLogFieldMaxChars. Numbers print as numbers, bools as true / false.

#include <QList>
#include <QString>

#include <initializer_list>
#include <type_traits>

namespace finterm {

inline constexpr int kLogFieldMaxChars = 200;

struct LogField {
    QString key;
    QString value;
    bool text = false; ///< quoted when it needs to be

    LogField(const char* k, const QString& v) : key(QString::fromLatin1(k)), value(v), text(true) {}
    LogField(const char* k, const char* v) : key(QString::fromLatin1(k)), value(QString::fromUtf8(v)), text(true) {}
    LogField(const char* k, bool v) : key(QString::fromLatin1(k)), value(v ? QStringLiteral("true") : QStringLiteral("false")) {}
    template <typename T, std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, int> = 0>
    LogField(const char* k, T v) : key(QString::fromLatin1(k)), value(QString::number(v)) {}
};

inline QString log_field_value(const LogField& f) {
    QString v = f.value;
    if (v.size() > kLogFieldMaxChars)
        v = v.left(kLogFieldMaxChars) + QStringLiteral("…");
    if (f.text && (v.isEmpty() || v.contains(QLatin1Char(' ')) || v.contains(QLatin1Char('=')) ||
                   v.contains(QLatin1Char('"')) || v.contains(QLatin1Char('\n')))) {
        v.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
        v.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
        return QLatin1Char('"') + v + QLatin1Char('"');
    }
    return v;
}

inline QString logf(const QString& sentence, const QList<LogField>& fields) {
    QString out = sentence;
    for (int i = 0; i < fields.size(); ++i) {
        out += i == 0 ? QStringLiteral(": ") : QStringLiteral(" ");
        out += fields[i].key + QLatin1Char('=') + log_field_value(fields[i]);
    }
    return out;
}

inline QString logf(const QString& sentence, std::initializer_list<LogField> fields) {
    return logf(sentence, QList<LogField>(fields));
}

} // namespace finterm
