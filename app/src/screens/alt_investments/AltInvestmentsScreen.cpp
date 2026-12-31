#include "screens/alt_investments/AltInvestmentsScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "services/python_cli/PythonCliService.h"
#include "storage/cache/CacheManager.h"
#include "ui/theme/Theme.h"

#include <QDoubleValidator>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QShowEvent>
#include <QSplitter>

// ── Stylesheet ───────────────────────────────────────────────────────────────

namespace {
using namespace finterm::ui;

static const QString kStyle =
    QStringLiteral("#altScreen { background: %1; }"

                   "#altHeader { background: %2; border-bottom: 2px solid %3; padding: 0 16px; }"
                   "#altHeaderTitle { color: %4; font-size: 13px; font-weight: 700; background: transparent; }"
                   "#altHeaderSub   { color: %5; font-size: 9px; letter-spacing: 0.8px; background: transparent; }"
                   "#altHeaderBadge { color: %6; font-size: 8px; font-weight: 700; letter-spacing: 0.5px;"
                   "  background: rgba(22,163,74,0.18); border: 1px solid rgba(22,163,74,0.4); padding: 2px 8px; }"

                   "#altLeftPanel { background: %7; border-right: 1px solid %8; }"
                   "#altLeftTitle  { color: %5; font-size: 9px; font-weight: 700; letter-spacing: 0.8px;"
                   "  background: %2; padding: 8px 12px; border-bottom: 1px solid %8; }"
                   "#altCatBtn { background:%19; border:1px solid %20; border-radius:3px; color: %14; "
                   "  text-align: left; font-size: 11px; padding: 9px 14px; }"
                   "#altCatBtn:hover { background:%17; border-color:%18; color: %4; }"
                   "#altCatBtn[active=\"true\"] { background:%21; color:%22; border-color:%22; font-weight: 700;"
                   "    padding-left: 11px; }"

                   "#altCenterPanel { background: %1; }"
                   "#altCenterTitleBar { background: %2; border-bottom: 1px solid %8; }"
                   "#altCenterTitle { color: %4; font-size: 12px; font-weight: 700; background: transparent; }"
                   "#altCenterDesc  { color: %5; font-size: 10px; background: transparent; }"
                   "#altComboLabel  { color: %5; font-size: 9px; font-weight: 700;"
                   "  letter-spacing: 0.5px; background: transparent; }"

                   "#altFormPanel  { background: %7; border: 1px solid %8; }"
                   "#altFormHeader { background: %2; border-bottom: 1px solid %8; padding: 0 12px; }"
                   "#altFormTitle  { color: %4; font-size: 10px; font-weight: 700; background: transparent; }"
                   "#altFieldLabel { color: %5; font-size: 9px; font-weight: 700;"
                   "  letter-spacing: 0.5px; background: transparent; }"

                   "QLineEdit { background: %1; color: %4; border: 1px solid %8;"
                   "  padding: 5px 8px; font-size: 11px; }"
                   "QLineEdit:focus { border-color: %9; }"
                   "QDoubleSpinBox { background: %1; color: %4; border: 1px solid %8;"
                   "  padding: 5px 8px; font-size: 11px; }"
                   "QDoubleSpinBox:focus { border-color: %9; }"
                   "QDoubleSpinBox::up-button, QDoubleSpinBox::down-button { width: 0; }"
                   "QComboBox { background: %1; color: %4; border: 1px solid %8;"
                   "  padding: 5px 8px; font-size: 11px; }"
                   "QComboBox::drop-down { border: none; width: 18px; }"
                   "QComboBox QAbstractItemView { background: %2; color: %4; border: 1px solid %8;"
                   "  selection-background-color: %3; selection-color: %1; outline: none; }"

                   "#altAnalyzeBtn { background: %3; color: %1; border: none; padding: 7px 20px;"
                   "  font-size: 10px; font-weight: 700; letter-spacing: 0.5px; }"
                   "#altAnalyzeBtn:hover    { background: #FF8800; }"
                   "#altAnalyzeBtn:disabled { background: %16; color: %10; }"

                   "#altRightPanel { background: %7; border-left: 1px solid %8; }"
                   "#altRightTitle { color: %5; font-size: 9px; font-weight: 700; letter-spacing: 0.8px;"
                   "  background: %2; padding: 8px 12px; border-bottom: 1px solid %8; }"
                   "#altVerdictBadge  { font-size: 11px; font-weight: 700; padding: 4px 14px;"
                   "  letter-spacing: 0.5px; }"
                   "#altVerdictRating { color: %11; font-size: 14px; font-weight: 700; background: transparent; }"
                   "#altVerdictRec    { color: %4; font-size: 10px; background: transparent; }"

                   "#altMetricRow     { background: transparent; border-bottom: 1px solid %8; }"
                   "#altMetricKey     { color: %5; font-size: 10px; background: transparent; }"
                   "#altMetricVal     { color: %11; font-size: 10px; font-weight: 700; background: transparent; }"
                   "#altMetricSection { color: %13; font-size: 9px; font-weight: 700; letter-spacing: 0.8px;"
                   "  background: %2; padding: 4px 10px; border-top: 1px solid %8;%15 }"
                   "#altMetricBullet    { color: %5;  font-size: 10px; background: transparent; }"
                   "#altMetricBulletVal { color: %4;  font-size: 10px; background: transparent; }"
                   "#altMetricWarn      { color: #FFD700; font-size: 10px; background: transparent; }"
                   "#altMetricGood      { color: %6;  font-size: 10px; background: transparent; }"
                   "#altMetricBad       { color: %12; font-size: 10px; background: transparent; }"

                   "#altStatusBar  { background: %2; border-top: 1px solid %8; }"
                   "#altStatusText { color: %5; font-size: 9px; background: transparent; }"
                   "#altStatusHigh { color: %11; font-size: 9px; background: transparent; }"

                   "QSplitter::handle { background: %8; }"
                   "QScrollBar:vertical { background: %1; width: 5px; border: none; }"
                   "QScrollBar::handle:vertical { background: %8; min-height: 20px; }"
                   "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
                   "QScrollBar:horizontal { height: 0; }")
        .arg(colors::BG_BASE())        // %1
        .arg(colors::BG_RAISED())      // %2
        .arg(colors::AMBER())          // %3
        .arg(colors::TEXT_PRIMARY())   // %4
        .arg(colors::TEXT_SECONDARY()) // %5
        .arg(colors::POSITIVE())       // %6
        .arg(colors::BG_SURFACE())     // %7
        .arg(colors::BORDER_DIM())     // %8
        .arg(colors::BORDER_BRIGHT())      // %10
        .arg(colors::TEXT_DIM())       // %12
        .arg(colors::CYAN())           // %13
        .arg(colors::NEGATIVE()).arg(finterm::ui::colors::TEXT_PRIMARY()).arg(colors::TEXT_ACTION()).arg(finterm::ui::colors::HEADING_MARK).arg(finterm::ui::colors::BG_RAISED()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
        .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION())
        .arg(finterm::ui::colors::ACCENT_BG()).arg(finterm::ui::colors::AMBER())       // %14
    ;
} // namespace

