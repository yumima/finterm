#pragma once
#include "core/symbol/IGroupLinked.h"
#include "screens/IStatefulScreen.h"
#include "services/news/NewsClusterService.h"
#include "services/news/NewsMonitorService.h"
#include "services/news/NewsService.h"

#include <QHBoxLayout>
#include <QHideEvent>
#include <QSet>
#include <QSettings>
#include <QShowEvent>
#include <QSplitter>
#include <QWidget>

#include <atomic>

class QAbstractButton;

namespace finterm::screens {

class NewsCommandBar;
class NewsSidePanel;
class WhatsOnPanel;
class WeeklyBriefPanel;
class NewsFeedPanel;
class NewsDetailPanel;
class NewsTickerStrip;
class NewsPeekPane;

/// Main news screen orchestrator — redesigned 2-panel layout.
///
/// Layout (top to bottom):
///   1. Command bar (32px) — search, category/time/sort/view pills, controls
///   2. Intel strip (26px) — live stats, sentiment, monitors, deviations
///   3. Content area — optional intel drawer (280px, toggled) on the left,
///      then the feed's two panes: headline list | permanent reading pane
///   4. Ticker strip (22px) — scrolling breaking headlines
class NewsScreen : public QWidget, public IStatefulScreen, public IGroupLinked {
    Q_OBJECT
    Q_INTERFACES(finterm::IGroupLinked)
  public:
    /// NEWS › What's On › WEEKLY BRIEF (the drawer opened on it).
    void show_weekly_brief();
    explicit NewsScreen(QWidget* parent = nullptr);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "news"; }
    int state_version() const override { return 1; }

    // IGroupLinked — subscribe-only. When the group's active symbol
    // changes, the news feed's search query becomes that symbol so the
    // article list filters to mentions.
    void set_group(SymbolGroup g) override { link_group_ = g; }
    SymbolGroup group() const override { return link_group_; }
    void on_group_symbol_changed(const SymbolRef& ref) override;
    SymbolRef current_symbol() const override { return {}; }

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private slots:
    void on_category_changed(const QString& category);
    void on_time_range_changed(const QString& range);
    void on_sort_changed(const QString& sort);
    void on_view_mode_changed(const QString& mode);
    void on_search_changed(const QString& query);
    void on_refresh();

    void on_article_clicked(const services::NewsArticle& article);
    void on_cluster_clicked(const services::NewsCluster& cluster);
    void on_near_bottom();

    void on_sidebar_article_clicked(const services::NewsArticle& article);
    void on_monitor_added(const QString& label, const QStringList& keywords);
    void on_monitor_toggled(const QString& id);
    void on_monitor_deleted(const QString& id);

    void on_analyze_requested(const QString& url);
    void on_related_clicked(const services::NewsArticle& article);

    void on_drawer_toggle();
    /// A WHAT'S ON row's target (Equity Research, IPO Watch, the weekly brief)
    /// in the peek pane right of the drawer; see NewsPeekPane.
    void open_beside(const QString& screen_id, const QVariantMap& args);
    void close_peek();
    /// Content splitter sizes for a drawer of `drawer_w` (and the peek pane,
    /// when shown, `peek_w`); the feed takes the rest.
    void set_content_sizes(int drawer_w, int peek_w = -1);

  private:
    void build_ui();
    void connect_signals();
    /// Opens the INTEL drawer (and widens it to a readable width if narrower)
    /// before a DIGEST renders into it. Widen-only — never shrinks a drawer
    /// the user dragged wider.
    void ensure_drawer_open_for_digest();
    /// Proportional width for the INTEL drawer: intel : headlines : article
    /// reads 1 : 2 : 2, so the drawer takes a fifth of the content area and
    /// the feed's two panes split the rest evenly. Expressed as a fraction so
    /// it holds on any monitor rather than being tuned for one.
    int default_drawer_width() const;
    static constexpr int kDrawerFraction = 5;   // 1/5 of the content area
    static constexpr int kDrawerMinWidth = 280; // floor on narrow windows

    void refresh_data(bool force);
    void apply_filters_async();
    void update_ui_from_filtered(int generation, const QVector<services::NewsArticle>& filtered,
                                 const QVector<services::NewsCluster>& clusters, int bullish, int bearish, int neutral);
    void update_monitors();
    void compute_deviations();

    // Panels
    NewsCommandBar* command_bar_ = nullptr;
    NewsSidePanel* side_panel_ = nullptr;
    WhatsOnPanel* whats_on_ = nullptr;         ///< top of the drawer; owned by side_panel_
    WeeklyBriefPanel* weekly_brief_ = nullptr; ///< WHAT'S ON's second tab
    QAbstractButton* weekly_tab_ = nullptr;
    QWidget* build_whats_on_tabs();
    NewsPeekPane* peek_ = nullptr; ///< right of the drawer: what a WHAT'S ON row opens
    NewsFeedPanel* feed_panel_ = nullptr;
    NewsDetailPanel* detail_panel_ = nullptr;
    NewsTickerStrip* ticker_strip_ = nullptr;

    // Content area layout — holds the drag-resizable [drawer | feed] splitter.
    QHBoxLayout* content_layout_ = nullptr;
    QSplitter* content_splitter_ = nullptr;
    /// Remembered Intel-drawer width across toggles. 0 means "never sized by
    /// the user" — the drawer then opens at default_drawer_width() instead of
    /// a fixed pixel count, and only starts remembering once dragged.
    int drawer_width_ = 0;

