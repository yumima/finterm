#pragma once
// src/screens/backtesting/BtFormat.h
//
// The BACKTEST screen's words for numbers — percentages, money, prices, counts, dates, exit reasons —
// their tones, and the OVERVIEW snapshot rows built from them. No widgets: the run report (BtReport)
// prints the same text the screen shows. BtTabKit.h includes this header.

#include "services/backtesting/BacktestResultModel.h"

#include <QString>
#include <QVector>

namespace finterm::screens::bt {

// ── Text ────────────────────────────────────────────────────────────────────
/// "—" (the shared missing-value placeholder).
QString dash();
/// 0.1234 -> "12.34%" ("+12.34%" when signed_); NaN -> "—".
QString pct(double fraction, int decimals = 2, bool signed_ = false);
/// A difference of two fractions in percentage points: 0.031 -> "+3.1 pp".
QString pp(double fraction_diff, int decimals = 1);
/// A plain ratio (Sharpe, beta, profit factor): "1.23"; NaN -> "—".
QString ratio(double v, int decimals = 2);
/// A grouped number: "1,234.57".
QString num(double v, int decimals = 2);
/// Money in `ccy` (ISO code; empty = no unit): "$1,234.50"; signed_ -> "+$1,234.50".
QString money(double v, const QString& ccy, bool signed_ = false);
/// Compact money: "$1.23M".
QString money_compact(double v, const QString& ccy, bool signed_ = false);
/// An instrument price with the instrument's precision.
QString price(double v, const QString& ccy);
/// A share / unit quantity ("148.59", "1,200").
QString quantity(double v);
/// An integer count, grouped; NaN / negative sentinel -> "—".
QString count(double v);
/// "21 bars".
QString bars(double v);
/// "signal" -> "Signal", "stop_loss" -> "Stop-loss", "open" -> "Open" ...
QString exit_reason_text(const QString& id);
/// "2023-04-14" (dates are shown as ISO in the dense tables; empty -> "—").
QString date_text(const QString& iso);

// ── Tones ───────────────────────────────────────────────────────────────────
enum class Tone { None, Pos, Neg, Warn, Dim, Accent, Ok, Danger };
/// The value of the dynamic property "tone" ("" for None).
const char* tone_key(Tone tone);
/// Pos for > 0, Neg for < 0, None otherwise (P&L / return direction only).
Tone sign_tone(double v);

enum class Unit { Fraction, SignedFraction, PctPoints, Ratio, Money, SignedMoney, Count, Bars, Plain };
/// `v` in `unit` ("—" for NaN): the text a KPI tile or snapshot row shows.
QString format_value(double v, Unit unit, const QString& ccy);

/// One row of a key / value grid.
struct BtKv {
    QString key;
    QString value;
    Tone tone = Tone::None;
    QString tip{}; ///< tooltip of the value (e.g. why it is "—")
};

/// One titled group of the OVERVIEW snapshot.
struct BtKvSection {
    QString title;
    QVector<BtKv> rows;
};
/// The OVERVIEW snapshot — RETURNS, RISK, TRADES, VS <benchmark>, EXPOSURE · COSTS — as the screen shows it;
/// the run report prints the same rows.
QVector<BtKvSection> bt_overview_sections(const services::backtest::BtRun& r);

} // namespace finterm::screens::bt