namespace finterm::screens {

using namespace finterm::ui;

// ── Field factory helpers ────────────────────────────────────────────────────

// Forms start EMPTY: no prefilled prices, rates or asset names. Every numeric
// field is required and the analysis refuses to run until the user enters it,
// so results are never computed from values the user didn't supply.
static AltField text_field(const QString& key, const QString& label) {
    AltField f;
    f.key = key;
    f.label = label;
    f.type = AltField::Text;
    return f;
}

static AltField spin_field(const QString& key, const QString& label, double min_v, double max_v, int dec = 2,
                           const QString& pfx = "", const QString& sfx = "", bool div100 = false) {
    AltField f;
    f.key = key;
    f.label = label;
    f.type = AltField::Spin;
    f.min_val = min_v;
    f.max_val = max_v;
    f.decimals = dec;
    f.prefix = pfx;
    f.suffix = sfx;
    f.divide_100 = div100;
    return f;
}

static AltField combo_field(const QString& key, const QString& label, const QString& items) {
    AltField f;
    f.key = key;
    f.label = label;
    f.type = AltField::Combo;
    f.combo_items = items;
    return f;
}

// Numeric input that starts empty. Placeholder states the unit/range only —
// never an example value — so nothing on screen looks like a real quote.
static QLineEdit* make_numeric_edit(const AltField& field, QWidget* parent) {
    auto* le = new QLineEdit(parent);
    auto* v = new QDoubleValidator(field.min_val, field.max_val, field.decimals, le);
    v->setNotation(QDoubleValidator::StandardNotation);
    v->setLocale(QLocale::c());
    le->setValidator(v);
    QString unit = field.prefix;
    if (!field.suffix.isEmpty())
        unit += (unit.isEmpty() ? "" : " ") + field.suffix;
    le->setPlaceholderText(unit.isEmpty() ? QStringLiteral("enter value")
                                          : QStringLiteral("enter value (%1)").arg(unit));
    return le;
}

// ── Category definitions ─────────────────────────────────────────────────────

static QList<AltCategory> build_categories() {
    return {
        {"bonds",
         "Bonds & Fixed Income",
         "#3B82F6",
         "B",
         {
             {"high-yield", "High-Yield Bonds", "Spread analysis, default probability, equity-like behavior"},
             {"em-bonds", "Emerging Market Bonds", "Yield spread, sovereign default risk, currency risk"},
             {"convertible-bonds", "Convertible Bonds", "Conversion premium, bond floor, upside participation"},
             {"preferred-stocks", "Preferred Stocks", "Current yield, call risk, dividend safety analysis"},
         }},
        {"real_estate",
         "Real Estate",
         "#8B5CF6",
         "RE",
         {
             {"real-estate", "Direct Property / REIT", "NOI, cap rate, DCF valuation, financing analysis"},
         }},
        {"hedge_funds",
         "Hedge Funds",
         "#EAB308",
         "HF",
         {
             {"hedge-funds", "Long/Short Equity", "Strategy metrics, fee impact, liquidity risk"},
             {"managed-futures", "Managed Futures / CTA", "Fee drag, trend following, crisis alpha analysis"},
             {"market-neutral", "Market Neutral", "Beta neutrality, factor exposure, leverage risk"},
         }},
        {"commodities",
         "Commodities",
         "#F97316",
         "C",
         {
             {"natural-resources", "Natural Resources", "Futures basis, contango/backwardation, roll yield"},
             {"pme", "Precious Metals Equities", "Correlation to metals, inflation hedge, drawdowns"},
         }},
        {"private_capital",
         "Private Capital",
         "#EC4899",
         "PE",
         {
             {"private-capital", "Private Equity / Venture Capital", "IRR, MOIC, DPI, RVPI, J-curve, fee drag"},
         }},
        {"annuities",
         "Annuities",
         "#22C55E",
         "AN",
         {
             {"annuities", "Fixed Annuity", "Payout analysis, breakeven years, inflation erosion"},
             {"variable-annuities", "Variable Annuity", "Total fee drag, tax deferral myth, vs. alternatives"},
             {"eia", "Equity-Indexed Annuity", "Crediting rate, upside cap limitations, surrender charges"},
             {"inflation-annuity", "Inflation-Indexed Annuity",
              "vs. fixed annuity, vs. TIPS ladder, longevity break-even"},
         }},
        {"structured",
         "Structured Products",
         "#06B6D4",
         "SP",
         {
             {"structured-products", "Structured Notes", "Complexity score, hidden costs, issuer credit risk"},
             {"leveraged-funds", "Leveraged ETFs (2x/3x)", "Volatility decay, path-dependency, holding cost"},
         }},
        {"inflation",
         "Inflation Protected",
         "#FB923C",
         "IP",
         {
             {"tips", "TIPS — Inflation-Linked Treasuries", "Real yield, inflation scenarios, tax efficiency"},
             {"ibonds", "I-Bonds — Series I Savings Bonds", "Composite rate, early redemption penalty, vs. TIPS"},
             {"stable-value", "Stable Value Funds", "Market-to-book ratio, crediting rate, wrap contract risk"},
         }},
        {"strategies",
         "Strategies & Analysis",
         "#67E8F9",
         "ST",
         {
             {"covered-calls", "Covered Call Strategy", "Tax consequences, opportunity cost, premium income"},
             {"sri", "SRI / ESG Funds", "Performance vs. benchmark, screening costs, approaches"},
             {"asset-location", "Tax-Efficient Asset Location",
              "Optimal account placement, muni bonds, annual tax drag"},
         }},
        {"crypto",
         "Digital Assets",
         "#F87171",
         "DA",
         {
             {"digital-assets", "Cryptocurrency", "Fundamental metrics, NVT ratio, market cap analysis"},
         }},
    };
}

// ── Per-analyzer form fields ─────────────────────────────────────────────────

static QList<AltField> fields_for(const QString& id) {
    if (id == "high-yield")
        return {
            text_field("name", "BOND NAME"),
            spin_field("face_value", "FACE VALUE ($)", 100, 1e9, 0, "$"),
            spin_field("current_market_value", "MARKET PRICE ($)", 1, 1e9, 2, "$"),
            spin_field("coupon_rate", "COUPON RATE (%)", 0, 30, 2, "", "%", true),
            spin_field("maturity_years", "MATURITY (years)", 0.5, 30, 1),
            spin_field("treasury_yield", "BENCHMARK TREASURY YIELD (%)", 0, 30, 2, "", "%", true),
            combo_field("credit_rating", "CREDIT RATING", "BB|B|CCC|BB+|BB-|B+|B-|CCC+"),
        };
    if (id == "em-bonds")
        return {
            text_field("name", "BOND NAME"),
            spin_field("face_value", "FACE VALUE ($)", 100, 1e9, 0, "$"),
            spin_field("current_market_value", "MARKET PRICE ($)", 100, 1e9, 2, "$"),
            spin_field("coupon_rate", "COUPON RATE (%)", 0, 25, 2, "", "%", true),
            spin_field("maturity_years", "MATURITY (years)", 0.5, 30, 1),
            spin_field("credit_spread", "CREDIT SPREAD (%)", 0, 20, 2, "", "%", true),
        };
    if (id == "convertible-bonds")
        return {
            text_field("name", "BOND NAME"),
            spin_field("face_value", "FACE VALUE ($)", 100, 1e9, 0, "$"),
            spin_field("current_market_value", "MARKET PRICE ($)", 1, 1e9, 2, "$"),
            spin_field("coupon_rate", "COUPON RATE (%)", 0, 15, 2, "", "%", true),
            spin_field("maturity_years", "MATURITY (years)", 0.5, 30, 1),
            spin_field("stock_price", "STOCK PRICE ($)", 1, 1e6, 2, "$"),
            spin_field("conversion_ratio", "CONVERSION RATIO", 1, 1e4, 2),
        };
    if (id == "preferred-stocks")
        return {
            text_field("name", "SECURITY NAME"),
            spin_field("par_value", "PAR VALUE ($)", 1, 1e4, 2, "$"),
            spin_field("current_price", "MARKET PRICE ($)", 1, 1e4, 2, "$"),
            spin_field("dividend_rate", "DIVIDEND RATE (%)", 0, 20, 2, "", "%", true),
        };
    if (id == "real-estate")
        return {
            text_field("name", "PROPERTY NAME"),
            spin_field("acquisition_price", "PURCHASE PRICE ($)", 1000, 1e12, 0, "$"),
            spin_field("gross_rental_income", "GROSS INCOME ($/yr)", 0, 1e9, 0, "$"),
            spin_field("vacancy_rate", "VACANCY RATE (%)", 0, 100, 1, "", "%", true),
            spin_field("operating_expenses", "OPER. EXPENSES ($/yr)", 0, 1e9, 0, "$"),
            spin_field("loan_amount", "LOAN AMOUNT ($)", 0, 1e12, 0, "$"),
            spin_field("interest_rate", "MORTGAGE RATE (%)", 0, 30, 2, "", "%", true),
            spin_field("loan_term", "LOAN TERM (years)", 5, 50, 0),
        };
    if (id == "hedge-funds")
        return {
            text_field("name", "FUND NAME"),
            spin_field("management_fee", "MGMT FEE (%)", 0, 10, 2, "", "%", true),
            spin_field("performance_fee", "PERF FEE (%)", 0, 50, 1, "", "%", true),
            spin_field("hurdle_rate", "HURDLE RATE (%)", 0, 20, 2, "", "%", true),
            combo_field("strategy_type", "STRATEGY",
                        "equity_long_short|global_macro|event_driven|relative_value|multi_strategy"),
        };
    if (id == "managed-futures")
        return {
            text_field("name", "FUND NAME"),
            spin_field("management_fee", "MGMT FEE (%)", 0, 10, 2, "", "%", true),
            spin_field("performance_fee", "PERF FEE (%)", 0, 50, 1, "", "%", true),
            spin_field("gross_return", "GROSS RETURN (%)", -50, 100, 2, "", "%", true),
        };
    if (id == "market-neutral")
        return {
            text_field("name", "FUND NAME"),
            spin_field("long_exposure", "LONG EXPOSURE (x NAV)", 0, 10, 2),
            spin_field("short_exposure", "SHORT EXPOSURE (x NAV)", 0, 10, 2),
            spin_field("management_fee", "MGMT FEE (%)", 0, 10, 2, "", "%", true),
            spin_field("performance_fee", "PERF FEE (%)", 0, 50, 1, "", "%", true),
        };
    if (id == "natural-resources")
        return {
            text_field("name", "COMMODITY NAME"),
            spin_field("spot_price", "SPOT PRICE ($)", 0, 1e6, 2, "$"),
            spin_field("three_month_futures", "3M FUTURES ($)", 0, 1e6, 2, "$"),
            combo_field("sector", "SECTOR", "energy|metals|agriculture|livestock"),
        };
    if (id == "pme")
        return {
            text_field("name", "FUND NAME"),
        };
    if (id == "private-capital")
        return {
            text_field("name", "FUND NAME"),
            spin_field("management_fee", "MGMT FEE (%)", 0, 10, 2, "", "%", true),
            spin_field("performance_fee", "CARRIED INT (%)", 0, 40, 1, "", "%", true),
            spin_field("hurdle_rate", "HURDLE RATE (%)", 0, 20, 2, "", "%", true),
        };
    if (id == "annuities")
        return {
            text_field("name", "ANNUITY NAME"),
            spin_field("acquisition_price", "PREMIUM ($)", 1000, 1e9, 0, "$"),
            spin_field("annuity_rate", "ANNUAL PAYOUT RATE (%)", 0.1, 20, 2, "", "%", true),
            spin_field("payout_years", "PAYOUT TERM (years)", 5, 50, 0),
        };
    if (id == "variable-annuities")
        return {
            text_field("name", "ANNUITY NAME"),
            spin_field("premium", "PREMIUM ($)", 1000, 1e9, 0, "$"),
            spin_field("me_fee", "M&E FEE (%)", 0, 5, 2, "", "%", true),
            spin_field("investment_fee", "INVESTMENT FEE (%)", 0, 5, 2, "", "%", true),
            spin_field("admin_fee", "ADMIN FEE (%)", 0, 3, 2, "", "%", true),
            spin_field("surrender_period", "SURRENDER PERIOD (yrs)", 0, 20, 0),
        };
    if (id == "eia")
        return {
            text_field("name", "PRODUCT NAME"),
            spin_field("index_return", "INDEX RETURN (%)", -50, 100, 2, "", "%", true),
            spin_field("participation_rate", "PARTICIPATION (%)", 10, 100, 1, "", "%", true),
            spin_field("cap_rate", "CAP RATE (%)", 0, 50, 2, "", "%", true),
            spin_field("floor_rate", "FLOOR RATE (%)", -10, 10, 2, "", "%", true),
        };
    if (id == "inflation-annuity")
        return {
            text_field("name", "ANNUITY NAME"),
            spin_field("real_payout_rate", "REAL PAYOUT RATE (%)", 0, 15, 2, "", "%", true),
            spin_field("inflation_rate", "ASSUMED INFLATION (%)", 0, 15, 2, "", "%", true),
            spin_field("payout_years", "PAYOUT TERM (years)", 5, 50, 0),
            spin_field("fixed_payout_rate", "FIXED ALT RATE (%)", 0, 15, 2, "", "%", true),
        };
    if (id == "structured-products")
        return {
            text_field("name", "PRODUCT NAME"),
            spin_field("principal", "PRINCIPAL ($)", 1000, 1e9, 0, "$"),
            spin_field("participation_rate", "PARTICIPATION (%)", 10, 100, 1, "", "%", true),
            spin_field("cap_rate", "UPSIDE CAP (%)", 0, 100, 1, "", "%", true),
            spin_field("maturity_years", "MATURITY (years)", 1, 30, 0),
        };
    if (id == "leveraged-funds")
        return {
            text_field("name", "FUND NAME"),
            spin_field("leverage_ratio", "LEVERAGE RATIO", 2.0, 4.0, 1),
        };
    if (id == "tips")
        return {
            text_field("name", "SECURITY NAME"),
            spin_field("face_value", "FACE VALUE ($)", 1000, 1e9, 0, "$"),
            spin_field("current_market_value", "MARKET PRICE ($)", 1000, 1e9, 2, "$"),
            spin_field("coupon_rate", "REAL COUPON (%)", 0, 10, 2, "", "%", true),
            spin_field("maturity_years", "MATURITY (years)", 1, 30, 1),
        };
    if (id == "ibonds")
        return {
            text_field("name", "BOND NAME"),
            spin_field("purchase_price", "PURCHASE PRICE ($)", 25, 10000, 0, "$"),
            spin_field("fixed_rate", "FIXED RATE (%)", 0, 5, 2, "", "%", true),
            // Composite = fixed + 2×semiannual + fixed×semiannual: TreasuryDirect
            // publishes this semiannual CPI-U rate (not the annual rate).
            spin_field("inflation_rate", "SEMIANNUAL CPI-U INFLATION (%)", 0, 20, 2, "", "%", true),
        };
    if (id == "stable-value")
        return {
            text_field("name", "FUND NAME"),
            spin_field("acquisition_price", "BOOK VALUE ($)", 1000, 1e9, 0, "$"),
            spin_field("current_market_value", "MARKET VALUE ($)", 1000, 1e9, 0, "$"),
            spin_field("crediting_rate", "CREDITING RATE (%)", 0, 15, 2, "", "%", true),
        };
    if (id == "covered-calls")
        return {
            text_field("name", "POSITION NAME"),
            spin_field("stock_price", "STOCK PRICE ($)", 1, 1e6, 2, "$"),
            spin_field("strike_price", "STRIKE PRICE ($)", 1, 1e6, 2, "$"),
            spin_field("option_premium", "PREMIUM / SHARE ($)", 0, 1e4, 2, "$"),
            spin_field("shares_owned", "SHARES", 1, 1e6, 0),
            spin_field("holding_period_days", "HOLDING DAYS", 1, 3650, 0),
        };
    if (id == "sri")
        return {
            text_field("name", "FUND NAME"),
            spin_field("fund_return", "SRI FUND RETURN (%)", -30, 100, 2, "", "%", true),
            spin_field("benchmark_return", "BENCHMARK RETURN (%)", -30, 100, 2, "", "%", true),
            spin_field("expense_ratio", "EXPENSE RATIO (%)", 0, 5, 2, "", "%", true),
            spin_field("time_period_years", "TIME PERIOD (years)", 1, 50, 0),
        };
    if (id == "asset-location")
        return {
            text_field("name", "ASSET NAME"),
            combo_field("asset_class", "ASSET CLASS",
                        "reits|high_yield_bonds|stocks|municipal_bonds|tips|commodities|cash"),
            spin_field("tax_bracket", "TAX BRACKET (%)", 10, 45, 1, "", "%", true),
        };
    if (id == "digital-assets")
        return {
            text_field("name", "ASSET NAME"),
            spin_field("market_cap", "MARKET CAP ($B)", 0, 1e6, 3, "$", "B"),
            spin_field("trading_volume_24h", "24H VOLUME ($B)", 0, 1e6, 3, "$", "B"),
            spin_field("circulating_supply", "CIRC. SUPPLY (M)", 0, 1e6, 3, "", "M"),
            spin_field("total_supply", "TOTAL / MAX SUPPLY (M)", 0, 1e6, 3, "", "M"),
        };
    return {text_field("name", "NAME")};
}

// ── Constructor ──────────────────────────────────────────────────────────────

AltInvestmentsScreen::AltInvestmentsScreen(QWidget* parent) : QWidget(parent) {
    setObjectName("altScreen");
    setStyleSheet(kStyle);
    categories_ = build_categories();
    setup_ui();
    LOG_INFO("AltInvestments", "Screen constructed");
}

void AltInvestmentsScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
}
void AltInvestmentsScreen::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
}

