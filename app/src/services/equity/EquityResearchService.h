// src/services/equity/EquityResearchService.h
#pragma once
#include "python/PythonWorker.h"
#include "services/equity/EquityResearchModels.h"
#include "services/markets/MarketDataService.h"
#include "services/query/QueryStore.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QTimer>

#include <functional>

// Qt classes at global scope: `class QX*` written inside the namespace
// would declare a different, namespaced QX where Qt's isn't yet seen.
class QTimer;

namespace finterm::services::equity {

/// QueryStore errors are plain strings; an info fetch the vendor REFUSED
/// (the daemon's {"transient": true} — a 401 burst, a timeout) is marked so a
/// panel can say "try again" rather than "this symbol has no profile".
inline QString mark_transient_error(const QString& e) {
    return QStringLiteral("transient:") + e;
}
inline bool is_transient_error(const QString& e) {
    return e.startsWith(QLatin1String("transient:"));
}

class EquityResearchService : public QObject {
    Q_OBJECT
  public:
    static EquityResearchService& instance();

    // ── Async API — results delivered via signals ─────────────────────────────
    void search_symbols(const QString& query);
    void schedule_search(const QString& query); // debounced entry point

    /// Symbol search answered to ONE caller, carrying the query that produced
    /// the results.
    ///
    /// search_symbols() broadcasts on search_results_loaded, which cannot say
    /// whose results it is delivering: a second search box on another screen,
    /// or an MCP tool call, receives every other caller's results as if they
    /// were its own, and two requests in flight can land out of order. A
    /// caller that needs to know what it asked for uses this instead.
    /// `error` is empty when the search answered (even with no matches) and
    /// says why when it could not (Yahoo refused, timeout) — a failure is not
    /// an empty result list, which reads as "no such ticker".
    void search_symbols_for(const QString& query,
                            std::function<void(QString, QVector<SearchResult>, QString error)> cb);

    /// The symbol search every search box uses: at most `limit` matches,
    /// `type` (stock/fund/index/crypto; empty = any) filtered by the daemon.
    /// Always answered, after this call returns (never inline), with a
    /// failure said as one (SymbolSearchReply::failed). No debounce and no
    /// cache: each box debounces its own typing and drops a reply whose query
    /// is no longer the one it shows.
    void search_symbols_reply(const QString& query, int limit, const QString& type,
                              std::function<void(SymbolSearchReply)> cb);

    /// Fetches quote + info + historical in parallel (three Python calls)
    void load_symbol(const QString& symbol, const QString& period = "1y");

    /// MarketDataService's quote (the app's one quote) in this screen's shape;
    /// `as_of` = when it was fetched (MarketDataService::quote_as_of).
    static QuoteData to_equity_quote(const services::QuoteData& m, const QDateTime& as_of);

    // ── QueryStore-backed subscription API ────────────────────────────────────
    // Per-subscriber stream replacing the broadcast quote_loaded /
    // info_loaded / historical_loaded signals. Consumers receive a
    // QueryStore::State on every transition (loading / data / error). The
    // broadcast signals continue to fire alongside — non-migrated tabs
    // (Analysis, Technicals, News, …) keep working until their own
    // migration PR lands.

    /// Subscribe to the quote stream for `symbol`. State carries a
    /// QuoteData via `state.data.value<QuoteData>()` once available.
    void subscribe_quote(QObject* owner, const QString& symbol, query::QueryStore::Callback cb);
    /// Subscribe to the info stream for `symbol`. State carries StockInfo.
    void subscribe_info(QObject* owner, const QString& symbol, query::QueryStore::Callback cb);
    /// Subscribe to the historical-candles stream for (`symbol`, `period`).
    /// State carries QVector<Candle>.
    void subscribe_historical(QObject* owner, const QString& symbol, const QString& period,
                              query::QueryStore::Callback cb);

    /// Warm the historical cache for (`symbol`, `period`) without binding a
    /// subscriber. No-op if already cached fresh or a fetch is in flight.
    /// Used by the ER overview tab on symbol-land / period-switch to make
    /// an adjacent period (e.g. 5Y when viewing 1Y) instant on next click.
    void prefetch_historical(const QString& symbol, const QString& period);

