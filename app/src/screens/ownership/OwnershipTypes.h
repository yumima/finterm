#pragma once
// Data model for Ownership — the per-stock register and the market-wide scans.
//
// Every field here is something a filing or a data provider actually stated.
// The optionality is load-bearing: a Form 4 grant reports no price, and a
// defaulted 0.0 would render as "acquired at $0.00" — a confident number the
// filing never made. std::optional lets the render show a placeholder for
// "not reported" and a real 0 for "reported as zero", which are different
// facts about the same company.
//
// Three sources, three clocks. A 13F position is true as of a QUARTER END and
// public up to 45 days later; a FINRA short-interest reading is true as of a
// SETTLEMENT DATE and public about ten business days later; a Form 4 has a
// TRADE date and a FILED date two business days apart. Every struct carries
// its own dates so that nothing on screen has to be aged by guesswork.

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>
#include <optional>

namespace finterm::ownership {

/// How an insider's filing history looks over multiple years.
///
/// Cohen, Malloy and Pomorski separate insiders who trade the same calendar
/// month every year from everyone else, and find the predictive content sits
/// almost entirely with the latter. Unclassified is a first-class outcome, not
/// a failure: an insider with one year of filings cannot be tested for an
/// annual pattern, and labelling them anyway would be a guess presented as a
/// finding.
enum class Pattern { Unclassified, Routine, Opportunistic };

/// One line from a Form 4 table.
struct InsiderTransaction {
    QString insider;   ///< reporting owner name as filed
    QStringList roles; ///< Director, officer title, 10% owner
    QDate date;        ///< transaction date, not the filing date
    QDate filed_date;
    QString code;       ///< SEC transaction code (P, S, A, M, F, …)
    QString code_label; ///< human reading of the code
    QString security;   ///< "Common Stock", "Stock Option", …
    bool derivative = false;
    /// True only for P and S. Everything else is compensation mechanics or
    /// administrative — a grant vesting is not a director deciding to buy, and
    /// mixing them is what makes naive insider screens useless.
    bool open_market = false;
    bool acquired = false; ///< direction as filed (A vs D)
    /// A 10% beneficial owner is a holder, not an insider in the sense the
    /// evidence is about: their purchase ranking inverts (Lakonishok & Lee),
    /// so they are shown and never scored.
    bool ten_percent_owner = false;
    /// The filing's 10b5-1 checkbox. A plan trade was decided months before it
    /// printed. Absent on pre-2023 filings — unknown, which is not false.
    std::optional<bool> plan_10b5_1;
    QString source_url; ///< the filing this row was read from

    std::optional<double> shares;
    std::optional<double> price;
    std::optional<double> value; ///< shares x price, when both filed
    std::optional<double> shares_held_after;

    /// What the stock did AFTER the trade, from the daily close on the trade
    /// date. Shown after the fact, never projected: absent until the window
    /// has elapsed and the prices are in hand.
    std::optional<double> ret_1w;
    std::optional<double> ret_1m;
    std::optional<double> ret_3m;