// ── UI Setup ─────────────────────────────────────────────────────────────────

void AltInvestmentsScreen::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(create_header());

    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->setHandleWidth(1);

    auto* left = create_left_panel();
    left->setMinimumWidth(170);
    left->setMaximumWidth(210);

    auto* center = create_center_panel();

    auto* right = create_right_panel();
    right->setMinimumWidth(300);
    right->setMaximumWidth(420);

    splitter->addWidget(left);
    splitter->addWidget(center);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({190, 550, 380});

    root->addWidget(splitter, 1);
    root->addWidget(create_status_bar());

    on_category_changed(0);
}

QWidget* AltInvestmentsScreen::create_header() {
    auto* bar = new QWidget(this);
    bar->setObjectName("altHeader");
    bar->setFixedHeight(46);
    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(16, 0, 16, 0);
    hl->setSpacing(8);

    auto* tc = new QVBoxLayout;
    tc->setSpacing(1);
    auto* title = new QLabel("ALTERNATIVE INVESTMENTS");
    title->setObjectName("altHeaderTitle");
    auto* sub = new QLabel("27 ANALYZERS  \xB7  10 ASSET CLASSES  \xB7  CFA-LEVEL ANALYTICS");
    sub->setObjectName("altHeaderSub");
    tc->addWidget(title);
    tc->addWidget(sub);
    hl->addLayout(tc);
    hl->addStretch(1);

    auto* badge = new QLabel("PYTHON ANALYTICS ENGINE");
    badge->setObjectName("altHeaderBadge");
    hl->addWidget(badge);
    return bar;
}