    /// The history window the technicals compute actually uses for a requested
    /// (period, bar interval) pair.
    ///
    /// The rating will not produce a verdict without SMA 50/200, MACD and ADX
    /// warmed up, and a 1M window supplies none of them — `ta`'s ADX does not
    /// survive 23 bars at all. So the series is always computed from enough
    /// history for the warm-up: two years of daily bars, or ten years of
    /// weekly ones (a 200-period average of weekly bars is four years by
    /// itself). The consequence on the daily side is deliberate: every
    /// indicator reads off the last bar with a fixed lookback, so the sub-2y
    /// buttons agree with each other rather than differing only in how much of
    /// their warm-up had completed.
    ///
    /// The bar interval is the part that genuinely changes the answer. Weekly
    /// bars re-derive every indicator from weekly highs, lows and closes, so
    /// the rating describes the multi-month trend rather than the multi-week
    /// one — the two regularly disagree, which is the point of offering both.
    static QString technicals_history_period(const QString& requested, const QString& interval);

    /// Cache / QueryStore key for a technicals request. Derived from the
    /// floored period and the interval, so the buttons that resolve to the same
    /// window share one computed series instead of several copies of it, while
    /// daily and weekly stay independent.
    static QString technicals_key(const QString& symbol, const QString& requested, const QString& interval);

    /// Subscribe to the computed technicals stream for (`symbol`, `period`).
    /// State carries TechnicalsData. Internally delegates to fetch_technicals
    /// for the actual two-stage candles→compute chain; the QueryStore layer
    /// just routes the result back to the right subscriber.
    void subscribe_technicals(QObject* owner, const QString& symbol, const QString& period, const QString& interval,
                              query::QueryStore::Callback cb);

    /// Subscribe to the ANNUAL financial-statements stream for `symbol`.
    /// State carries FinancialsData, whose statement vectors are fiscal
    /// YEARS — `Ticker.financials`, not `quarterly_financials`. This was
    /// documented as quarterly for a long time, and the tab labelled its
    /// columns accordingly, presenting fiscal-year figures as quarters.
    void subscribe_financials(QObject* owner, const QString& symbol, query::QueryStore::Callback cb);
    /// Subscribe to the news-articles stream for `symbol`.
    /// State carries QVector<NewsArticle>.
    void subscribe_news(QObject* owner, const QString& symbol, query::QueryStore::Callback cb);
    /// Subscribe to the peer-comparison stream for (`symbol`, peer basket).
    /// State carries QVector<PeerData>. `peer_symbols` is hashed into the
    /// QueryStore key so different baskets stay independent.
    void subscribe_peers(QObject* owner, const QString& symbol, const QStringList& peer_symbols,
                         query::QueryStore::Callback cb);

    /// Subscribe to the earnings-dates stream for `symbol`. State carries
    /// QVector<EarningsEvent>. Backed by yfinance's ticker.earnings_dates;
    /// fetch is a single daemon call (~200-500ms).
    void subscribe_earnings(QObject* owner, const QString& symbol, query::QueryStore::Callback cb);

    /// One read of `symbol`'s earnings dates, from the same cache and the same
    /// daemon call as subscribe_earnings (concurrent reads share one call).
    /// Answered after this returns, never inline. `ok` = Yahoo answered (an
    /// empty `events` is a real "none"); otherwise `transient` says Yahoo
    /// refused or did not answer — never read as "no earnings" — and a
    /// non-transient failure is the ETF/index "no earnings data" case.
    struct EarningsDatesReply {
        bool ok = false;
        bool transient = false;
        QString error;
        QVector<EarningsEvent> events;
        QDateTime as_of; // when the cached copy was written; invalid = fetched just now
    };
    void read_earnings(const QString& symbol, std::function<void(const EarningsDatesReply&)> done);

    /// Subscribe to the full earnings picture for `symbol` — surprise +
    /// price-reaction history, live consensus, revision trend and forward
    /// estimates. State carries EarningsAnalysis. One daemon call (~1-2 s);
    /// backs the ER Earnings tab.
    void subscribe_earnings_analysis(QObject* owner, const QString& symbol, query::QueryStore::Callback cb);

