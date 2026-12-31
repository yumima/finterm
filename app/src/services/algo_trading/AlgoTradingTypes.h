// src/services/algo_trading/AlgoTradingTypes.h
#pragma once
#include <QDate>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace finterm::services::algo {

// ── Strategy ────────────────────────────────────────────────────────────────

struct AlgoStrategy {
    QString id;
    QString name;
    QString description;
    QString timeframe;            // algo_timeframes()
    QJsonArray entry_conditions;
    QJsonArray exit_conditions;
    QString entry_logic = "AND"; // AND, OR
    QString exit_logic = "AND";
    double stop_loss = 0;     // percent of the entry price, 0 = none
    double take_profit = 0;   // percent
    double trailing_stop = 0; // percent below the highest close since the entry
    bool is_active = true;
    QString created_at;
    QString updated_at;
};

/// A paper trade (STRATEGY › PAPER TRADE): a frozen copy of a strategy on one symbol from a start date. Its results are
/// recomputed from prices whenever they are shown, with the BACKTEST engine.
struct AlgoPaperTrade {
    QString id;
    AlgoStrategy strategy;   ///< the copy taken when it started; editing the saved strategy does not change it
    QString symbol;
    QString cost_preset;
    double capital = 100000;
    QDate started;           ///< the first close the rules read is this day's (or the next session's)
    QString problem;         ///< non-empty: the stored copy cannot be read
};

/// A starting point from the strategy library (resources/algo/strategy_library.json).
struct AlgoTemplate {
    QString id;
    QString category;
    AlgoStrategy strategy; ///< no id: opening one starts a new, unsaved strategy
    /// The LEARN gallery's plain-words lesson (0 = not in the gallery; else its place).
    int learn_order = 0;
    QString learn_idea;  ///< why it might work
    QString learn_wins;  ///< when it makes money
    QString learn_loses; ///< when it loses
    QString learn_watch; ///< what to look for in the replay
};

// ── Indicator categories ────────────────────────────────────────────────────

struct IndicatorParam {
    QString name;
    double default_value = 0;
};

/// The rule engine's indicators (scripts/Analytics/backtesting/base/rules.py INDICATORS):
/// same ids, parameters, defaults and fields — the ctest algo_rules compares the two.
struct IndicatorDef {
    QString id;
    QString label;
    QString category; // stock, ma, momentum, trend, volatility, volume
    QVector<IndicatorParam> params;
    QStringList fields;
};

inline QVector<IndicatorDef> algo_indicators() {
    return {
        // Stock attributes
        {"CLOSE", "Close", "stock", {}, {"value"}},
        {"OPEN", "Open", "stock", {}, {"value"}},
        {"HIGH", "High", "stock", {}, {"value"}},
        {"LOW", "Low", "stock", {}, {"value"}},
        {"VOLUME", "Volume", "stock", {}, {"value"}},
        {"VWAP", "VWAP", "stock", {{"period", 20}}, {"value"}},
        // Moving averages
        {"SMA", "SMA", "ma", {{"period", 20}}, {"value"}},
        {"EMA", "EMA", "ma", {{"period", 20}}, {"value"}},
        {"WMA", "WMA", "ma", {{"period", 20}}, {"value"}},
        {"DEMA", "DEMA", "ma", {{"period", 20}}, {"value"}},
        {"TEMA", "TEMA", "ma", {{"period", 20}}, {"value"}},
        // Momentum
        {"RSI", "RSI", "momentum", {{"period", 14}}, {"value"}},
        {"MACD", "MACD", "momentum", {{"fast", 12}, {"slow", 26}, {"signal", 9}}, {"line", "signal_line", "histogram"}},
        {"STOCHASTIC", "Stochastic", "momentum", {{"k_period", 14}, {"d_period", 3}}, {"k", "d"}},
        {"CCI", "CCI", "momentum", {{"period", 20}}, {"value"}},
        {"WILLIAMS_R", "Williams %R", "momentum", {{"period", 14}}, {"value"}},
        {"MFI", "MFI", "momentum", {{"period", 14}}, {"value"}},
        {"ROC", "Rate of change", "momentum", {{"period", 12}}, {"value"}},
        // Trend
        {"ADX", "ADX", "trend", {{"period", 14}}, {"value", "plus_di", "minus_di"}},
        {"SUPERTREND", "SuperTrend", "trend", {{"period", 10}, {"multiplier", 3.0}}, {"value", "direction"}},
        {"AROON", "Aroon", "trend", {{"period", 25}}, {"up", "down"}},
        {"ICHIMOKU",
         "Ichimoku",
         "trend",
         {{"tenkan", 9}, {"kijun", 26}, {"senkou", 52}},
         {"tenkan_sen", "kijun_sen", "senkou_a", "senkou_b"}},
        // Volatility
        {"ATR", "ATR", "volatility", {{"period", 14}}, {"value"}},
        {"BOLLINGER",
         "Bollinger Bands",
         "volatility",
         {{"period", 20}, {"std_dev", 2.0}},
         {"upper", "middle", "lower", "width", "pct_b"}},
        {"KELTNER", "Keltner Channel", "volatility", {{"period", 20}, {"multiplier", 2.0}}, {"upper", "middle", "lower"}},
        {"DONCHIAN", "Donchian Channel", "volatility", {{"period", 20}}, {"upper", "lower"}},
        // Volume
        {"OBV", "On-balance volume", "volume", {}, {"value"}},
        {"CMF", "Chaikin money flow", "volume", {{"period", 20}}, {"value"}},
    };
}