QWidget* AltInvestmentsScreen::create_left_panel() {
    auto* panel = new QWidget(this);
    panel->setObjectName("altLeftPanel");
    auto* vl = new QVBoxLayout(panel);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    auto* title = new QLabel("ASSET CLASSES");
    title->setObjectName("altLeftTitle");
    vl->addWidget(title);

    for (int i = 0; i < categories_.size(); ++i) {
        auto* btn = new QPushButton(QString(categories_[i].name).replace("&", "&&"));
        btn->setObjectName("altCatBtn");
        btn->setCursor(Qt::PointingHandCursor);
        btn->setProperty("active", i == 0);
        connect(btn, &QPushButton::clicked, this, [this, i]() { on_category_changed(i); });
        vl->addWidget(btn);
        cat_btns_.append(btn);
    }
    vl->addStretch(1);
    return panel;
}

QWidget* AltInvestmentsScreen::create_center_panel() {
    auto* outer = new QScrollArea;
    outer->setObjectName("altCenterPanel");
    outer->setWidgetResizable(true);
    outer->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* content = new QWidget(this);
    auto* vl = new QVBoxLayout(content);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    // ── Title bar ─────────────────────────────────────────────────────────────
    auto* title_bar = new QWidget(this);
    title_bar->setObjectName("altCenterTitleBar");
    title_bar->setFixedHeight(54);
    auto* tbl = new QHBoxLayout(title_bar);
    tbl->setContentsMargins(16, 0, 16, 0);
    tbl->setSpacing(12);

    auto* title_col = new QVBoxLayout;
    title_col->setSpacing(2);
    center_title_ = new QLabel;
    center_title_->setObjectName("altCenterTitle");
    center_desc_ = new QLabel;
    center_desc_->setObjectName("altCenterDesc");
    title_col->addWidget(center_title_);
    title_col->addWidget(center_desc_);
    tbl->addLayout(title_col, 1);

    auto* combo_col = new QVBoxLayout;
    combo_col->setSpacing(3);
    auto* combo_lbl = new QLabel("ANALYZER");
    combo_lbl->setObjectName("altComboLabel");
    analyzer_combo_ = new QComboBox;
    analyzer_combo_->setFixedWidth(210);
    connect(analyzer_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &AltInvestmentsScreen::on_analyzer_changed);
    combo_col->addWidget(combo_lbl);
    combo_col->addWidget(analyzer_combo_);
    tbl->addLayout(combo_col);
    vl->addWidget(title_bar);

    // ── Form panel ────────────────────────────────────────────────────────────
    auto* form_panel = new QWidget(this);
    form_panel->setObjectName("altFormPanel");
    auto* fpvl = new QVBoxLayout(form_panel);
    fpvl->setContentsMargins(0, 0, 0, 0);
    fpvl->setSpacing(0);

    auto* fhdr = new QWidget(this);
    fhdr->setObjectName("altFormHeader");
    fhdr->setFixedHeight(36);
    auto* fhl = new QHBoxLayout(fhdr);
    fhl->setContentsMargins(12, 0, 12, 0);
    auto* fhtitle = new QLabel("INPUT PARAMETERS");
    fhtitle->setObjectName("altFormTitle");
    analyze_btn_ = new QPushButton("ANALYZE");
    analyze_btn_->setObjectName("altAnalyzeBtn");
    analyze_btn_->setCursor(Qt::PointingHandCursor);
    analyze_btn_->setFixedHeight(26);
    connect(analyze_btn_, &QPushButton::clicked, this, &AltInvestmentsScreen::on_analyze);
    fhl->addWidget(fhtitle);
    fhl->addStretch(1);
    fhl->addWidget(analyze_btn_);
    fpvl->addWidget(fhdr);

    form_container_ = new QWidget(this);
    form_layout_ = new QVBoxLayout(form_container_);
    form_layout_->setContentsMargins(12, 12, 12, 12);
    form_layout_->setSpacing(8);
    fpvl->addWidget(form_container_);

    auto* wrap = new QWidget(this);
    auto* wvl = new QVBoxLayout(wrap);
    wvl->setContentsMargins(12, 12, 12, 12);
    wvl->addWidget(form_panel);
    wvl->addStretch(1);
    vl->addWidget(wrap, 1);

    outer->setWidget(content);
    return outer;
}