    /// A decision about price by someone whose decisions carry information.
    bool scorable_buy() const {
        return open_market && acquired && !derivative && !ten_percent_owner && !plan_10b5_1.value_or(false);
    }
};

/// One insider, with the multi-year view used to classify them.
struct InsiderProfile {
    QString insider;
    Pattern pattern = Pattern::Unclassified;
    int trades = 0;
    int trades_in_window = 0;
    int years_observed = 0;
    int routine_month = 0; ///< 1-12 when pattern is Routine
    QString reason;        ///< why unclassified, when it is
};

/// A Form 144: notice that an insider means to sell.
///
/// A notice, not a trade — the sale may be smaller, later, or never made. For
/// a US issuer the Form 4 follows within two business days and this is early
/// warning at best. For a foreign private issuer, whose insiders file no
/// Form 4, it is the only insider selling EDGAR shows.
struct ProposedSale {
    QString person;
    QStringList relationships; ///< as written on the form: Officer, Director, …
    QString security;
    QDate filed;
    QDate approx_sale; ///< the date the form gives for the sale, approximate by its own label
    std::optional<double> shares;
    std::optional<double> value; ///< aggregate market value as stated
    QStringList acquired_as;     ///< how the shares came to be held
    std::optional<double> sold_past_3m_shares;
    std::optional<double> sold_past_3m_value;
    QDate plan_adopted; ///< valid when the notice names a 10b5-1 plan
    bool amendment = false;
    QString source_url;
};

/// One day of the price line the insider trades are drawn on.
struct DailyClose {
    QDate date;
    double close = 0.0;
};

/// A window in which two or more insiders bought on the open market.
struct BuyCluster {
    QDate start;
    QDate end;
    QStringList insiders;
    double total_value = 0.0;
};

/// A 5% beneficial-ownership filing.
///
/// The percentage owned lives in the filing body, which is free-form for most
/// filers, so it is deliberately not extracted — a regex over prose produces a
/// number that looks authoritative and is sometimes wrong. The document link
/// is offered instead.
struct BeneficialStake {
    QString form;          ///< SC 13D, SC 13G, with /A for amendments
    bool activist = false; ///< 13D declares intent to influence; 13G is passive
    bool amendment = false;
    QDate filed_date;
    QString filer; ///< who took the stake, from the submission header
    bool subject_verified = true;
    QString url;
};

/// One 13F filer's position in the security, from the local index.
struct Holder {
    QString manager;
    QString cik;
    /// "index" for a named passive complex, "broad" for a book of a thousand
    /// or more names, "focused" otherwise. 13F cannot tell a hedge fund from a
    /// pension fund, so the model never claims to.
    QString tier;
    std::optional<double> shares;
    std::optional<double> value;
    std::optional<double> weight; ///< of the filer's disclosed equity book
    std::optional<double> book_total;
    int position_count = 0;
    /// "new", "added", "trimmed", "held", "first seen", or empty with one quarter.
    QString action;
    std::optional<double> shares_delta;
    std::optional<double> pct_change;
    QString put_call; ///< "" for stock; PUT/CALL never counted as long
    bool is_derivative = false;
    QString note;

    bool is_focused() const { return tier == QLatin1String("focused"); }
};

/// Totals over EVERY filer, computed before the display limit was applied.
struct HoldersSummary {
    QDate quarter;
    QDate prior_quarter;
    int holder_count = 0;
    int option_holders = 0;
    double total_shares = 0.0;
    double total_value = 0.0;
    int buyers = 0;      ///< added shares vs the prior quarter
    int new_holders = 0; ///< filed last quarter, did not hold
    int sellers = 0;
    int exited = 0; ///< held last quarter, filed this one, do not hold
    double exited_shares = 0.0;
    /// Value share of the ten largest positions, over the filers that pass the
    /// book-size / position-count floors (min_book_value, min_book_positions).
    std::optional<double> top10_share;
    /// Value share held by index and broad books — the part of the register
    /// that rebalances rather than decides.
    std::optional<double> broad_share;
    QString sort;                ///< "value" or "weight" — which ranking the rows are in
    double min_book_value = 0.0; ///< filers with a smaller equity book are excluded
    int min_book_positions = 0;  ///< filers with fewer stock positions are excluded
    QDate partial_quarter;       ///< a newer, incomplete quarter exists in the index
    int partial_filers = 0;