inline const IndicatorDef* algo_indicator(const QString& id) {
    static const QVector<IndicatorDef> defs = algo_indicators();
    for (const IndicatorDef& d : defs)
        if (d.id == id)
            return &d;
    return nullptr;
}

/// Whole-number parameters (periods) vs multipliers: rules.py's float defaults are exactly the
/// multiplier / std_dev parameters (the ctest algo_rules checks it).
inline bool algo_param_is_whole(const IndicatorParam& p) {
    return p.default_value == std::floor(p.default_value) && p.name != QLatin1String("multiplier") &&
           p.name != QLatin1String("std_dev");
}

/// A number of a rule set that OPTIMISE / WALK-FWD can vary: rules.py knobs(), the same ids
/// ("rule.entry.0.period", "rule.exit.1.cmp.period", "rule.entry.0.value"), bounds and order —
/// the ctest algo_rule_knobs compares the two on every library strategy.
struct AlgoRuleKnob {
    QString id;
    QString label;
    bool whole = true;
    double value = 0;
    double min = 0;
    double max = 0;
    double step = 1;
};

inline QVector<AlgoRuleKnob> algo_rule_knobs(const QJsonObject& rules) {
    QVector<AlgoRuleKnob> out;
    auto param_knobs = [&out](const QString& kid, const QString& label, const QString& ind, const QJsonValue& pv) {
        const IndicatorDef* def = algo_indicator(ind);
        if (!def || !pv.isObject())
            return;
        const QJsonObject params = pv.toObject();
        for (const IndicatorParam& p : def->params) {
            const QJsonValue v = params.value(p.name);
            if (!v.isDouble())
                continue;
            const double x = v.toDouble();
            const bool whole = algo_param_is_whole(p);
            out.append({kid + QLatin1Char('.') + p.name, label + QLatin1Char(' ') + QString(p.name).replace('_', ' '),
                        whole, whole ? std::trunc(x) : x, whole ? 1.0 : 0.01,
                        whole ? std::max(500.0, 4 * x) : std::max(10.0, 4 * x), whole ? 1.0 : 0.1});
        }
    };
    static const QStringList level_ops = {">", "<", ">=", "<=", "==", "crosses_above", "crosses_below",
                                          "crossed_above_within", "crossed_below_within", "between"};
    static const QStringList lookback_ops = {"crossed_above_within", "crossed_below_within", "rising", "falling"};
    for (const QString& side : {QStringLiteral("entry"), QStringLiteral("exit")}) {
        int i = 0;
        for (const QJsonValue& cv : rules.value(side).toArray()) {
            if (!cv.isObject())
                continue;
            const QJsonObject c = cv.toObject();
            const QString kid = QStringLiteral("rule.%1.%2").arg(side).arg(i);
            const QString who =
                QStringLiteral("%1 %2:").arg(side == QLatin1String("entry") ? QStringLiteral("Buy") : QStringLiteral("Sell")).arg(i + 1);
            ++i;
            const QString ind = c.value("indicator").toString().toUpper();
            param_knobs(kid, who + QLatin1Char(' ') + ind, ind, c.value("params"));
            QString op = c.value("operator").toString().trimmed();
            if (op.isEmpty())
                op = QStringLiteral(">");
            if (lookback_ops.contains(op) && c.value("lookback").isDouble())
                out.append({kid + QStringLiteral(".lookback"), who + QStringLiteral(" lookback"), true,
                            std::trunc(c.value("lookback").toDouble()), 2, 250, 1});
            if (op == QLatin1String("rising") || op == QLatin1String("falling"))
                continue;
            if (c.value("compareMode").toString() == QLatin1String("indicator")) {
                const QString cmp = c.value("compareIndicator").toString().toUpper();
                param_knobs(kid + QStringLiteral(".cmp"), who + QStringLiteral(" vs ") + cmp, cmp, c.value("compareParams"));
                continue;
            }
            if (!level_ops.contains(op))
                continue;
            for (const QString& key : {QStringLiteral("value"), QStringLiteral("value2")}) {
                if (key == QLatin1String("value2") && op != QLatin1String("between"))
                    break;
                const QJsonValue v = c.value(key);
                if (!v.isDouble())
                    continue;
                const double x = v.toDouble();
                const double span = std::max(std::fabs(x), 1.0);
                out.append({kid + QLatin1Char('.') + key,
                            who + QLatin1Char(' ') + ind +
                                (key == QLatin1String("value") ? QStringLiteral(" level") : QStringLiteral(" upper level")),
                            false, x, x - 10 * span, x + 10 * span, 0.01});
            }
        }
    }
    return out;
}