QWidget* AltInvestmentsScreen::create_right_panel() {
    auto* panel = new QWidget(this);
    panel->setObjectName("altRightPanel");
    auto* vl = new QVBoxLayout(panel);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    auto* hdr = new QLabel("ANALYSIS RESULTS");
    hdr->setObjectName("altRightTitle");
    vl->addWidget(hdr);

    // Verdict summary
    auto* verdict_area = new QWidget(this);
    verdict_area->setFixedHeight(108);
    auto* val = new QVBoxLayout(verdict_area);
    val->setContentsMargins(12, 10, 12, 8);
    val->setSpacing(5);

    verdict_badge_ = new QLabel("AWAITING ANALYSIS");
    verdict_badge_->setObjectName("altVerdictBadge");
    verdict_badge_->setAlignment(Qt::AlignCenter);
    verdict_badge_->setStyleSheet(QString("color:%1; background:%2; font-size:12px; font-weight:700;"
                                          " padding:4px 14px; letter-spacing:0.5px;")
                                      .arg(colors::TEXT_SECONDARY(), colors::BG_RAISED()));
    val->addWidget(verdict_badge_);

    verdict_rating_ = new QLabel;
    verdict_rating_->setObjectName("altVerdictRating");
    verdict_rating_->setAlignment(Qt::AlignCenter);
    val->addWidget(verdict_rating_);

    verdict_rec_ = new QLabel;
    verdict_rec_->setObjectName("altVerdictRec");
    verdict_rec_->setWordWrap(true);
    verdict_rec_->setAlignment(Qt::AlignCenter);
    val->addWidget(verdict_rec_);
    vl->addWidget(verdict_area);

    auto* div = new QWidget(this);
    div->setFixedHeight(1);
    div->setStyleSheet(QString("background:%1;").arg(colors::BORDER_DIM()));
    vl->addWidget(div);

    // Scrollable metric rows
    metrics_scroll_ = new QScrollArea;
    metrics_scroll_->setWidgetResizable(true);
    metrics_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    metrics_scroll_->setFrameShape(QFrame::NoFrame);

    metrics_container_ = new QWidget(this);
    metrics_layout_ = new QVBoxLayout(metrics_container_);
    metrics_layout_->setContentsMargins(0, 0, 0, 0);
    metrics_layout_->setSpacing(0);
    metrics_layout_->addStretch(1);

    metrics_scroll_->setWidget(metrics_container_);
    vl->addWidget(metrics_scroll_, 1);
    return panel;
}