    /// 13F is due 45 days after the quarter it describes.
    QDate filed_by() const { return quarter.isValid() ? quarter.addDays(45) : QDate(); }
};

/// What the market-data vendor reports about the share count and who holds it.
/// Its institutional percentage is shown beside the one computed from the
/// filings, never instead of it.
struct VendorFloat {
    std::optional<double> shares_outstanding;
    std::optional<double> float_shares;
    std::optional<double> held_pct_insiders;
    std::optional<double> held_pct_institutions;
    /// The vendor's short figures, kept only as a fallback for when FINRA is
    /// unreachable.
    std::optional<double> shares_short;
    std::optional<double> short_pct_float;
    std::optional<double> short_ratio;
    QDate short_as_of;
};

/// One FINRA consolidated short-interest reading.
struct ShortReading {
    QDate settlement;
    QDate published_after; ///< roughly when FINRA made it public
    std::optional<double> shares_short;
    std::optional<double> prior;
    std::optional<double> avg_daily_volume;
    std::optional<double> days_to_cover;
    std::optional<double> change_pct; ///< vs the prior settlement
};

/// A symbol's readings, newest first.
struct ShortHistory {
    QVector<ShortReading> rows;
    QString source; ///< "finra" or "local cache"
    QString error;
    bool has_data() const { return !rows.isEmpty(); }
    const ShortReading* latest() const { return rows.isEmpty() ? nullptr : &rows.first(); }
};

/// Daily short-sale volume from FINRA — flow, not a position. Kept as one
/// line: the trend of a symbol against its own recent range.
struct ShortVolume {
    QDate as_of;
    double latest = 0.0;
    double avg_20 = 0.0;
    int days = 0;
    QString error;
    bool has_data() const { return days > 0; }
};

/// One position line inside a single manager's book (the filer drill).
struct BookPosition {
    QString issuer;
    QString cusip;
    QString security_class;
    QString ticker; ///< from the index's CUSIP map; empty when unmapped
    std::optional<double> shares;
    std::optional<double> value;
    std::optional<double> weight;
    QString action;
    std::optional<double> shares_delta;
    std::optional<double> pct_change;
    /// Price performance measured from the QUARTER END the filing describes —
    /// not from the filing date. 13F is due 45 days after quarter end, so part
    /// of this window predates disclosure: it is what the disclosed shares did,
    /// never a return a reader could have earned.
    std::optional<double> ret_since_quarter_end;
    std::optional<double> ret_3m;
    std::optional<double> ret_6m;
    bool priced = false;
};

/// The same lookup for several dates in ONE pass over the series.
inline QVector<std::optional<double>> closes_on_or_before(const QJsonArray& series, const QVector<QDate>& on) {
    QVector<std::optional<double>> best(on.size());
    QVector<QDate> best_date(on.size());
    for (const auto& v : series) {
        const auto row = v.toArray();
        if (row.size() < 2)
            continue;
        const QDate d = QDate::fromString(row.at(0).toString(), Qt::ISODate);
        if (!d.isValid())
            continue;
        const double close = row.at(1).toDouble();
        for (int i = 0; i < on.size(); ++i) {
            if (d > on[i])
                continue;
            if (!best[i] || d > best_date[i]) {
                best[i] = close;
                best_date[i] = d;
            }
        }
    }
    return best;
}

/// Below this share of a filer's book, a value-weighted return describes the
/// sample rather than the book, so it is withheld.
inline constexpr double kMinReturnCoverage = 0.5;

/// A manager's disclosed equity book for one quarter, with the moves that got
/// them there.
struct ManagerBook {
    QString manager;
    QString cik;
    QDate period;
    QDate prior_period;
    double total_value = 0.0;
    int position_count = 0;
    std::optional<double> book_return_since_quarter_end;
    std::optional<double> book_return_3m;
    double return_coverage = 0.0;
    QString return_error;
    QVector<BookPosition> positions;
    QVector<BookPosition> exits;
    QString error;
};

/// A 13F filer as a search result.
struct Manager {
    QString name;
    QString cik;
    double book_value = 0.0;
    int position_count = 0;
};

/// Everything the per-stock tab shows for one symbol, plus what it could not.
struct OwnershipSnapshot {
    QString symbol;
    QString company;
    QString cik;