    /// Subscribe to the call webcast + earnings release links for the print
    /// on `report_date` (ET) — IR site + EDGAR. State carries EarningsLinks.
    /// Separate from the analysis so a slow source never holds up the tab's
    /// numbers. Refreshed on the same schedule as the analysis.
    void subscribe_earnings_links(QObject* owner, const QString& symbol, const QDate& report_date,
                                  query::QueryStore::Callback cb);
    static QString earnings_links_key(const QString& symbol, const QDate& report_date) {
        return "equity:earnings_links:v3:" + symbol + ":" + report_date.toString(Qt::ISODate);
    }
    static QString earnings_analysis_key(const QString& symbol) {
        // v4: next.timestamp of a date-only print is midnight ET (was UTC
        // midnight — the day before in ET; the card said "date has passed"
        // on NVDA's print day).
        return "equity:earnings_analysis:v4:" + symbol;
    }

    /// Refetch `symbol`'s earnings analysis and links now, past every cache
    /// (the app's disk copy and the daemon's). The ↻ button; also what the
    /// schedule calls when a release lands.
    void refresh_earnings(const QString& symbol);
    /// When the earnings data for `symbol` will next refresh itself, and why
    /// ("watching for the release"); invalid when nothing is scheduled.
    QPair<QDateTime, QString> earnings_next_refresh(const QString& symbol) const;

    void fetch_financials(const QString& symbol);
    void fetch_technicals(const QString& symbol, const QString& period = "1y", const QString& interval = "1d");
    void fetch_peers(const QString& symbol, const QStringList& peer_symbols);
    void fetch_news(const QString& symbol, int count = 20);

    // ── Callback reads ────────────────────────────────────────────────────────
    // One answer to ONE caller (a workflow node, a tool), always after the call
    // returns, through the same cache and in-flight request as fetch_* — so
    // the caller gets exactly what the tab shows. A failure carries the
    // vendor's reason; it is never an empty success.

    /// `as_of`: when the statements were fetched (a cache hit keeps its write time).
    using FinancialsCallback =
        std::function<void(bool ok, const FinancialsData& data, const QString& error, const QDateTime& as_of)>;
    void read_financials(const QString& symbol, FinancialsCallback cb);

    /// `count` is a request size, as for fetch_news: a cached list for the
    /// symbol is served whatever its length (one entry per symbol, as the tab).
    using NewsCallback = std::function<void(bool ok, const QVector<NewsArticle>& articles, const QString& error,
                                            const QDateTime& as_of)>;
    void read_news(const QString& symbol, int count, NewsCallback cb);

    /// The Technicals tab's indicator compute (the daemon's
    /// compute_technicals) over caller-supplied candles — the rows the tab's
    /// rating is read from. Not cached: the candles are the caller's own.
    using RowsCallback = std::function<void(bool ok, const QJsonArray& rows, const QString& error)>;
    void compute_technicals_rows(const QJsonArray& candles, RowsCallback cb);

    /// The indicator stages the compute lost on `row` (the daemon leaves a
    /// `_<stage>_error` column instead of aborting): (stage, error), by stage.
    static QVector<QPair<QString, QString>> technicals_stage_errors(const QJsonObject& row);

    /// One statement as [{period, items}], most recent first — the JSON shape
    /// of FinancialsData every non-UI reader (MCP, workflows) hands out.
    static QJsonArray statement_json(const QVector<QPair<QString, QJsonObject>>& statement);
    /// Articles as [{title, description, url, publisher, published_date}].
    static QJsonArray news_json(const QVector<NewsArticle>& articles);

    /// TALIpp tab: fetch historical then run equity_talipp.py
    void compute_talipp(const QString& symbol, const QString& indicator, const QVariantMap& params,
                        const QString& period = "2y");

  signals:
    /// The refresh schedule for `symbol` changed (for the ↻ tooltip).
    void earnings_schedule_changed(const QString& symbol);
    /// `query` lets a listener drop a late answer to an older query.
    void search_results_loaded(QVector<finterm::services::equity::SearchResult> results, QString query);
    /// search_symbols(query) could not get an answer (Yahoo refused, timeout).
    void search_failed(QString query, QString error, bool transient);
    void quote_loaded(finterm::services::equity::QuoteData quote);
    void info_loaded(finterm::services::equity::StockInfo info);
    // period is one of "1mo", "3mo", "6mo", "1y", "5y" — receivers must
    // filter to ignore stale emissions from a different period than the
    // one currently selected (e.g. a refresh-timer reload that uses the
    // default "1y" must not overwrite a chart the user has just switched
    // to "1mo").
    void historical_loaded(QString symbol, QString period, QVector<finterm::services::equity::Candle> candles);
    void financials_loaded(finterm::services::equity::FinancialsData data);
    void technicals_loaded(finterm::services::equity::TechnicalsData data);
    void peers_loaded(QString symbol, QVector<finterm::services::equity::PeerData> peers);
    void news_loaded(QString symbol, QVector<finterm::services::equity::NewsArticle> articles);
    void talipp_result(QString indicator, QVector<double> values, QVector<qint64> timestamps);
    void error_occurred(QString symbol, QString context, QString message);