QWidget* AltInvestmentsScreen::create_status_bar() {
    auto* bar = new QWidget(this);
    bar->setObjectName("altStatusBar");
    bar->setFixedHeight(26);
    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(16, 0, 16, 0);
    hl->setSpacing(8);
    auto* lbl = new QLabel("ALTERNATIVE INVESTMENTS");
    lbl->setObjectName("altStatusText");
    hl->addWidget(lbl);
    hl->addStretch(1);
    status_category_ = new QLabel;
    status_category_->setObjectName("altStatusText");
    hl->addWidget(status_category_);
    hl->addSpacing(10);
    status_analyzer_ = new QLabel;
    status_analyzer_->setObjectName("altStatusHigh");
    hl->addWidget(status_analyzer_);
    return bar;
}

// ── Dynamic form ─────────────────────────────────────────────────────────────

void AltInvestmentsScreen::rebuild_form(int cat, int ana) {
    for (auto* w : field_widgets_)
        w->deleteLater();
    field_widgets_.clear();
    current_fields_.clear();

    while (form_layout_->count() > 0) {
        auto* item = form_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }

    const QString ana_id = categories_[cat].analyzers[ana].id;
    current_fields_ = fields_for(ana_id);

    int i = 0;
    while (i < current_fields_.size()) {
        const auto& f = current_fields_[i];
        const bool pair = (f.type == AltField::Spin && i + 1 < current_fields_.size() &&
                           current_fields_[i + 1].type == AltField::Spin);

        if (pair) {
            auto* row = new QWidget(this);
            auto* rl = new QHBoxLayout(row);
            rl->setContentsMargins(0, 0, 0, 0);
            rl->setSpacing(8);

            auto build_spin_col = [&](const AltField& field) -> QWidget* {
                auto* col = new QWidget(this);
                auto* cl = new QVBoxLayout(col);
                cl->setContentsMargins(0, 0, 0, 0);
                cl->setSpacing(3);
                auto* lbl = new QLabel(field.label);
                lbl->setObjectName("altFieldLabel");
                cl->addWidget(lbl);
                auto* le = make_numeric_edit(field, col);
                cl->addWidget(le);
                field_widgets_.append(le);
                return col;
            };

            rl->addWidget(build_spin_col(f), 1);
            rl->addWidget(build_spin_col(current_fields_[i + 1]), 1);
            form_layout_->addWidget(row);
            i += 2;
        } else {
            auto* col = new QWidget(this);
            auto* cl = new QVBoxLayout(col);
            cl->setContentsMargins(0, 0, 0, 0);
            cl->setSpacing(3);
            auto* lbl = new QLabel(f.label);
            lbl->setObjectName("altFieldLabel");
            cl->addWidget(lbl);

            if (f.type == AltField::Text) {
                auto* le = new QLineEdit;
                le->setPlaceholderText(QStringLiteral("optional label"));
                cl->addWidget(le);
                field_widgets_.append(le);
            } else if (f.type == AltField::Combo) {
                auto* cb = new QComboBox;
                for (const auto& item : f.combo_items.split('|'))
                    cb->addItem(item.trimmed());
                cl->addWidget(cb);
                field_widgets_.append(cb);
            } else {
                auto* le = make_numeric_edit(f, col);
                cl->addWidget(le);
                field_widgets_.append(le);
            }
            form_layout_->addWidget(col);
            ++i;
        }
    }
    form_layout_->addStretch(1);
}

// ── Slots ─────────────────────────────────────────────────────────────────────

void AltInvestmentsScreen::on_category_changed(int index) {
    if (index < 0 || index >= categories_.size())
        return;
    active_category_ = index;

    for (int i = 0; i < cat_btns_.size(); ++i) {
        cat_btns_[i]->setProperty("active", i == index);
        cat_btns_[i]->style()->unpolish(cat_btns_[i]);
        cat_btns_[i]->style()->polish(cat_btns_[i]);
    }

    const auto& cat = categories_[index];
    center_title_->setText(cat.name.toUpper());
    status_category_->setText("CATEGORY: " + cat.name.toUpper());

    analyzer_combo_->blockSignals(true);
    analyzer_combo_->clear();
    for (const auto& a : cat.analyzers)
        analyzer_combo_->addItem(a.name);
    analyzer_combo_->blockSignals(false);

    on_analyzer_changed(0);
    LOG_INFO("AltInvestments", "Category: " + cat.name);
}

void AltInvestmentsScreen::on_analyzer_changed(int index) {
    if (index < 0 || index >= categories_[active_category_].analyzers.size())
        return;
    active_analyzer_ = index;

    const auto& ana = categories_[active_category_].analyzers[index];
    center_desc_->setText(ana.description);
    status_analyzer_->setText(ana.name.toUpper());
    analyzer_combo_->setCurrentIndex(index);
    rebuild_form(active_category_, index);

    finterm::ScreenStateManager::instance().notify_changed(this);
}

void AltInvestmentsScreen::on_analyze() {
    if (loading_)
        return;
    const auto& ana = categories_[active_category_].analyzers[active_analyzer_];
    // Every numeric input is required — refuse to run on blanks rather than
    // letting the analyzer substitute an invented default.
    QStringList missing;
    for (int i = 0; i < current_fields_.size() && i < field_widgets_.size(); ++i) {
        if (current_fields_[i].type != AltField::Spin)
            continue;
        auto* le = qobject_cast<QLineEdit*>(field_widgets_[i]);
        if (!le || le->text().trimmed().isEmpty() || !le->hasAcceptableInput())
            missing << current_fields_[i].label;
    }
    if (!missing.isEmpty()) {
        display_error("Enter a valid value for: " + missing.join(", "));
        return;
    }
    run_analysis(ana.id, collect_form_data());
}