/// The rule operators the builder offers (rules.py OPERATORS also reads == and between).
struct OperatorDef {
    QString id;
    QString label;
    bool needs_target = true;   ///< a value or another indicator
    bool needs_lookback = false; ///< bars
};

inline QVector<OperatorDef> algo_operators() {
    return {
        {">", ">", true, false},
        {"<", "<", true, false},
        {">=", "≥", true, false},
        {"<=", "≤", true, false},
        {"crosses_above", "crosses above", true, false},
        {"crosses_below", "crosses below", true, false},
        {"crossed_above_within", "crossed above within", true, true},
        {"crossed_below_within", "crossed below within", true, true},
        {"rising", "rising for", false, true},
        {"falling", "falling for", false, true},
    };
}

/// Bar intervals a rule strategy runs on (the BACKTEST tab's list; the scanner's TIMEFRAMES).
inline QStringList algo_timeframes() {
    return {"1d", "1wk", "1mo", "1h", "30m", "15m", "5m"};
}

/// The operator's words ("crosses above"); an id the builder does not offer is shown as it is.
/// Why a strategy cannot be backtested or scanned on its bar size; empty when it can. Strategies
/// saved by older builds may carry bars this build no longer offers (live, 4h, 1m, …).
inline QString algo_timeframe_problem(const QString& tf) {
    if (tf.isEmpty() || algo_timeframes().contains(tf))
        return {};
    return QStringLiteral("Bars \"%1\" are not offered; pick one of %2.").arg(tf, algo_timeframes().join(QStringLiteral(", ")));
}

inline QString algo_operator_label(const QString& id) {
    for (const OperatorDef& d : algo_operators())
        if (d.id == id)
            return d.label;
    return id;
}

/// "SMA(20)", "MACD(12,26,9) histogram", "CLOSE": an indicator with its parameters and field.
inline QString algo_series_text(const QString& id, const QJsonObject& params, const QString& field) {
    QString out = id;
    const IndicatorDef* def = algo_indicator(id);
    QStringList ps;
    if (def)
        for (const IndicatorParam& p : def->params)
            ps << QString::number(params.value(p.name).toDouble(p.default_value), 'g', 6);
    if (!ps.isEmpty())
        out += QLatin1Char('(') + ps.join(QLatin1Char(',')) + QLatin1Char(')');
    if (!field.isEmpty() && field != QLatin1String("value"))
        out += QLatin1Char(' ') + field;
    return out;
}