    // ── Form 4 and 13D/G, from EDGAR ────────────────────────────────────────
    QVector<InsiderTransaction> transactions;
    QVector<InsiderProfile> insiders;
    QVector<BeneficialStake> stakes;
    int filings_found = 0;
    int filings_parsed = 0;
    int filings_truncated = 0;
    bool returns_failed = false; ///< the price history was asked for and did not come
    /// Filed date of the newest Form 4 not read yet. Every trade dated after
    /// it is in hand; a period that starts before it is short.
    QDate filings_unread_from;
    int insider_rows_filed_as_owner = 0;
    QStringList insider_other_issuers;
    int stakes_filed_by_this_cik = 0;
    int stakes_unverified = 0;
    int stakes_truncated = 0;
    int window_months = 0;
    /// Filings older than the window that the routine/opportunistic test
    /// still has to read; while any are left it gives no "opportunistic".
    int history_filings_left = 0;
    bool edgar_ok = false;
    QString edgar_error;
    bool returns_ok = false; ///< forward returns on the Form 4 rows landed
    /// Daily closes across the Form 4 window, oldest first — the same series
    /// the forward returns were read from, kept so the trades can be drawn
    /// against the price. Empty until that fetch lands.
    QVector<DailyClose> closes;

    // ── Form 144 notices of proposed sale ───────────────────────────────────
    QVector<ProposedSale> proposed;
    int proposed_months = 0;
    int proposed_found = 0;
    int proposed_truncated = 0;
    int proposed_unparsed = 0; ///< paper or PDF notices with nothing to read
    QString proposed_error;    ///< this half failed; the Form 4 half may be fine

    // ── 13F holders, from the local index ───────────────────────────────────
    QVector<Holder> holders; ///< the display slice, in summary.sort order
    HoldersSummary summary;
    bool holders_ok = false;
    QString holders_error;