  private:
    explicit EquityResearchService(QObject* parent = nullptr);
    Q_DISABLE_COPY(EquityResearchService)

    // ── Python helpers ────────────────────────────────────────────────────────
    void run_python(const QString& script, const QStringList& args, std::function<void(bool, const QString&)> cb);
    /// Persistent yfinance daemon path — same shape as run_python but skips
    /// the ~1.5s pandas/yfinance cold-import per call. Callback receives the
    /// daemon's `result` field already parsed as a QJsonObject (or wrapped
    /// under "_value" if the action returns a non-object). `timeout_ms` is
    /// the deadline for the UI callback — raise it for actions that fan out
    /// into several upstream calls (the daemon keeps working either way).
    void run_daemon(const QString& action, const QJsonObject& payload,
                    std::function<void(bool, QJsonObject, QString)> cb,
                    int timeout_ms = python::PythonWorker::kNetworkActionTimeoutMs);

    /// In-flight request dedup. Returns true if the key was successfully
    /// acquired (caller proceeds with the daemon request). Returns false
    /// if a request for the same key is already in flight — the caller
    /// should return early; the existing in-flight request will fan out
    /// its result via the matching `*_loaded` signal so all subscribers
    /// (including this caller's tab) still get the data.
    bool acquire_inflight(const QString& key);

    /// The one bridge from a broadcast fetch_* to a single answer: the first
    /// `loaded` emission `matches` accepts goes to `on_loaded`, the first
    /// error_occurred for (`symbol`, `context`) to `on_error` — whichever comes
    /// first, once; the other is disconnected with it. Symbols compare
    /// case-insensitively on both paths. Attach before calling fetch_*.
    template <typename... Args, typename Match, typename OnLoaded>
    void bridge_once(void (EquityResearchService::*loaded)(Args...), const QString& symbol, const QString& context,
                     Match matches, OnLoaded on_loaded, std::function<void(const QString&)> on_error) {
        auto* watcher = new QObject(this);
        connect(this, loaded, watcher, [watcher, matches, on_loaded](Args... args) {
            if (!matches(args...))
                return;
            const auto done = on_loaded; // deleting the watcher destroys this lambda
            delete watcher;
            done(args...);
        });
        connect(this, &EquityResearchService::error_occurred, watcher,
                [watcher, symbol, context, on_error](const QString& s, const QString& ctx, const QString& msg) {
                    if (ctx != context || s.compare(symbol, Qt::CaseInsensitive) != 0)
                        return;
                    const auto done = on_error;
                    delete watcher;
                    done(msg);
                });
    }
    void release_inflight(const QString& key);

    /// The company info for `symbol` (the app's one info read), emitted as
    /// info_loaded (error_occurred + valid = false on a failure), handed to `done`.
    void read_info(const QString& symbol,
                   std::function<void(const StockInfo&, const services::MarketDataService::InfoReply&)> done);
    /// The market quote for `symbol`, emitted as quote_loaded (and
    /// error_occurred on a failure, with q.valid = false) and handed to `done`.
    void read_quote(const QString& symbol, std::function<void(const QuoteData&, const QDateTime&)> done);

    // ── Parsers ───────────────────────────────────────────────────────────────
    StockInfo parse_info(const QJsonObject& obj) const;
    FinancialsData parse_financials(const QJsonObject& obj) const;
    /// Builds the display rows and delegates the verdict to TechnicalRating.
    TechnicalsData parse_technicals(const QString& symbol, const QString& period, const QString& interval,
                                    const QJsonArray& rows) const;
    QVector<PeerData> parse_peers(const QJsonArray& arr) const;
    QVector<NewsArticle> parse_news(const QJsonArray& arr) const;
    QVector<EarningsEvent> parse_earnings(const QJsonArray& arr) const;
    EarningsAnalysis parse_earnings_analysis(const QJsonObject& obj) const;