// ── Form data collection ─────────────────────────────────────────────────────

QJsonObject AltInvestmentsScreen::collect_form_data() const {
    QJsonObject form;
    for (int i = 0; i < current_fields_.size() && i < field_widgets_.size(); ++i) {
        const auto& f = current_fields_[i];
        auto* w = field_widgets_[i];
        if (f.type == AltField::Text) {
            if (auto* le = qobject_cast<QLineEdit*>(w); le && !le->text().trimmed().isEmpty())
                form[f.key] = le->text().trimmed();
        } else if (f.type == AltField::Combo) {
            if (auto* cb = qobject_cast<QComboBox*>(w))
                form[f.key] = cb->currentText();
        } else {
            if (auto* le = qobject_cast<QLineEdit*>(w)) {
                bool ok = false;
                double val = QLocale::c().toDouble(le->text().trimmed(), &ok);
                if (!ok)
                    continue; // blank/invalid: omitted — on_analyze() blocks this case
                if (f.suffix == "B")
                    val *= 1e9;
                else if (f.suffix == "M")
                    val *= 1e6;
                else if (f.divide_100)
                    val /= 100.0;
                form[f.key] = val;
            }
        }
    }
    return form;
}

// ── Python execution ──────────────────────────────────────────────────────────

void AltInvestmentsScreen::run_analysis(const QString& command, const QJsonObject& form) {
    const QString data_json = QString::fromUtf8(QJsonDocument(form).toJson(QJsonDocument::Compact));
    const QString cache_key = "alt_screen:" + command + ":" + data_json;

    const QVariant cached = finterm::CacheManager::instance().get(cache_key);
    if (!cached.isNull()) {
        auto doc = QJsonDocument::fromJson(cached.toString().toUtf8());
        if (doc.isObject()) {
            display_verdict(doc.object(), command);
            return;
        }
    }

    set_loading(true);
    verdict_badge_->setText("ANALYZING...");
    verdict_badge_->setStyleSheet(QString("color:%1; background:rgba(217,119,6,0.15);"
                                          " font-size:12px; font-weight:700; padding:4px 14px;")
                                      .arg(colors::AMBER()));
    verdict_rating_->clear();
    verdict_rec_->clear();

    while (metrics_layout_->count() > 0) {
        auto* item = metrics_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    metrics_layout_->addStretch(1);

    QPointer<AltInvestmentsScreen> self = this;

    services::python_cli::PythonCliService::instance().run(
        QStringLiteral("Analytics/alternateInvestment/cli.py"), {command, QStringLiteral("--data"), data_json},
        [self, command, cache_key](const services::python_cli::CliResult& r) {
            if (!self)
                return;
            self->set_loading(false);

            if (!r.success) {
                self->display_error(r.error.isEmpty() ? "Analysis failed" : r.error);
                return;
            }

            const QJsonObject obj = r.data;
            // Analyzers report insufficient input (e.g. no return history) inside metrics.
            const QJsonObject m = obj.value("metrics").toObject();
            if (m.contains("error")) {
                self->display_error(m.value("error").toString());
                return;
            }

            finterm::CacheManager::instance().put(
                cache_key, QVariant(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact))), 10 * 60,
                "alt_investments");

            self->display_verdict(obj, command);
            LOG_INFO("AltInvestments", "Analysis complete: " + command);
        });
}

// ── Verdict display ───────────────────────────────────────────────────────────

static QString stars_for(const QString& rating_str) {
    const QRegularExpression re(R"((\d+)\s*/\s*10)");
    const auto match = re.match(rating_str);
    if (!match.hasMatch())
        return rating_str;
    const int n = match.captured(1).toInt();
    const int stars = qMax(1, qMin(5, (n + 1) / 2));
    return QString("\u2605").repeated(stars) + QString("\u2606").repeated(5 - stars) + "  " + rating_str;
}

void AltInvestmentsScreen::display_verdict(const QJsonObject& result, const QString& /*command*/) {
    const auto metrics = result.contains("metrics") ? result["metrics"].toObject() : result;

    // ── Badge ─────────────────────────────────────────────────────────────────
    QString category = metrics.value("analysis_category").toString(metrics.value("category").toString());
    if (category.isEmpty())
        category = result.value("asset_type")
                       .toString(result.value("product_type").toString(result.value("fund_type").toString("RESULT")));

    QString badge_color, badge_bg;
    const QString lcat = category.toLower();
    if (lcat.contains("good") || lcat.contains("ok")) {
        badge_color = colors::POSITIVE();
        badge_bg = "rgba(22,163,74,0.15)";
    } else if (lcat.contains("ugly") || lcat.contains("bad") || lcat.contains("avoid")) {
        badge_color = colors::NEGATIVE();
        badge_bg = "rgba(220,38,38,0.15)";
    } else if (lcat.contains("flaw") || lcat.contains("warn") || lcat.contains("caution")) {
        badge_color = "#FFD700";
        badge_bg = "rgba(255,215,0,0.15)";
    } else {
        badge_color = colors::CYAN();
        badge_bg = "rgba(8,145,178,0.15)";
    }

    verdict_badge_->setText(category.toUpper());
    verdict_badge_->setStyleSheet(QString("color:%1; background:%2; font-size:12px; font-weight:700;"
                                          " padding:4px 14px; letter-spacing:0.5px;")
                                      .arg(badge_color, badge_bg));

    // ── Rating ────────────────────────────────────────────────────────────────
    const QString rating = metrics.value("rating").toString(result.value("rating").toString());
    if (!rating.isEmpty())
        verdict_rating_->setText(stars_for(rating));

    // ── Recommendation ────────────────────────────────────────────────────────
    const QString rec =
        metrics.value("analysis_recommendation")
            .toString(metrics.value("bottom_line").toString(metrics.value("analysis_summary").toString()));
    if (!rec.isEmpty())
        verdict_rec_->setText(rec);

    // ── Metric rows ───────────────────────────────────────────────────────────
    while (metrics_layout_->count() > 0) {
        auto* item = metrics_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }

    for (auto it = metrics.begin(); it != metrics.end(); ++it)
        append_metric_row(metrics_container_, metrics_layout_, it.key(), it.value(), 0);

    metrics_layout_->addStretch(1);
}

// ── Recursive metric renderer ─────────────────────────────────────────────────

