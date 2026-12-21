#pragma once
// The SCREENER tab's data: the JSON `screener_data.py scan` prints, parsed
// into plain structs, and the one place that says how each metric reads.
// Header-only and Qt-Core-only so the parse and the formatting rules are
// unit-tested without a widget (tests/screens/test_screener_model.cpp).
//
// The vendor-null rule holds here too: a metric the scan could not compute
// arrives as JSON null, and QJsonValue::toDouble() reads null as 0.0 — a
// confident zero earnings yield, a 0% ROE. num() returns nullopt instead, and
// every formatter turns nullopt into the placeholder.

#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>

namespace finterm::screens::screener {

namespace fmt = finterm::ui::formatting;

inline std::optional<double> num(const QJsonObject& o, const QString& key) {
    const QJsonValue v = o.value(key);
    if (!v.isDouble())
        return std::nullopt; // null, missing, or not a number — absent, never 0
    const double d = v.toDouble();
    return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
}

/// What the backtest measured for a strategy (see
/// plans/research/screener_research_2026-10.md). `tested == false` means no
/// backtest could be run; only `note` is meaningful then.
struct Evidence {
    bool tested = false;
    std::optional<double> excess; // per year vs the equal-weighted index, fraction
    std::optional<double> t;      // t-stat of the monthly excess
    std::optional<double> max_dd; // fraction, negative
    QVector<std::optional<double>> subperiods;
    QString from, to;                   // "2015-03": the months that held names
    std::optional<int> months_held;     // how many months held names
    std::optional<double> median_names; // the median names in one of them
    QString note;
    // trade-simulated strategies only (the Luk pullback)
    std::optional<int> trades;
    std::optional<double> win_rate, avg_R;
};

/// A strategy's rules checked on one real stock with the scan's own numbers.
struct Example {
    struct Check {
        QString rule, value;
        bool ok = false;
    };
    QString symbol;
    QVector<Check> checks;
    bool empty() const { return symbol.isEmpty(); }
};

struct Strategy {
    QString id, name, family, source, summary, rank_by;
    QString idea, use, tested;                // the thesis, how its author uses it, how the record was measured
    QString practice;                         // a paper-trading routine
    QVector<QPair<QString, QString>> reading; // books and papers: text, link
    QString rank_key;                         // the column the list is ranked by ("" = a score it does not show)
    bool rank_asc = false;                    // lowest first (volatility, P/B)
    Example pick, miss;                       // today's first pick, and the first name that missed
    QString setups_from;                      // whose setting-up list it shows ("trend_template"), or none
    QString setup_desc;                       // what that list is, in words
    QStringList rules, columns, symbols;
    Evidence evidence;
};

struct ScanResult {
    QString error;
    QString asof;                      // exchange date of the last bar
    QString fund_day;                  // fundamentals kept from that day: the scanner did not answer
    bool intraday = false;             // today's bar is still moving — not a close
    QString prices_fetched;            // "YYYY-MM-DD HH:MM ET" of the oldest price fetch used
    int stale_prices = 0;              // names served from an older cache (their download failed)
    QStringList spun_off;              // a recent spin-off: left out of the screens that read company accounts
    QStringList price_gaps;            // names with missing sessions: left out of the price screens
    QString plan_asof;                 // the completed session the pullback plans are drawn from
    int live_applied = 0;              // names whose today's bar is TradingView's quote
    int live_on_last_close = 0;        // names without a usable quote: shown at their last real close
    std::optional<int> live_delay_min; // worst delay among the quotes used; nullopt = unknown
    QString live_price_time;           // "HH:MM ET" the quoted prices are from (send time minus delay)
    QString basis;
    int universe_n = 0;
    int priced = 0;
    std::optional<double> min_mcap;
    bool has_market = false;
    bool above50 = false;
    bool above200 = false;
    QStringList subperiods;
    bool meta_only = false; // `meta`: strategies + evidence, no lists yet
    QVector<Strategy> strategies;
    QHash<QString, QJsonObject> rows;
    /// A name one rule from a screen: the rule it misses and how far it is.
    struct Setup {
        QString symbol, rule, short_rule, gap_short, gap_text;
        std::optional<double> gap;
    };
    QHash<QString, QVector<Setup>> setups; // by screen ("trend_template"), ranked
    QJsonObject setups_record;             // the measured record of those lists (and of the trap)