/// One condition as a sentence: "RSI(14) < 30", "CLOSE crosses above SMA(50)", "SMA(20) rising for 5 bars".
inline QString algo_condition_text(const QJsonObject& c) {
    const QString lhs = algo_series_text(c.value("indicator").toString(), c.value("params").toObject(),
                                         c.value("field").toString("value"));
    const QString op = c.value("operator").toString(">");
    QString op_text = op;
    bool target = true;
    bool lookback = false;
    for (const OperatorDef& d : algo_operators())
        if (d.id == op) {
            op_text = d.label;
            target = d.needs_target;
            lookback = d.needs_lookback;
        }
    QString out = lhs + QLatin1Char(' ') + op_text;
    if (op == QLatin1String("between")) {
        out += QStringLiteral(" %1 and %2")
                   .arg(QString::number(c.value("value").toDouble(), 'g', 6),
                        QString::number(c.value("value2").toDouble(), 'g', 6));
    } else if (target) {
        if (c.value("compareMode").toString() == QLatin1String("indicator"))
            out += QLatin1Char(' ') + algo_series_text(c.value("compareIndicator").toString(),
                                                       c.value("compareParams").toObject(),
                                                       c.value("compareField").toString("value"));
        else
            out += QLatin1Char(' ') + QString::number(c.value("value").toDouble(), 'g', 6);
    }
    if (lookback)
        out += QStringLiteral(" %1 bars").arg(c.value("lookback").toInt(5));
    return out;
}

/// A group of conditions joined by its logic: "RSI(14) < 30 and CLOSE > SMA(200)".
inline QString algo_group_text(const QJsonArray& conds, const QString& logic) {
    QStringList parts;
    for (const QJsonValue& v : conds)
        if (v.isObject())
            parts << algo_condition_text(v.toObject());
    return parts.join(logic.compare(QLatin1String("OR"), Qt::CaseInsensitive) == 0 ? QStringLiteral(" or ")
                                                                                   : QStringLiteral(" and "));
}

/// The rule set BACKTEST runs as strategy "rules" (params.rules; base/rules.py reads it).
inline QJsonObject algo_rule_set(const AlgoStrategy& s) {
    return QJsonObject{{"name", s.name},
                       {"entry", s.entry_conditions},
                       {"exit", s.exit_conditions},
                       {"entryLogic", s.entry_logic},
                       {"exitLogic", s.exit_logic}};
}

// ── Scanner preset conditions ───────────────────────────────────────────────

struct ScannerPreset {
    QString name;
    QString category;
    QJsonArray conditions;
};

inline QVector<ScannerPreset> scanner_presets() {
    const auto num = [](const QString& ind, const QJsonObject& params, const QString& field, const QString& op,
                        double val) {
        return QJsonObject{{"indicator", ind}, {"params", params},   {"field", field},
                           {"operator", op},   {"compareMode", "value"}, {"value", val}};
    };
    const auto vs = [](const QString& ind, const QJsonObject& params, const QString& field, const QString& op,
                       const QString& other, const QJsonObject& other_params, const QString& other_field) {
        return QJsonObject{{"indicator", ind},          {"params", params},
                           {"field", field},            {"operator", op},
                           {"compareMode", "indicator"}, {"compareIndicator", other},
                           {"compareParams", other_params}, {"compareField", other_field}};
    };
    QVector<ScannerPreset> presets;
    presets.append({"RSI oversold", "momentum", {num("RSI", {{"period", 14}}, "value", "<", 30)}});
    presets.append({"RSI overbought", "momentum", {num("RSI", {{"period", 14}}, "value", ">", 70)}});
    presets.append({"MACD above its signal", "momentum",
                    {num("MACD", {{"fast", 12}, {"slow", 26}, {"signal", 9}}, "histogram", ">", 0)}});
    presets.append({"Above the 200-day average", "trend",
                    {vs("CLOSE", {}, "value", ">", "SMA", {{"period", 200}}, "value")}});
    QJsonObject golden = vs("SMA", {{"period", 50}}, "value", "crossed_above_within", "SMA", {{"period", 200}}, "value");
    golden["lookback"] = 5;
    presets.append({"Golden cross (last 5 bars)", "trend", {golden}});
    presets.append({"New 20-bar high", "trend", {vs("HIGH", {}, "value", ">=", "DONCHIAN", {{"period", 20}}, "upper")}});
    presets.append({"Bollinger squeeze", "volatility",
                    {num("BOLLINGER", {{"period", 20}, {"std_dev", 2}}, "width", "<", 0.05)}});
    return presets;
}