    // ── Cache TTLs — delegated to CacheManager ───────────────────────────────
    static constexpr int kQuoteTtlSec = 60;
    static constexpr int kHistoricalTtlSec = 600; // daily candles stable within 10 min
    static constexpr int kTechnicalsTtlSec = 600; // computed — more expensive than raw candles

    /// Bump whenever the computed indicator set changes shape.
    ///
    /// A cached series written by an older build has whatever columns that
    /// build emitted, and the rating asks whether specific ones are present —
    /// so a pre-upgrade blob with no `sma_50` makes has_sufficient_history()
    /// fail and the panel report "not enough history to rate" over a five-year
    /// window. It ages out inside the TTL, but a wrong verdict in the first
    /// ten minutes after upgrading is exactly the impression this work exists
    /// to remove. Versioning the key retires the stale shape immediately.
    ///
    /// v3: OBV switched to the canonical flat-close-adds-zero definition and
    /// ADX/DI/ATR now emit NaN through their Wilder warm-up instead of 0.0 —
    /// both change cached values, not just columns.
    static constexpr const char* kTechnicalsSchemaTag = "v3";
    static constexpr int kNewsTtlSec = 180;
    // Annual statements change a few times a year — an hour is generous.
    static constexpr int kFinancialsTtlSec = 3600;
    // Peer fundamentals (P/E, P/B, ROE, …) move slowly — same hour-long TTL.
    static constexpr int kPeersTtlSec = 3600;
    // Earnings dates and reported results: an hour here plus the daemon's
    // five minutes left a print up to 65 minutes behind on report day.
    static constexpr int kEarningsTtlSec = 900;
    // Short on purpose. The daemon decides how often Yahoo is actually asked —
    // it keeps its own cache and shortens it to two minutes around a report —
    // so a revalidation here is usually an IPC round trip against a warm cache
    // rather than a network fetch. Holding the client copy for a quarter of an
    // hour on top of that meant a tab open across a print showed the pre-print
    // picture long after the daemon had the new one.
    // A CEILING, not the refresh rate. Earnings data is refreshed when it is
    // expected to change (EarningsRefresh.h: daily after the close, each
    // minute in a print's release window) by the schedule below; this only
    // bounds how old a copy can get if the schedule never runs. It used to be
    // 180 s, which re-fetched six Yahoo calls + 3 y of bars every 3 minutes
    // for the ~90 days between prints whenever the tab was on screen.
    static constexpr int kEarningsAnalysisTtlSec = 12 * 3600;
    // Same: a ceiling; the earnings schedule refreshes the links with the
    // analysis (and the moment a release is seen).
    static constexpr int kEarningsLinksTtlSec = 12 * 3600;

    // ── Earnings refresh schedule (EarningsRefresh.h) ─────────────────────────
    struct EarningsWatch {
        EarningsAnalysis analysis;
        QDateTime fetched_at;  // upstream (as_of), not cache-read time
        QDate release_seen;    // the cheap check found this print's 8-K
        QDateTime last_forced; // loop guard
        QString links_key;     // the links key last subscribed for the symbol
        bool sec = true;       // false: no EDGAR filings to watch — refresh instead
        QDateTime next_at;
        QString next_why;
        QTimer* timer = nullptr;
    };
    QHash<QString, EarningsWatch> earnings_watch_;
    /// Keys whose next fetch must skip the disk copy and tell the daemon `fresh`.
    QSet<QString> force_fresh_;
    void note_earnings(const QString& symbol, const EarningsAnalysis& a, const QDateTime& fetched_at);
    void replan_earnings(const QString& symbol);
    void on_earnings_due(const QString& symbol);

    // ── Earnings dates (subscribe_earnings + read_earnings) ───────────────────
    /// The cache, then one daemon call per symbol however many ask at once.
    /// A cache hit answers inline (the QueryStore fetcher wants that);
    /// read_earnings defers it.
    void load_earnings(const QString& symbol, std::function<void(const EarningsDatesReply&)> done);
    QHash<QString, QVector<std::function<void(const EarningsDatesReply&)>>> earnings_in_flight_;

    // ── In-flight dedup state ─────────────────────────────────────────────────
    QSet<QString> in_flight_keys_;

    // ── Debounce ──────────────────────────────────────────────────────────────
    static constexpr int kDebounceMs = 350;
    QTimer* search_debounce_ = nullptr;
    QString pending_query_;
};

} // namespace finterm::services::equity