    const Strategy* strategy(const QString& id) const {
        for (const auto& s : strategies)
            if (s.id == id)
                return &s;
        return nullptr;
    }
};

inline QVector<double> number_list(const QJsonValue& v) {
    QVector<double> out;
    for (const auto& e : v.toArray())
        out << (e.isDouble() && std::isfinite(e.toDouble()) ? e.toDouble() : std::nan(""));
    return out;
}

inline QStringList string_list(const QJsonValue& v) {
    QStringList out;
    for (const auto& e : v.toArray())
        if (e.isString())
            out << e.toString();
    return out;
}

inline ScanResult parse_scan(const QJsonObject& root) {
    ScanResult r;
    r.error = root.value(QStringLiteral("error")).toString();
    if (!r.error.isEmpty())
        return r;
    r.asof = root.value(QStringLiteral("asof")).toString();
    r.fund_day = root.value(QStringLiteral("fund_day")).toString();
    r.intraday = root.value(QStringLiteral("intraday")).toBool();
    r.prices_fetched = root.value(QStringLiteral("prices_fetched")).toString();
    r.stale_prices = root.value(QStringLiteral("stale_prices")).toInt();
    for (const auto& s : root.value(QStringLiteral("spun_off")).toArray())
        r.spun_off << s.toString();
    for (const auto& g : root.value(QStringLiteral("price_gaps")).toArray())
        r.price_gaps << g.toString();
    r.plan_asof = root.value(QStringLiteral("plan_asof")).toString();
    const QJsonObject lb = root.value(QStringLiteral("live_bar")).toObject();
    r.live_applied = lb.value(QStringLiteral("applied")).toInt();
    r.live_on_last_close = lb.value(QStringLiteral("on_last_close")).toInt();
    if (const auto d = num(lb, QStringLiteral("delayed_min")))
        r.live_delay_min = int(*d);
    r.live_price_time = lb.value(QStringLiteral("price_time")).toString();
    r.basis = root.value(QStringLiteral("evidence_basis")).toString();
    const QJsonObject u = root.value(QStringLiteral("universe")).toObject();
    r.universe_n = u.value(QStringLiteral("n")).toInt();
    r.priced = u.value(QStringLiteral("priced")).toInt();
    r.min_mcap = num(u, QStringLiteral("min_mcap"));
    const QJsonObject m = root.value(QStringLiteral("market")).toObject();
    r.has_market = m.value(QStringLiteral("above200")).isBool();
    r.above50 = m.value(QStringLiteral("above50")).toBool();
    r.above200 = m.value(QStringLiteral("above200")).toBool();
    r.subperiods = string_list(root.value(QStringLiteral("subperiods")));
    r.meta_only = !root.contains(QStringLiteral("rows"));
    for (const auto& sv : root.value(QStringLiteral("strategies")).toArray()) {
        const QJsonObject so = sv.toObject();
        Strategy s;
        s.id = so.value(QStringLiteral("id")).toString();
        if (s.id.isEmpty())
            continue;
        s.name = so.value(QStringLiteral("name")).toString();
        s.family = so.value(QStringLiteral("family")).toString();
        s.source = so.value(QStringLiteral("source")).toString();
        s.summary = so.value(QStringLiteral("summary")).toString();
        s.rank_by = so.value(QStringLiteral("rank_by")).toString();
        s.idea = so.value(QStringLiteral("idea")).toString();
        s.use = so.value(QStringLiteral("use")).toString();
        s.tested = so.value(QStringLiteral("tested")).toString();
        for (const auto& rv : so.value(QStringLiteral("reading")).toArray()) {
            const QJsonArray pair = rv.toArray();
            if (rv.isString()) // a scan cached before the links
                s.reading.push_back({rv.toString(), QString()});
            else if (!pair.isEmpty())
                s.reading.push_back({pair.at(0).toString(), pair.at(1).toString()});
        }
        s.rank_key = so.value(QStringLiteral("rank_key")).toString();
        s.rank_asc = so.value(QStringLiteral("rank_asc")).toBool();
        s.practice = so.value(QStringLiteral("practice")).toString();
        s.setups_from = so.value(QStringLiteral("setups_from")).toString();
        s.setup_desc = so.value(QStringLiteral("setup_desc")).toString();
        const QJsonObject ex = so.value(QStringLiteral("example")).toObject();
        const auto example = [](const QJsonObject& o) {
            Example e;
            e.symbol = o.value(QStringLiteral("symbol")).toString();
            for (const auto& cv : o.value(QStringLiteral("checks")).toArray()) {
                const QJsonObject c = cv.toObject();
                e.checks.push_back({c.value(QStringLiteral("rule")).toString(),
                                    c.value(QStringLiteral("value")).toString(),
                                    c.value(QStringLiteral("ok")).toBool()});
            }
            return e;
        };
        s.pick = example(ex.value(QStringLiteral("pick")).toObject());
        s.miss = example(ex.value(QStringLiteral("miss")).toObject());
        s.rules = string_list(so.value(QStringLiteral("rules")));
        s.columns = string_list(so.value(QStringLiteral("columns")));
        s.symbols = string_list(so.value(QStringLiteral("symbols")));
        const QJsonObject eo = so.value(QStringLiteral("evidence")).toObject();
        s.evidence.tested = eo.value(QStringLiteral("tested")).toBool();
        s.evidence.excess = num(eo, QStringLiteral("excess"));
        s.evidence.t = num(eo, QStringLiteral("t"));
        s.evidence.max_dd = num(eo, QStringLiteral("max_dd"));
        s.evidence.from = eo.value(QStringLiteral("from")).toString();
        s.evidence.to = eo.value(QStringLiteral("to")).toString();
        if (const auto m = num(eo, QStringLiteral("months_held")))
            s.evidence.months_held = int(*m);
        s.evidence.median_names = num(eo, QStringLiteral("median_names"));
        for (const auto& x : eo.value(QStringLiteral("subperiods")).toArray()) {
            const double d = x.toDouble(std::nan(""));
            s.evidence.subperiods << (x.isDouble() && std::isfinite(d) ? std::optional<double>(d) : std::nullopt);
        }
        s.evidence.note = eo.value(QStringLiteral("note")).toString();
        if (const auto n = num(eo, QStringLiteral("trades")))
            s.evidence.trades = int(*n);
        s.evidence.win_rate = num(eo, QStringLiteral("win_rate"));
        s.evidence.avg_R = num(eo, QStringLiteral("avg_R"));
        r.strategies << s;
    }
    const QJsonObject rows = root.value(QStringLiteral("rows")).toObject();
    for (auto it = rows.begin(); it != rows.end(); ++it)
        r.rows.insert(it.key(), it.value().toObject());
    r.setups_record = root.value(QStringLiteral("setups_record")).toObject();
    const QJsonObject su = root.value(QStringLiteral("setups")).toObject();
    for (auto it = su.begin(); it != su.end(); ++it) {
        QVector<ScanResult::Setup> list;
        for (const auto& v : it.value().toArray()) {
            const QJsonObject o = v.toObject();
            const QString sym = o.value(QStringLiteral("symbol")).toString();
            if (!sym.isEmpty())
                list.push_back({sym, o.value(QStringLiteral("rule")).toString(),
                                o.value(QStringLiteral("short")).toString(),
                                o.value(QStringLiteral("gap_short")).toString(),
                                o.value(QStringLiteral("gap_text")).toString(), num(o, QStringLiteral("gap"))});
        }
        r.setups.insert(it.key(), list);
    }
    return r;
}

// ── How each metric reads ────────────────────────────────────────────────────

enum class Kind {
    Pct,        // fraction -> "12.3%"
    PctSigned,  // fraction -> "+12.3%", green/red
    Ratio,      // plain multiple -> "14.2"
    Ratio2,     // a ratio held to a floor ("at least 2") -> "1.99" for 1.996: rounded DOWN, never shown as reaching it
    PctUp,      // a share held to a ceiling ("at most 25%") -> "25.1%" for 25.01%: rounded UP, never shown as within it
    Int,        // "87"
    Percentile, // 0..1 -> "93"
    Money,      // "$123.45"
    Compact,    // "$4.2B"
};

struct ColumnDef {
    const char* key;
    const char* header;
    Kind kind;
    const char* tip;
};

inline const QVector<ColumnDef>& column_defs() {
    static const QVector<ColumnDef> defs = {
        {"price", "Price", Kind::Money, "Last price — live while the market trades"},
        {"chg_1d", "1D", Kind::PctSigned, "Change on the current (or last) session — live"},
        {"mcap", "Mkt cap", Kind::Compact, "Market capitalisation"},
        {"rs", "RS", Kind::Int,
         "Relative-strength rating 1-99: percentile within this universe of the last four quarters' returns, "
         "weighted 40/20/20/20 as William O'Neil + Co. publishes (not IBD's own rating)"},
        {"off_high", "Off high", Kind::PctSigned, "Distance below the 52-week closing high"},
        {"above_low", "Above low", Kind::Pct, "Distance above the 52-week closing low"},
        {"r1m", "1M", Kind::PctSigned, "Return, 21 sessions"},
        {"r3m", "3M", Kind::PctSigned, "Return, 63 sessions"},
        {"r6m", "6M", Kind::PctSigned, "Return, 126 sessions"},
        {"r12m", "12M", Kind::PctSigned, "Return, 252 sessions"},
        {"mom12_1", "12-1", Kind::PctSigned, "Return from 12 months ago to 1 month ago"},
        {"adr20", "ADR%", Kind::Pct, "Average daily range (high/low − 1), 20 sessions"},
        {"vol252", "Vol 1Y", Kind::Pct, "Annualised volatility of daily returns, past year"},
        {"dollar_vol50", "$Vol 50D", Kind::Compact, "Average daily dollar volume, 50 sessions"},
        {"eps_growth_q", "EPS Q y/y", Kind::PctSigned, "Latest-quarter diluted EPS vs a year earlier"},
        {"eps_growth_fy", "EPS FY y/y", Kind::PctSigned, "Fiscal-year diluted EPS growth"},
        {"rev_growth", "Rev y/y", Kind::PctSigned, "Revenue growth, trailing twelve months"},
        {"roe", "ROE", Kind::Pct, "Return on equity"},
        {"roic", "ROIC", Kind::Pct, "Return on invested capital: net income ÷ (debt + equity), TradingView's"},
        {"roc", "ROC", Kind::Pct,
         "Greenblatt's return on capital: EBIT ÷ (net working capital + net fixed assets) — the Magic Formula's"},
        {"gross_margin", "Gross mgn", Kind::Pct, "Gross margin, trailing twelve months"},
        {"gpa", "GP/Assets", Kind::Pct, "Gross profit ÷ total assets (Novy-Marx)"},
        {"mos", "Margin", Kind::PctSigned,
         "Margin of safety: how far the market value is below the estimated value (an estimate: it moves a lot with "
         "growth and the discount rate)"},
        {"fair_value", "Est. value", Kind::Money,
         "Estimated value a share: owner earnings grown at 0-8% for ten years, then 3%, discounted at 10%"},
        {"owner_yield", "Owner yld", Kind::Pct,
         "Owner earnings ÷ market cap; owner earnings = the lower of 3-year average free cash flow and net income"},
        {"ni_growth", "Earn. 10Y", Kind::PctSigned,
         "Earnings growth a year: first three of the last ten fiscal years, averaged, to the last three"},
        {"debt_years", "Debt/earn.", Kind::Ratio, "Total debt ÷ 3-year average net income, in years"},
        {"lynch_ratio", "Lynch", Kind::Ratio2,
         "Peter Lynch's (earnings growth % + dividend yield %) ÷ P/E: under 1 poor, 1.5 okay, 2 or better wanted"},
        {"lynch_value", "Lynch val.", Kind::Money,
         "The price at which the P/E equals the 5-year earnings growth rate (Lynch: 'fairly priced'), the P/E at "
         "most 25"},
        {"lynch_line", "15× earn.", Kind::Money,
         "Lynch's earnings line: 15 × the last twelve months' earnings a share"},
        {"lynch_growth", "Earn. 5Y", Kind::PctSigned,
         "Net income growth a year, last fiscal year against five years before"},
        {"lynch_pe", "P/E (cap)", Kind::Ratio,
         "Market cap ÷ net income, last twelve months: the P/E in the Lynch ratio"},
        {"debt_cap", "Debt/cap.", Kind::PctUp,
         "Total debt ÷ (debt + shareholders' equity), latest quarter; Lynch's normal is 25% debt, 75% equity"},
        {"earnings_yield", "EBIT/EV", Kind::Pct, "Earnings yield: EBIT ÷ enterprise value"},
        {"pe", "P/E", Kind::Ratio, "Price ÷ earnings, trailing"},
        {"pb", "P/B", Kind::Ratio, "Price ÷ book value"},
        {"ps", "P/S", Kind::Ratio, "Price ÷ sales"},
        {"ev_ebitda", "EV/EBITDA", Kind::Ratio, "Enterprise value ÷ EBITDA"},
        {"piotroski", "F-score", Kind::Int, "Piotroski F-score 0-9, on the last fiscal year's statements"},
        {"div_yield", "Div yld", Kind::Pct, "Dividend yield"},
        {"shareholder_yield", "Sh. yield", Kind::Pct, "Dividend yield + buyback yield"},
        {"entry", "Entry", Kind::Money,
         "Buy stop at the high of the plan's session — the last COMPLETED one (his trigger is intraday)"},
        {"stop", "Stop", Kind::Money, "Below the 3-session pullback low, 1-3% under the entry"},
        {"risk_pct", "Risk", Kind::Pct, "Entry-to-stop distance: 1R"},
        {"target3", "3R", Kind::Money, "First partial: a third at entry + 3R"},
        {"target5", "5R", Kind::Money, "Second partial: a third at entry + 5R"},
        {"group_rs", "Group RS", Kind::Int,
         "Industry strength 1-99: the industry's median RS, ranked across industries (3+ names)"},
        {"group_leaders", "Grp lead", Kind::Int, "Names in the same industry with RS >= 80 (a 'hot theme')"},
        {"screens", "Screens", Kind::Int, "How many of the screens pick this stock"},
        {"value_score", "Value pctl", Kind::Percentile,
         "Average percentile of E/P, B/P, S/P, CFO/P, EBIT/EV, shareholder yield (100 = cheapest)"},
    };
    return defs;
}

inline const ColumnDef* column_def(const QString& key) {
    for (const auto& d : column_defs())
        if (key == QLatin1String(d.key))
            return &d;
    return nullptr;
}

inline QString format_value(Kind k, const std::optional<double>& v) {
    if (!v)
        return fmt::placeholder();
    switch (k) {
        case Kind::Pct:
            return fmt::format_percent(*v * 100.0, 1);
        case Kind::PctSigned:
            return fmt::format_percent(*v * 100.0, 1, true);
        case Kind::Ratio:
            return QString::number(*v, 'f', 1);
        case Kind::Ratio2: // snapped first: 1.15 * 100 is 114.99999999999999
            return QString::number(std::floor(std::round(*v * 1e8) / 1e6) / 100.0, 'f', 2);
        case Kind::PctUp:
            return fmt::format_percent(std::ceil(std::round(*v * 1e9) / 1e6) / 10.0, 1);
        case Kind::Int:
            return QString::number(qRound64(*v));
        case Kind::Percentile:
            return QString::number(qRound64(*v * 100.0));
        case Kind::Money:
            return fmt::format_money(*v);
        case Kind::Compact:
            return fmt::format_money(*v, QStringLiteral("USD"), true);
    }
    return fmt::placeholder();
}

/// Only signed quantities are coloured: a 30% ROE is not "good news green".
inline QString colour_for(Kind k, const std::optional<double>& v) {
    if (!v || k != Kind::PctSigned)
        return {};
    if (*v > 0)
        return ui::colors::GREEN();
    if (*v < 0)
        return ui::colors::RED();
    return {};
}

/// Shares for a trade risking `risk_frac` of `account` between entry and stop.
/// nullopt when the plan is incomplete or the stop is not below the entry.
inline std::optional<double> position_shares(double account, double risk_frac, const std::optional<double>& entry,
                                             const std::optional<double>& stop) {
    if (!entry || !stop || !(account > 0) || !(risk_frac > 0) || !(*entry > *stop))
        return std::nullopt;
    return std::floor(account * risk_frac / (*entry - *stop));
}

/// Names picked by several screens, most-picked first. RS Leaders is a subset
/// of the Trend Template by construction, so a name in both counts once.
struct OverviewRow {
    QString symbol;
    QStringList by; // strategy names
};

inline QVector<OverviewRow> overview(const ScanResult& r, int min_screens = 2) {
    QHash<QString, QStringList> by;
    for (const auto& s : r.strategies) {
        if (s.id == QLatin1String("rs_leaders"))
            continue; // nested in trend_template
        for (const auto& sym : s.symbols)
            by[sym] << s.name;
    }
    QVector<OverviewRow> out;
    for (auto it = by.begin(); it != by.end(); ++it)
        if (it.value().size() >= min_screens)
            out.push_back({it.key(), it.value()});
    std::sort(out.begin(), out.end(), [&](const OverviewRow& a, const OverviewRow& b) {
        if (a.by.size() != b.by.size())
            return a.by.size() > b.by.size();
        const double ra = num(r.rows.value(a.symbol), QStringLiteral("rs")).value_or(-1);
        const double rb = num(r.rows.value(b.symbol), QStringLiteral("rs")).value_or(-1);
        if (ra != rb)
            return ra > rb;
        return a.symbol < b.symbol;
    });
    return out;
}

} // namespace finterm::screens::screener
