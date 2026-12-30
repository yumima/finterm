#pragma once
// FACTORS: the $10,000 results in words, from the reply of scripts/algo_trading/factor_research.py.
// The stocks known at the start come first; today's whole list and SPY stand beside them. Also the list of stocks
// the page starts with. No widgets.

#include "ui/formatting/LocaleFormat.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <cmath>

namespace finterm::screens {

struct FactorWords {
    QString chosen;  ///< the result of the stocks known at the start
    QString whole;   ///< today's whole list, and how far it is from `chosen`
    QString spy;     ///< SPY held over the same dates
    QString signal;  ///< set when the ranking showed no reliable signal
    QString missing; ///< what flatters even the first result
};

/// The symbols of one list of qlib_universes.json, upper-case, in the file's order and without repeats. Empty when the
/// JSON cannot be read or has no such list.
inline QStringList factor_universe(const QByteArray& json, const QString& id) {
    const QJsonObject universes = QJsonDocument::fromJson(json).object().value("universes").toObject();
    QStringList out;
    for (const QJsonValue& v : universes.value(id).toObject().value("tickers").toArray()) {
        const QString s = v.toString().trimmed().toUpper();
        if (!s.isEmpty())
            out << s;
    }
    out.removeDuplicates();
    return out;
}

/// Why so few chosen stocks cannot be cut into this many groups, or empty when they can: factor_research.py needs
/// two stocks a group on a date.
inline QString factor_choice_refusal(int choose, int groups) {
    if (choose >= 2 * groups)
        return {};
    return QCoreApplication::translate("FactorPanel", "%1 stocks are too few for %2 groups, which need at least %3: "
                                                      "raise STOCKS CHOSEN or lower GROUPS.")
        .arg(QString::number(choose), QString::number(groups), QString::number(2 * groups));
}

/// All five are empty when the reply has no portfolio.
inline FactorWords factor_words(const QJsonObject& r) {
    using ui::formatting::number;
    if (!r.value("portfolio").isObject())
        return {};
    const auto weak = [](double t) { return !std::isfinite(t) || std::fabs(t) < 2.0; };
    FactorWords w;

    const QJsonObject mine = r.value("portfolio").toObject();
    const QJsonObject choice = r.value("choice").toObject();
    const double end = mine.value("endValue").toDouble(NAN);
    w.chosen = QCoreApplication::translate("FactorPanel",
                                           "%1 became %2 in the %3 stocks most traded in the year before the start "
                                           "(%4 of the %5 on the list traded all of that year).")
                   .arg(number(mine.value("capital").toDouble(NAN), 0), number(end, 0),
                        QString::number(choice.value("symbols").toArray().size()),
                        QString::number(choice.value("eligible").toInt()),
                        QString::number(choice.value("listed").toInt()));

    const double t = r.value("icT").toDouble(NAN);
    if (weak(t))
        w.signal = QCoreApplication::translate(
                       "FactorPanel", "The ranking showed no reliable signal (t %1): this result may be chance.")
                       .arg(number(t, 2));

    const QJsonObject list = r.value("wholeList").toObject();
    const double list_end = list.value("portfolio").toObject().value("endValue").toDouble(NAN);
    if (std::isfinite(list_end)) {
        w.whole = QCoreApplication::translate("FactorPanel", "Today's whole list of %1, flattered by hindsight: %2.")
                      .arg(QString::number(list.value("names").toInt()), number(list_end, 0));
        const double more = list_end - end;
        if (std::fabs(more) < 1.0)
            w.whole += QLatin1Char(' ') + QCoreApplication::translate("FactorPanel", "The two are the same.");
        else if (more > 0)
            w.whole += QLatin1Char(' ') +
                       QCoreApplication::translate(
                           "FactorPanel", "That is %1 more (%2 times as much), from the choice of stocks alone.")
                           .arg(number(more, 0), number(list_end / end, 1));
        else if (more < 0)
            w.whole += QLatin1Char(' ') +
                       QCoreApplication::translate("FactorPanel", "That is %1 less, from the choice of stocks alone.")
                           .arg(number(-more, 0));
        const double list_t = list.value("icT").toDouble(NAN);
        if (weak(list_t)) {
            const QString text =
                weak(t)
                    ? QCoreApplication::translate("FactorPanel", "Its ranking showed no reliable signal either (t %1).")
                    : QCoreApplication::translate("FactorPanel", "Its ranking showed no reliable signal (t %1).");
            w.whole += QLatin1Char(' ') + text.arg(number(list_t, 2));
        }
    } else {
        w.whole = QCoreApplication::translate("FactorPanel", "Today's whole list: not measured, see the notes.");
    }

    const double spy_end = r.value("spy").toObject().value("endValue").toDouble(NAN);
    w.spy = std::isfinite(spy_end)
                ? QCoreApplication::translate("FactorPanel", "SPY bought and held over the same dates: %1.")
                      .arg(number(spy_end, 0))
                : QCoreApplication::translate("FactorPanel", "SPY: not loaded, see the notes.");

    w.missing = QCoreApplication::translate("FactorPanel", "Companies that failed or were taken over are missing from "
                                                           "the list, so even the first result is flattered.");
    return w;
}

} // namespace finterm::screens
