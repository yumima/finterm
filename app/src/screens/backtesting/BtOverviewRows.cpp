// src/screens/backtesting/BtOverviewRows.cpp
// The OVERVIEW snapshot rows (BtFormat.h): the screen's panels and the run report read these.
#include "screens/backtesting/BtFormat.h"

#include <QCoreApplication>

#include <cmath>

namespace finterm::screens::bt {

using services::backtest::BtDrawdown;
using services::backtest::BtRun;
using services::backtest::kBtNaN;

namespace {

/// The OVERVIEW tab's translation context, so the rows keep their translations.
QString ov_tr(const char* text) {
    return QCoreApplication::translate("finterm::screens::bt::BtOverviewView", text);
}

/// One snapshot row from a metric: "—" with the reason when the engine did not supply it.
BtKv ov_metric(const BtRun& r, const QString& key, const char* path, Unit unit, bool signed_tone) {
    const QString p = QString::fromLatin1(path);
    const double v = r.metric(p);
    BtKv kv{key, format_value(v, unit, r.currency), Tone::None, QString()};
    if (!std::isfinite(v))
        kv.tip = r.why_blank(p);
    else if (signed_tone)
        kv.tone = sign_tone(v);
    return kv;
}

QVector<BtKv> ov_returns_rows(const BtRun& r) {
    QVector<BtKv> rows;
    rows << ov_metric(r, ov_tr("Total return"), "performance.totalReturn", Unit::SignedFraction, true);
    rows << ov_metric(r, ov_tr("CAGR"), "performance.cagr", Unit::SignedFraction, true);
    const double fin = r.final_equity();
    rows << BtKv{ov_tr("Final equity"), money(fin, r.currency), Tone::None,
                 ov_tr("Started with %1").arg(money(r.initial_capital(), r.currency))};
    int best_y = 0, worst_y = 0;
    double best = kBtNaN, worst = kBtNaN;
    for (const auto& y : r.yearly) {
        if (!std::isfinite(y.strategy))
            continue;
        if (!std::isfinite(best) || y.strategy > best) {
            best = y.strategy;
            best_y = y.year;
        }
        if (!std::isfinite(worst) || y.strategy < worst) {
            worst = y.strategy;
            worst_y = y.year;
        }
    }
    const QString none = ov_tr("No calendar-year returns in this run");
    rows << BtKv{ov_tr("Best year"),
                 std::isfinite(best) ? ov_tr("%1 (%2)").arg(pct(best, 1, true)).arg(best_y) : dash(),
                 sign_tone(best), std::isfinite(best) ? QString() : none};
    rows << BtKv{ov_tr("Worst year"),
                 std::isfinite(worst) ? ov_tr("%1 (%2)").arg(pct(worst, 1, true)).arg(worst_y) : dash(),
                 sign_tone(worst), std::isfinite(worst) ? QString() : none};
    double pos = r.metric(QStringLiteral("periodStats.positiveMonths"));
    if (!std::isfinite(pos)) {
        int n = 0, up = 0;
        for (const auto& m : r.monthly)
            for (double v : m.months)
                if (std::isfinite(v)) {
                    ++n;
                    up += v > 0 ? 1 : 0;
                }
        pos = n > 0 ? static_cast<double>(up) / n : kBtNaN;
    }
    rows << BtKv{ov_tr("Positive months"), pct(pos, 0), Tone::None,
                 std::isfinite(pos) ? QString() : ov_tr("No monthly returns in this run")};
    return rows;
}

QVector<BtKv> ov_risk_rows(const BtRun& r) {
    QVector<BtKv> rows;
    const double mdd = r.metric(QStringLiteral("performance.maxDrawdown"));
    QString mdd_text = pct(std::isfinite(mdd) ? -std::fabs(mdd) : kBtNaN, 2, true);
    if (std::isfinite(mdd) && !r.drawdowns.isEmpty() && !r.drawdowns.first().trough_date.isEmpty())
        mdd_text = ov_tr("%1 · %2").arg(mdd_text, date_text(r.drawdowns.first().trough_date));
    rows << BtKv{ov_tr("Max drawdown"), mdd_text,
                 std::isfinite(mdd) && std::fabs(mdd) >= 0.10 ? Tone::Warn : Tone::None,
                 std::isfinite(mdd) ? ov_tr("Deepest fall from a peak (trough date)")
                                    : r.why_blank(QStringLiteral("performance.maxDrawdown"))};
    double longest = r.metric(QStringLiteral("performance.maxDrawdownDuration"));
    if (!std::isfinite(longest) || longest < 0) {
        longest = kBtNaN;
        for (const BtDrawdown& d : r.drawdowns)
            if (d.duration_bars >= 0 && (!std::isfinite(longest) || d.duration_bars > longest))
                longest = d.duration_bars;
    }
    rows << BtKv{ov_tr("Longest drawdown"), bars(longest), Tone::None, QString()};
    rows << ov_metric(r, ov_tr("Volatility"), "performance.volatility", Unit::Fraction, false);
    BtKv sharpe = ov_metric(r, ov_tr("Sharpe"), "performance.sharpeRatio", Unit::Ratio, false);
    const double sv = r.metric(QStringLiteral("performance.sharpeRatio"));
    sharpe.tone = std::isfinite(sv) && sv < 0 ? Tone::Warn : Tone::None;
    rows << sharpe;
    rows << ov_metric(r, ov_tr("Sortino"), "performance.sortinoRatio", Unit::Ratio, false);
    rows << ov_metric(r, ov_tr("VaR 95 (1 bar)"), "advancedMetrics.var95", Unit::SignedFraction, false);
    rows << ov_metric(r, ov_tr("CVaR 95 (1 bar)"), "advancedMetrics.cvar95", Unit::SignedFraction, false);
    return rows;
}

QVector<BtKv> ov_trade_rows(const BtRun& r) {
    QVector<BtKv> rows;
    QString closed = count(r.closed_trades());
    if (r.open_trades > 0)
        closed = ov_tr("%1 + %2 open").arg(closed, count(r.open_trades));
    rows << BtKv{ov_tr("Closed trades"), closed, Tone::None, QString()};
    rows << ov_metric(r, ov_tr("Win rate"), "tradeStats.winRate", Unit::Fraction, false);
    if (r.metric(QStringLiteral("tradeStats.profitFactorInfinite")) > 0.5) {
        rows << BtKv{ov_tr("Profit factor"), QStringLiteral("∞"), Tone::None,
                     r.why_blank(QStringLiteral("tradeStats.profitFactor"))};
    } else {
        BtKv pf = ov_metric(r, ov_tr("Profit factor"), "tradeStats.profitFactor", Unit::Ratio, false);
        const double v = r.metric(QStringLiteral("tradeStats.profitFactor"));
        pf.tone = std::isfinite(v) && v < 1.0 ? Tone::Warn : Tone::None;
        rows << pf;
    }
    rows << ov_metric(r, ov_tr("Expectancy"), "tradeStats.expectancy", Unit::SignedMoney, true);
    rows << ov_metric(r, ov_tr("Avg hold"), "tradeStats.avgHoldingBars", Unit::Bars, false);
    rows << ov_metric(r, ov_tr("Payoff ratio"), "tradeStats.payoffRatio", Unit::Ratio, false);
    return rows;
}

QVector<BtKv> ov_bench_rows(const BtRun& r) {
    QVector<BtKv> rows;
    const QString sym = r.benchmark_symbol.isEmpty() ? ov_tr("Benchmark") : r.benchmark_symbol.toUpper();
    rows << ov_metric(r, ov_tr("%1 return").arg(sym), "benchmark.totalReturn", Unit::SignedFraction, true);
    const double tr_s = r.metric(QStringLiteral("performance.totalReturn"));
    const double tr_b = r.metric(QStringLiteral("benchmark.totalReturn"));
    const double ex = (std::isfinite(tr_s) && std::isfinite(tr_b)) ? tr_s - tr_b : kBtNaN;
    rows << BtKv{ov_tr("Excess return"), pp(ex), sign_tone(ex),
                 std::isfinite(ex) ? ov_tr("Total return minus the benchmark's, percentage points")
                                   : r.why_blank(QStringLiteral("benchmark.totalReturn"))};
    rows << ov_metric(r, ov_tr("Alpha"), "performance.alpha", Unit::SignedFraction, true);
    rows << ov_metric(r, ov_tr("Beta"), "performance.beta", Unit::Ratio, false);
    rows << ov_metric(r, ov_tr("Information ratio"), "performance.informationRatio", Unit::Ratio, false);
    rows << ov_metric(r, ov_tr("Correlation"), "advancedMetrics.benchmarkCorrelation", Unit::Ratio, false);
    return rows;
}

QVector<BtKv> ov_exposure_rows(const BtRun& r) {
    QVector<BtKv> rows;
    rows << ov_metric(r, ov_tr("Time in market"), "exposure.timeInMarket", Unit::Fraction, false);
    rows << ov_metric(r, ov_tr("Avg gross exposure"), "exposure.avgGrossExposure", Unit::Fraction, false);
    const QString ccy = r.currency;
    rows << BtKv{ov_tr("Total costs"), money(r.costs.total_costs, ccy), Tone::None,
                 std::isfinite(r.costs.total_costs) ? QString() : r.why_blank(QStringLiteral("costs.totalCosts"))};
    rows << BtKv{ov_tr("Cost drag / yr"), pct(r.costs.cost_drag, 2), Tone::None,
                 std::isfinite(r.costs.cost_drag) ? ov_tr("Annual return lost to costs")
                                                  : r.why_blank(QStringLiteral("costs.costDrag"))};
    const double to = r.costs.annual_turnover;
    rows << BtKv{ov_tr("Annual turnover"),
                 std::isfinite(to) ? ov_tr("%1×").arg(ratio(to, 1)) : dash(), Tone::None,
                 std::isfinite(to) ? ov_tr("Traded notional per year, in multiples of equity")
                                   : r.why_blank(QStringLiteral("costs.annualTurnover"))};
    return rows;
}

} // namespace

QVector<BtKvSection> bt_overview_sections(const BtRun& r) {
    return {{ov_tr("RETURNS"), ov_returns_rows(r)},
            {ov_tr("RISK"), ov_risk_rows(r)},
            {ov_tr("TRADES"), ov_trade_rows(r)},
            {r.benchmark_symbol.isEmpty() ? ov_tr("VS BENCHMARK")
                                          : ov_tr("VS %1").arg(r.benchmark_symbol.toUpper()),
             ov_bench_rows(r)},
            {ov_tr("EXPOSURE · COSTS"), ov_exposure_rows(r)}};
}

} // namespace finterm::screens::bt