    // ── Vendor share count and FINRA short interest ─────────────────────────
    VendorFloat vendor;
    bool market_ok = false;
    QString market_error;
    ShortHistory short_history;
    ShortVolume short_volume;
    /// Where SI ÷ 13F shares sits across the ranked universe, when the
    /// market-wide ranking has been computed for the same settlement date.
    std::optional<double> sirio_percentile;
    int sirio_universe = 0;
};

// ── Market-wide scans ────────────────────────────────────────────────────────

/// One issuer with open-market insider purchases in the window.
struct InsiderBuyRow {
    QString symbol;
    QString issuer;
    int insiders = 0; ///< distinct buyers — the cluster, stated as a count
    int trades = 0;
    double value = 0.0;
    double shares = 0.0;
    std::optional<double> avg_price;
    QDate first_trade;
    QDate last_trade;
    QDate last_filed;
    QStringList roles;
    std::optional<double> stake_increase; ///< shares bought / shares held before
    std::optional<double> stake_cut;      ///< sells: largest share of a holding one seller let go
    bool any_plan = false;
    bool any_ten_pct = false;
    int plan_unknown = 0; ///< rows read before the 10b5-1 column existed
    std::optional<double> ret_1w;
    std::optional<double> ret_1m;
};

struct InsiderBuyQuery {
    int days = 30;
    int min_insiders = 2;
    double min_value = 25'000.0;
    bool exclude_ten_pct = true;
    bool exclude_plan = true;
    /// The other side of the tape. Read, never ranked as a signal: on our own
    /// universe the median sale was followed by nothing a reader can use.
    bool sells = false;
};

struct InsiderBuys {
    InsiderBuyQuery query;
    QVector<InsiderBuyRow> rows;
    int days_scanned = 0;
    int days_wanted = 0;
    QDate last_scanned;
    bool returns_ok = false;
    QString error;
    bool loaded = false;
};

/// One symbol on one FINRA settlement date, joined to its 13F shares.
struct ShortRankRow {
    QString symbol;
    QString name;
    std::optional<double> shares_short;
    std::optional<double> prior;
    std::optional<double> avg_daily_volume;
    std::optional<double> days_to_cover;
    std::optional<double> change_pct;
    std::optional<double> inst_shares;
    int holders = 0;
    std::optional<double> sirio; ///< short interest ÷ 13F institutional shares
};

struct ShortRank {
    QDateTime fetched; ///< when it was read: FINRA publishes twice a month, read again after half a day
    QDate settlement;
    QDate published_after;
    QDate quarter; ///< the 13F quarter the denominator came from
    int symbols = 0;
    int joined = 0;
    int funds_dropped = 0;
    QString sort;
    QVector<ShortRankRow> rows;
    QVector<double> sirio_deciles; ///< 10th..90th percentile cut points
    QString error;
    bool loaded = false;
};

/// One security's holder-base change between the two indexed quarters.
struct MoverRow {
    QString ticker;
    QString name;
    bool fund = false;
    int holders = 0;
    int holders_prior = 0;
    int delta_holders = 0;
    int new_holders = 0;
    int closed = 0;
    int added = 0;
    int reduced = 0;
    double shares = 0.0;
    double value = 0.0;
    int focused_holders = 0;
    std::optional<double> focused_net_shares;
    std::optional<double> top10_share;
};

struct Movers {
    QDate quarter;
    QDate prior_quarter;
    QString sort;
    QVector<MoverRow> rows;
    QString error;
    bool loaded = false;
};

/// One manager's change in one stock between its two newest filings — the
/// rows of BIG MOVES. Splits and CUSIP changes are undone first, newly listed
/// stocks are not counted as purchases, and filers whose book changed shape
/// (a new filing entity, a units error) are left out. `flow` is shares changed
/// × the price the filing implies: an estimate from quarter-end snapshots.
struct BigMove {
    QString cik;
    QString manager;
    QDate quarter;
    QDate prior_quarter;
    QString issuer;
    QString cusip;
    QString ticker;
    QString kind; // new | added | trimmed | exited
    double shares = 0.0;
    double prior_shares = 0.0; // in today's shares
    double flow = 0.0;         // signed dollars
    double book_value = 0.0;
    int position_count = 0;
    std::optional<double> book_pct; // of the book the stake moved in or out of
    QDate filed;                    // the day the filing reached SEC; invalid when unknown
    /// The stock's low and high between the two filings — the prices the
    /// shares changed hands within (13F gives no trade prices). Absent when
    /// there is no ticker or no history.
    std::optional<double> range_low, range_high;
    QString url; // the filing's EDGAR index page
};

struct BigMoves {
    QVector<BigMove> rows;
    QString side;
    QString sort;
    bool active_only = true;
    int filed_within = 0; // days; 0 = any time
    double floor = 0.0;
    int max_positions = 0;
    QStringList partial_quarters;
    QString error;
    bool loaded = false;
};

/// One Schedule 13D / 13G — a holder of 5% or more of a company. Percentage
/// and shares are the filing's own fields (structured filings since Dec
/// 2024); absent when the filing does not carry them, never estimated.
struct Stake {
    QString accession;
    QDate filed;
    QString form; // "SC 13D", "SC 13D/A", "SC 13G"
    QString ticker;
    QString company;
    QString filer;
    std::optional<double> pct, prev_pct, shares;
    QDate event;
    bool activist = false;
    bool amendment = false;
    QString url;
};

struct Stakes {
    QVector<Stake> rows;
    QDate read_through;
    QString error;
    bool loaded = false;
};

/// The largest 13F filers and what each did since its previous filing.
///
/// Ranked by each filer's newest indexed book, which can be a quarter ahead of
/// the bulk index when the newest filings were pulled from EDGAR — so every
/// row carries its own quarter pair. Flows are shares changed × the price the
/// filing implies: an estimate from quarter-end snapshots, not trades.
struct FirmMoveTop {
    QString issuer;
    QString ticker;
    double value = 0.0; // signed dollar flow
};

struct TopFirm {
    QString cik;
    QString manager;
    QDate quarter;
    double book_value = 0.0;
    int position_count = 0;
    // Unset for a first filing (a new or restructured filer): nothing to
    // compare against, which is not the same as "no change".
    std::optional<QDate> prior_quarter;
    std::optional<double> prior_book_value;
    bool has_moves = false;
    int new_positions = 0;
    int added = 0;
    int trimmed = 0;
    int held = 0;
    int exited = 0;
    double bought_value = 0.0;
    double sold_value = 0.0;
    std::optional<FirmMoveTop> top_buy;
    std::optional<FirmMoveTop> top_sell;
    bool mine = false;  ///< added to the list by the user
    bool ranked = true; ///< among the top `TopFirms::top` by book
};

struct TopFirms {
    QVector<TopFirm> firms;
    int top = 20; ///< how many of `firms` are the ranking; the rest are the user's
    QDate newest_quarter;
    QStringList partial_quarters;
    QString error;
    bool loaded = false;
};

// ── Where ownership reaches the reader: watchlist rows, alerts, a calendar ──

/// One watchlist line, from the three local stores. Absent fields mean the
/// store has never seen the symbol — never zero.
struct WatchRow {
    std::optional<int> holders;
    std::optional<int> delta_holders;
    std::optional<double> top10_share;
    std::optional<double> shares_short;
    std::optional<double> days_to_cover;
    std::optional<double> si_change_pct;
    std::optional<double> sirio;
    /// Scorable open-market buys in the window. Absent until the Form 4
    /// store has read a day inside the window — "0" is a fact only about
    /// filings somebody has looked at.
    std::optional<int> insider_buys;
    int insider_buyers = 0;
    double insider_buy_value = 0.0;
    QDate last_insider_buy;
};

struct WatchRows {
    QHash<QString, WatchRow> rows;
    QDate quarter;    ///< 13F quarter the holder figures describe
    QDate settlement; ///< FINRA settlement the short figures describe
    QDate published_after;
    QDate form4_scanned_to;
    int days = 30;
    QString error;
    bool loaded = false;
};

/// A dated event that moves the numbers on the ownership screens.
struct CalendarEntry {
    enum class Kind { Form13FDeadline, FinraPublication, LockupExpiry };
    Kind kind = Kind::Form13FDeadline;
    QDate date;     ///< the day the reader is waiting for
    QDate basis;    ///< quarter end / settlement date / pricing date
    QString symbol; ///< lock-ups only
    QString company;
};

struct OwnershipCalendar {
    QDate as_of;
    int days = 90;
    QVector<CalendarEntry> entries; ///< by date, soonest first
    QString error;
    bool loaded = false;
};

// ── Narrow reads for the alert checks ───────────────────────────────────────
// OwnershipService answers these from the same stores and parsers the screens
// use. `error` set means the read failed or was refused: the rows say nothing.

/// One scorable open-market purchase from the local Form 4 store (10% owners
/// and 10b5-1 plan trades already excluded by the query), as the
/// insider-cluster alert groups them (alerts::step_insider).
struct ClusterBuy {
    QString symbol;
    QString accession;
    QString insider; ///< CIK when filed, else the name — one buyer, one key
    QDate filed;
    QDate traded;
    double value = std::numeric_limits<double>::quiet_NaN(); ///< NaN when the filing has none
};

struct ClusterBuys {
    QVector<ClusterBuy> rows;
    QDate scanned_to; ///< the newest day the Form 4 store has read
    QString error;
};

/// A fund's newest 13F and its biggest buy and sell against the one before.
struct FundFiling {
    QString cik;
    QString accession;
    QString manager;
    QDate quarter;
    QDate filed;
    std::optional<FirmMoveTop> top_buy, top_sell;
};

struct FundFilings {
    QVector<FundFiling> rows;
    QString error;
};

} // namespace finterm::ownership