// ── Large-cap watchlists (US / China / Europe) ──────────────────────────────

inline QStringList megacap_symbols() {
    return {"AAPL", "MSFT", "GOOGL", "AMZN", "NVDA", "META", "TSLA", "JPM", "V",   "WMT",
            "XOM",  "BABA", "PDD",   "ASML", "SAP",  "NVO",  "SHEL", "TTE", "NVS", "UL"};
}

/// About 100 of today's largest US companies (an S&P 100-like list): a universe big enough for a
/// cross-sectional ranking. Today's list, so its history has survivorship bias (said in the result).
inline QStringList largecap_symbols() {
    return {"AAPL", "MSFT", "NVDA", "AMZN", "GOOGL", "META", "BRK-B", "AVGO", "TSLA", "LLY",  "JPM",  "V",
            "UNH",  "XOM",  "MA",   "JNJ",  "PG",    "HD",   "COST",  "ABBV", "MRK",  "WMT",  "NFLX", "BAC",
            "CVX",  "KO",   "PEP",  "ADBE", "CRM",   "AMD",  "TMO",   "ORCL", "LIN",  "MCD",  "ACN",  "CSCO",
            "ABT",  "WFC",  "DHR",  "TXN",  "PM",    "DIS",  "INTU",  "VZ",   "AMGN", "IBM",  "QCOM", "CAT",
            "GE",   "NOW",  "PFE",  "CMCSA", "UNP",  "SPGI", "LOW",   "RTX",  "NEE",  "HON",  "AMAT", "BKNG",
            "GS",   "T",    "ISRG", "PLD",  "COP",   "BLK",  "MS",    "SYK",  "ELV",  "MDT",  "SBUX", "LMT",
            "DE",   "ADP",  "GILD", "BMY",  "MDLZ",  "CVS",  "C",     "MO",   "AXP",  "SCHW", "TJX",
            "CB",   "SO",   "DUK",  "USB",  "BA",    "UPS",  "CL",    "MU",   "INTC", "TGT",  "EMR",  "GD",
            "FDX",  "MET",  "AIG",  "KHC",  "F",     "GM"};
}

/// A factor to start the FACTORS page from: an indicator reading and which end ranks first.
struct FactorPreset {
    QString name;
    QString indicator;
    QJsonObject params;
    QString field;
    bool higher_first = true;
    QString note;
};

inline QVector<FactorPreset> factor_presets() {
    return {
        {"12-month momentum", "ROC", {{"period", 252}}, "value", true,
         "Winners of the past year keep winning for a while (Jegadeesh and Titman 1993)."},
        {"1-month reversal", "ROC", {{"period", 21}}, "value", false,
         "Last month's losers bounce back the next month (Jegadeesh 1990)."},
        {"Low volatility", "BOLLINGER", {{"period", 63}, {"std_dev", 2.0}}, "width", false,
         "Calmer stocks have done as well as wild ones with less risk (Ang et al. 2006). Band width over a "
         "quarter is the volatility here."},
        {"RSI oversold", "RSI", {{"period", 14}}, "value", false, "The lowest RSI first: short-term mean reversion."},
        {"Trend strength", "ADX", {{"period", 14}}, "value", true, "The strongest trends (either way) first."},
        {"Money flow", "CMF", {{"period", 20}}, "value", true, "Closing near the highs on volume first."},
    };
}

inline QStringList bank_symbols() {
    return {"JPM", "BAC", "WFC", "C", "GS", "MS", "USB", "PNC", "HSBC", "BCS", "DB", "UBS"};
}

} // namespace finterm::services::algo
