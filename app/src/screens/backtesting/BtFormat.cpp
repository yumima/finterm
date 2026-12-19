// src/screens/backtesting/BtFormat.cpp
#include "screens/backtesting/BtFormat.h"

#include "ui/formatting/LocaleFormat.h"

#include <QCoreApplication>

#include <cmath>

namespace finterm::screens::bt {

namespace fmt = finterm::ui::formatting;

namespace {

QString bt_kit_tr(const char* text, const char* disambiguation = nullptr, int n = -1) {
    return QCoreApplication::translate("finterm::screens::bt::BtTabKit", text, disambiguation, n);
}

} // namespace

// ── Text ────────────────────────────────────────────────────────────────────

QString dash() {
    return fmt::placeholder();
}

QString pct(double fraction, int decimals, bool signed_) {
    if (!std::isfinite(fraction))
        return dash();
    return fmt::fraction_pct(fraction, decimals, signed_);
}

QString pp(double fraction_diff, int decimals) {
    if (!std::isfinite(fraction_diff))
        return dash();
    return fmt::pp(fraction_diff * 100.0, decimals, true);
}

QString ratio(double v, int decimals) {
    if (!std::isfinite(v))
        return dash();
    return fmt::number(v, decimals);
}

QString num(double v, int decimals) {
    if (!std::isfinite(v))
        return dash();
    return fmt::number(v, decimals);
}

QString money(double v, const QString& ccy, bool signed_) {
    if (!std::isfinite(v))
        return dash();
    return signed_ ? fmt::signed_money(v, ccy) : fmt::money(v, ccy);
}

QString money_compact(double v, const QString& ccy, bool signed_) {
    if (!std::isfinite(v))
        return dash();
    return signed_ ? fmt::signed_money(v, ccy, fmt::Compact::FromSettings)
                   : fmt::money(v, ccy, fmt::Compact::FromSettings);
}

QString price(double v, const QString& ccy) {
    if (!std::isfinite(v))
        return dash();
    fmt::InstrumentFmt inst;
    inst.currency = ccy;
    return fmt::price(v, inst);
}

QString quantity(double v) {
    if (!std::isfinite(v))
        return dash();
    return fmt::quantity(v, 4);
}

QString count(double v) {
    if (!std::isfinite(v) || v < 0)
        return dash();
    return fmt::number(std::round(v), 0);
}

QString bars(double v) {
    if (!std::isfinite(v) || v < 0)
        return dash();
    const int n = static_cast<int>(std::llround(v));
    return bt_kit_tr("%n bar(s)", nullptr, n);
}

QString exit_reason_text(const QString& id) {
    if (id.isEmpty())
        return dash();
    if (id == QLatin1String("signal"))
        return bt_kit_tr("Signal");
    if (id == QLatin1String("stop_loss"))
        return bt_kit_tr("Stop-loss");
    if (id == QLatin1String("take_profit"))
        return bt_kit_tr("Take-profit");
    if (id == QLatin1String("trailing_stop"))
        return bt_kit_tr("Trailing stop");
    if (id == QLatin1String("end_of_data"))
        return bt_kit_tr("End of data");
    if (id == QLatin1String("rebalance"))
        return bt_kit_tr("Rebalance");
    if (id == QLatin1String("open"))
        return bt_kit_tr("Open");
    if (id == QLatin1String("time_limit"))
        return bt_kit_tr("Time limit");
    if (id == QLatin1String("margin_call"))
        return bt_kit_tr("Margin call");
    QString s = id;
    s.replace(QLatin1Char('_'), QLatin1Char(' '));
    if (!s.isEmpty())
        s[0] = s[0].toUpper();
    return s;
}

QString date_text(const QString& iso) {
    const QString t = iso.trimmed();
    if (t.isEmpty())
        return dash();
    if (t.size() >= 19 && t.mid(11, 8) == QLatin1String("00:00:00"))
        return t.left(10);
    return t.size() >= 19 ? t.left(16) : t;
}

// ── Tones ───────────────────────────────────────────────────────────────────

const char* tone_key(Tone tone) {
    switch (tone) {
        case Tone::Pos:
            return "pos";
        case Tone::Neg:
            return "neg";
        case Tone::Warn:
            return "warn";
        case Tone::Dim:
            return "dim";
        case Tone::Accent:
            return "accent";
        case Tone::Ok:
            return "ok";
        case Tone::Danger:
            return "danger";
        case Tone::None:
            break;
    }
    return "";
}

Tone sign_tone(double v) {
    if (!std::isfinite(v) || v == 0)
        return Tone::None;
    return v > 0 ? Tone::Pos : Tone::Neg;
}

QString format_value(double v, Unit unit, const QString& ccy) {
    if (!std::isfinite(v))
        return dash();
    switch (unit) {
        case Unit::Fraction:
            return pct(v, 2, false);
        case Unit::SignedFraction:
            return pct(v, 2, true);
        case Unit::PctPoints:
            return pp(v, 1);
        case Unit::Ratio:
            return ratio(v, 2);
        case Unit::Money:
            return money_compact(v, ccy, false);
        case Unit::SignedMoney:
            return money_compact(v, ccy, true);
        case Unit::Count:
            return count(v);
        case Unit::Bars:
            return bars(v);
        case Unit::Plain:
            break;
    }
    return num(v, 2);
}

} // namespace finterm::screens::bt