void AltInvestmentsScreen::append_metric_row(QWidget* /*parent*/, QVBoxLayout* vl, const QString& key,
                                             const QJsonValue& val, int depth) {
    static const QSet<QString> kSkip = {
        "success",     "asset_type",        "method",   "product_type", "fund_type",
        "strategy",    "analysis_category", "category", "rating",       "analysis_recommendation",
        "bottom_line", "analysis_summary"};
    if (kSkip.contains(key))
        return;

    // Object → section header + recurse
    if (val.isObject()) {
        QString sec_text = key;
        sec_text.replace('_', ' ').replace('-', ' ');
        auto* sec = new QLabel(sec_text.toUpper());
        sec->setObjectName("altMetricSection");
        vl->addWidget(sec);
        for (auto it = val.toObject().begin(); it != val.toObject().end(); ++it)
            append_metric_row(nullptr, vl, it.key(), it.value(), depth + 1);
        return;
    }

    // Array → section + bullet list
    if (val.isArray()) {
        const auto arr = val.toArray();
        if (arr.isEmpty())
            return;
        QString sec_text = key;
        sec_text.replace('_', ' ').replace('-', ' ');
        auto* sec = new QLabel(sec_text.toUpper());
        sec->setObjectName("altMetricSection");
        vl->addWidget(sec);
        for (const auto& elem : arr) {
            const QString text = "\xB7  " + (elem.isString() ? elem.toString() : format_value(elem));
            auto* row = new QWidget(this);
            row->setObjectName("altMetricRow");
            auto* rl = new QHBoxLayout(row);
            rl->setContentsMargins(12, 4, 12, 4);
            auto* lbl = new QLabel(text);
            lbl->setWordWrap(true);
            const QString lc = text.toLower();
            if (lc.contains("warn") || lc.contains("risk") || lc.contains("bad") || lc.contains("avoid") ||
                lc.contains("toxic") || lc.contains("never"))
                lbl->setObjectName("altMetricBad");
            else if (lc.contains("good") || lc.contains("accept") || lc.contains("safe") || lc.contains("benefit"))
                lbl->setObjectName("altMetricGood");
            else
                lbl->setObjectName("altMetricBullet");
            rl->addWidget(lbl, 1);
            vl->addWidget(row);
        }
        return;
    }

    // Annotation string — full-width coloured row
    if (val.isString()) {
        const QString text = val.toString();
        if (text.isEmpty())
            return;
        const bool is_annotation = key.startsWith("analysis_") || key == "note" || key == "interpretation" ||
                                   key == "situation" || key == "investor_risk" || key == "reason";
        if (is_annotation) {
            auto* row = new QWidget(this);
            row->setObjectName("altMetricRow");
            auto* rl = new QHBoxLayout(row);
            rl->setContentsMargins(12, 5, 12, 5);
            auto* lbl = new QLabel(text);
            lbl->setWordWrap(true);
            const QString lc = text.toLower();
            if (lc.contains("warn") || lc.contains("toxic") || lc.contains("avoid") || lc.contains("bad") ||
                lc.contains("never"))
                lbl->setObjectName("altMetricWarn");
            else if (lc.contains("good") || lc.contains("safe") || lc.contains("acceptable"))
                lbl->setObjectName("altMetricGood");
            else
                lbl->setObjectName("altMetricBulletVal");
            rl->addWidget(lbl, 1);
            vl->addWidget(row);
            return;
        }
    }

    // Normal key = value row
    QStringList words = key.split('_');
    for (auto& w : words)
        if (!w.isEmpty())
            w[0] = w[0].toUpper();

    auto* row = new QWidget(this);
    row->setObjectName("altMetricRow");
    auto* rl = new QHBoxLayout(row);
    rl->setContentsMargins(12 + depth * 8, 5, 12, 5);

    auto* klbl = new QLabel(words.join(' '));
    klbl->setObjectName("altMetricKey");
    auto* vlbl = new QLabel(format_value(val));
    vlbl->setObjectName("altMetricVal");
    vlbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    rl->addWidget(klbl, 1);
    rl->addWidget(vlbl);
    vl->addWidget(row);
}

QString AltInvestmentsScreen::format_value(const QJsonValue& v) const {
    if (v.isBool())
        return v.toBool() ? "Yes" : "No";
    if (v.isNull())
        return "\u2014";
    if (v.isString())
        return v.toString();
    if (v.isDouble()) {
        const double d = v.toDouble();
        // Looks like a 0–1 rate/fraction (not an integer)
        if (d > 0.0001 && d < 1.0 && d != static_cast<double>(static_cast<long long>(d)))
            return QString::number(d * 100.0, 'f', 2) + "%";
        if (qAbs(d) >= 1e12)
            return QString::number(d / 1e12, 'f', 2) + "T";
        if (qAbs(d) >= 1e9)
            return QString::number(d / 1e9, 'f', 2) + "B";
        if (qAbs(d) >= 1e6)
            return QString::number(d / 1e6, 'f', 2) + "M";
        if (d == static_cast<double>(static_cast<long long>(d)) && qAbs(d) < 1e15)
            return QString::number(static_cast<long long>(d));
        return QString::number(d, 'f', 4);
    }
    if (v.isArray())
        return QString("[%1 items]").arg(v.toArray().size());
    return "[object]";
}

void AltInvestmentsScreen::display_error(const QString& error) {
    verdict_badge_->setText("ERROR");
    verdict_badge_->setStyleSheet(QString("color:%1; background:rgba(220,38,38,0.15);"
                                          " font-size:12px; font-weight:700; padding:4px 14px;")
                                      .arg(colors::NEGATIVE()));
    verdict_rating_->clear();
    verdict_rec_->setText(error);
    while (metrics_layout_->count() > 0) {
        auto* item = metrics_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    metrics_layout_->addStretch(1);
    LOG_ERROR("AltInvestments", error);
}

void AltInvestmentsScreen::set_loading(bool loading) {
    loading_ = loading;
    analyze_btn_->setEnabled(!loading);
    analyze_btn_->setText(loading ? "ANALYZING..." : "ANALYZE");
}

// ── IStatefulScreen ──────────────────────────────────────────────────────────

QVariantMap AltInvestmentsScreen::save_state() const {
    return {
        {"category", active_category_},
        {"analyzer", active_analyzer_},
    };
}

void AltInvestmentsScreen::restore_state(const QVariantMap& state) {
    const int cat = state.value("category", -1).toInt();
    const int ana = state.value("analyzer", -1).toInt();
    if (cat < 0 || cat >= categories_.size())
        return;
    on_category_changed(cat);
    if (ana >= 0 && ana < categories_[cat].analyzers.size())
        on_analyzer_changed(ana);
}

} // namespace finterm::screens