    // State
    QVector<services::NewsArticle> all_articles_;
    QVector<services::NewsArticle> filtered_articles_;
    QVector<services::NewsCluster> clusters_;
    QString active_category_ = "ALL";
    QString time_range_ = "24H";
    QString sort_mode_ = "RELEVANCE";
    QString view_mode_ = "WIRE";
    QString search_query_;
    bool loading_ = false;
    // Bumped per refresh_data. Re-opening the screen or switching variant
    // starts a fetch without cancelling the one in flight, so the older one's
    // completion must not clear loading_ (or feed its partials into the view)
    // while the newer one is still streaming.
    int fetch_gen_ = 0;
    bool visible_ = false;
    bool first_show_ = true;

    // Generation ID for stale async result rejection
    std::atomic<int> filter_generation_{0};

    // Lazy loading — initial page + lazy-loader chunk. 200 rows in the
    // single headline list comfortably overfills any monitor; near_bottom
    // keeps appending PAGE_SIZE more as the user scrolls.
    int visible_article_count_ = 200;
    static constexpr int PAGE_SIZE = 200;

    // Deviation baseline
    struct CategoryBaseline {
        double mean_count = 0;
        double stddev = 0;
        QVector<int> hourly_counts;
    };
    QMap<QString, CategoryBaseline> baselines_;
    // Hour bucket (epoch secs / 3600) of the last baseline sample; the
    // baseline takes one sample per hour, not one per filter/refresh call.
    int64_t last_baseline_bucket_ = -1;
    // Set once the baseline has been seeded from the hourly buckets of the
    // articles already loaded, so alerts don't wait 24h of uptime.
    bool baseline_seeded_ = false;

    // Notification dedup
    QSet<QString> notified_breaking_;
    QSet<QString> notified_monitors_;
    QSet<QString> notified_deviations_;
    QSet<QString> notified_flash_;

    // Breaking/FLASH alerts (the banner's sound and the notification pushes)
    // fire only for stories PUBLISHED since the screen was last shown.
    // Everything already in the feed on open is backlog — every feed carries
    // some FLASH/URGENT-keyword headline, so alerting on it dinged and
    // re-pushed old stories on every open. Decided on the article's own
    // timestamp, not on ids: parse_rss_xml mints a fresh id per fetch, so an
    // id-based "seen" set calls the whole backlog new on every refresh.
    // Undated items (sort_ts 0) never alert.
    int64_t alert_since_ts_ = 0;
    // Keys of items stamped in the future (a feed in the wrong timezone). They
    // are claimed the first time they are seen, or they would turn "fresh"
    // hours later when the clock reaches their timestamp.
    QSet<QString> future_dated_;
    static constexpr int64_t kAlertMaxAgeSec = 3600;
    static constexpr int64_t kAlertFutureSlackSec = 300;
    bool is_alertable(const services::NewsArticle& a, int64_t now) const;
    // Dedup key for the notified_* sets, stable across fetches for the same
    // reason (the link, else the headline).
    static QString alert_key(const services::NewsArticle& a);
    // True when `a` is alertable and its key was not in `notified`; claims the
    // key either way so the next pass does not ask again.
    bool claim_alert(QSet<QString>& notified, const services::NewsArticle& a, int64_t now);

    // Debounced DB seen-writes
    QTimer* seen_flush_timer_ = nullptr;
    QSet<QString> pending_seen_ids_;

    // Single QSettings handle reused for every filter write. The old pattern
    // (one local `QSettings s;` per handler) re-opened and re-parsed the INI
    // file on every keystroke / pill click — 5–30 ms per change on slow
    // disks. We modify in memory here and sync() only on the trailing edge
    // of `settings_write_debounce_` so a rapid burst of changes collapses to
    // a single disk write. QSettings auto-syncs on destruction so the final
    // value still persists if the user quits before the debounce fires.
    QSettings settings_;
    QTimer* settings_write_debounce_ = nullptr;
    void schedule_settings_write();

    // Active variant for feed filtering
    QString active_variant_ = "FULL";

    // Symbol group link — SymbolGroup::None when unlinked.
    SymbolGroup link_group_ = SymbolGroup::None;

    // Portfolio (PTF) filter state. Holdings are loaded once on first show
    // and refreshed each time apply_filters_async runs, so adds/removes via
    // the Portfolio screen reflect here on the next feed update without
    // needing an explicit signal.
    bool portfolio_filter_active_ = false;
    QSet<QString> portfolio_tickers_; // uppercased symbols
    void reload_portfolio_holdings();

    // TL;DR / DIGEST — guards against overlapping LlmService calls while a
    // request is in flight (we can't abort mid-stream, so the gate also
    // prevents the user from racing themselves into duplicate work).
    //
    // Always flip it through set_tldr_in_flight(): the flag is shared by both
    // buttons and the only feedback for "ignored, one is already running" is
    // that nothing happens. A single missed completion callback therefore used
    // to disable both briefs for the rest of the session with no way back and
    // no clue why. The watchdog guarantees it clears even if a stream dies
    // without ever reporting done.
    bool tldr_in_flight_ = false;
    /// Bumped per TL;DR request. A superseded request's early top half must not
    /// prewarm read-aloud for a brief that will never be shown.
    int tldr_request_gen_ = 0;
    /// One-shot: the opening brief is generated the first time a COMPLETE
    /// filtered feed lands, not on every filter change. Otherwise typing in the search box or
    /// switching category would fire an LLM request per keystroke.
    bool auto_tldr_done_ = false;
    QTimer* tldr_watchdog_ = nullptr;
    void set_tldr_in_flight(bool in_flight);
    static constexpr int kBriefWatchdogMs = 180000;
    // Same gate for AI Analyze: local-LLM analysis can exceed the button's
    // re-enable timeout, so guard against launching a second concurrent run.
    QString analyzing_url_; // "" = none running
    QStringList analyze_queue_;
};

} // namespace finterm::screens
