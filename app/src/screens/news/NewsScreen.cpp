#include "screens/news/NewsScreen.h"

#include "ai_chat/Degeneracy.h"
#include "ai_chat/LlmService.h"
#include "core/events/EventBus.h"
#include "core/keys/KeyConfigManager.h"
#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "core/symbol/SymbolDragSource.h"
#include "screens/equity_research/EquityResearchScreen.h"
#include "screens/news/NewsCommandBar.h"
#include "screens/news/NewsDetailPanel.h"
#include "screens/news/NewsFeedPanel.h"
#include "screens/news/NewsPeekPane.h"
#include "screens/news/NewsSidePanel.h"
#include "screens/news/NewsTickerStrip.h"
#include "screens/news/WeeklyBriefPanel.h"
#include "screens/news/WhatsOnPanel.h"
#include "screens/pre_ipo/IpoWatchView.h"
#include "screens/social/SocialScreen.h"
#include "services/news/NewsCategories.h"
#include "services/news/NewsRegions.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/NewsArticleRepository.h"
#include "storage/repositories/PortfolioRepository.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/theme/StyleSheets.h"
#include "ui/theme/Theme.h"

#include <QButtonGroup>
#include <QDateTime>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <optional>

namespace finterm::screens {

namespace {

// Stories per AI brief, shared by TL;DR and DIGEST so the two surfaces stay
// the same size as well as the same shape. Twenty distinct stories is already
// more than either output names; the number bounds prompt size, while coverage
// is protected separately by the per-category guarantee in the selection.
constexpr int kBriefStoryCount = 20;

// Company-name and product aliases for a given ticker. The news tagger
// (services/news/NewsTickers.h) only tags on evidence — a cashtag, exchange
// context or a short list of well-known symbols — and financial reporting almost
// always uses the company name ("Apple") instead, so the tagger misses
// the bulk of real signal. The PTF filter therefore augments the tag
// intersection with a regex pass over headline+summary using these
// aliases for every active portfolio symbol. Only symbols that are
// commonly discussed by name are included; for everything else the
// fallback is to match the ticker itself as a word.
const QStringList& portfolio_aliases(const QString& sym_upper) {
    static const QHash<QString, QStringList> map = {
        {"AAPL", {"Apple"}},
        {"AMZN", {"Amazon"}},
        {"GOOG", {"Google", "Alphabet"}},
        {"GOOGL", {"Google", "Alphabet"}},
        {"NVDA", {"Nvidia", "NVIDIA"}},
        {"PLTR", {"Palantir"}},
        {"AVGO", {"Broadcom"}},
        {"BRK-B", {"Berkshire"}},
        {"BRK.B", {"Berkshire"}},
        {"ARM", {"Arm Holdings", "Arm Ltd"}},
        {"IONQ", {"IonQ"}},
        {"MSFT", {"Microsoft"}},
        {"META", {"Meta Platforms", "Facebook"}},
        {"TSLA", {"Tesla"}},
        {"AMD", {"Advanced Micro Devices"}},
    };
    static const QStringList empty;
    auto it = map.find(sym_upper);
    return it == map.end() ? empty : it.value();
}

// Build a single combined regex over the portfolio symbols + their
// company-name aliases. Bare symbols are matched case-sensitively (via
// the inline `(?-i:...)` modifier) because tickers like ARM, CAR, or
// CART are also common English words — only the all-caps form is
// meaningful as a ticker reference. Aliases ("Apple", "Nvidia") are
// matched case-insensitively. Returns an invalid regex if the set
// yields no usable alternatives.
QRegularExpression build_portfolio_text_regex(const QSet<QString>& ptf_tickers) {
    if (ptf_tickers.isEmpty())
        return QRegularExpression{};
    QStringList alternatives;
    for (const auto& sym : ptf_tickers) {
        // Symbol itself — only worth checking if it can match the
        // \w-boundary form (i.e., no hyphen/dot). Hyphenated symbols
        // like BRK-B are caught via their alias entry instead.
        if (!sym.contains('-') && !sym.contains('.')) {
            alternatives << QStringLiteral("(?-i:\\b%1\\b)").arg(QRegularExpression::escape(sym));
        }
        for (const auto& a : portfolio_aliases(sym))
            alternatives << QStringLiteral("\\b%1\\b").arg(QRegularExpression::escape(a));
    }
    if (alternatives.isEmpty())
        return QRegularExpression{};
    QRegularExpression re("(?:" + alternatives.join("|") + ")", QRegularExpression::CaseInsensitiveOption);
    re.optimize();
    return re;
}

} // namespace

NewsScreen::NewsScreen(QWidget* parent) : QWidget(parent) {
    setObjectName("newsScreen");
    LOG_INFO("NewsScreen", "Applying news_screen_styles");
    setStyleSheet(ui::styles::news_screen_styles());
    LOG_INFO("NewsScreen", "news_screen_styles applied");

    // Restore persistent preferences. Read once via the member QSettings —
    // subsequent writes (filter changes) reuse this handle so we don't pay
    // the INI open/parse cost on every keystroke / pill click.
    // Category is deliberately NOT restored — the news screen always opens on
    // ALL. A category filter is a transient drill-down, not a preference: a
    // stale MKT from some previous session silently hid most of the feed and
    // read as "the news screen stopped fetching articles". Time range, sort
    // and view mode below are genuine preferences and do persist.
    active_category_ = QStringLiteral("ALL");
    time_range_ = settings_.value("news/time_range", "24H").toString();
    sort_mode_ = settings_.value("news/sort_mode", "RELEVANCE").toString();
    view_mode_ = settings_.value("news/view_mode", "WIRE").toString();

    // Debounce filter-write storms — a user clicking through pill options
    // generates a burst of setValue() calls. We coalesce the resulting
    // disk write into one sync() on the trailing edge.
    settings_write_debounce_ = new QTimer(this);
    settings_write_debounce_->setSingleShot(true);
    settings_write_debounce_->setInterval(500);
    connect(settings_write_debounce_, &QTimer::timeout, this, [this]() { settings_.sync(); });

    build_ui();
    connect_signals();

    // Drop a symbol anywhere on the News screen to filter the feed by that
    // ticker. Reuses the search-query pipeline so caching/highlighting stay
    // coherent with keyword search.
    symbol_dnd::installDropFilter(this, [this](const SymbolRef& ref, SymbolGroup) {
        if (ref.is_valid())
            on_search_changed(ref.symbol);
    });

    LOG_INFO("NewsScreen", "News screen constructed (no data fetch in constructor)");
}

void NewsScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Command bar with integrated intel strip (32px + 26px = 58px total)
    command_bar_ = new NewsCommandBar(this);
    root->addWidget(command_bar_);

    // Content area — horizontal layout: [drawer?] [headline list | detail]
    auto* content_widget = new QWidget(this);
    content_widget->setObjectName("newsContentArea");
    content_layout_ = new QHBoxLayout(content_widget);
    content_layout_->setContentsMargins(0, 0, 0, 0);
    content_layout_->setSpacing(0);

    // Horizontal splitter so the Intel drawer is drag-resizable against the
    // feed — standard Qt handle, no width hard-locked.
    content_splitter_ = new QSplitter(Qt::Horizontal, content_widget);
    content_splitter_->setObjectName("newsContentSplitter");
    content_splitter_->setChildrenCollapsible(false);

    // Intel drawer (left, hidden by default; opens to ~280px, resizable).
    side_panel_ = new NewsSidePanel(content_widget);
    whats_on_ = new WhatsOnPanel;
    weekly_brief_ = new WeeklyBriefPanel;
    side_panel_->set_whats_on(build_whats_on_tabs());
    content_splitter_->addWidget(side_panel_);

    // Peek pane (hidden until a WHAT'S ON row opens something): right of the
    // drawer, so the opened view sits beside the list it came from.
    peek_ = new NewsPeekPane(content_widget);
    peek_->hide();
    content_splitter_->addWidget(peek_);

    // Feed panel (fills remaining space). It hosts a two-pane splitter:
    // the headline list on the left, the article reading pane permanently
    // docked on the right. Previously the feed fanned headlines across two
    // columns with the detail pane summoned between them on click.
    feed_panel_ = new NewsFeedPanel(content_widget);
    content_splitter_->addWidget(feed_panel_);

    detail_panel_ = new NewsDetailPanel(content_widget);
    feed_panel_->set_detail_widget(detail_panel_);

    // 1 : 4 so the intel : headlines : article ratio of 1 : 2 : 2 SURVIVES a
    // window resize (the feed splits its 4 evenly). The drawer was previously
    // stretch 0, which pinned it to a pixel width and gave the feed every
    // added pixel — the ratio then held only at the instant it was seeded and
    // drifted apart as soon as the window changed size. Stretch factors are
    // not a lock: dragging the handle still overrides them.
    content_splitter_->setStretchFactor(0, 1);
    content_splitter_->setStretchFactor(1, 3); // peek pane, when shown
    content_splitter_->setStretchFactor(2, 4);
    content_layout_->addWidget(content_splitter_);

    root->addWidget(content_widget, 1);

    // Ticker strip (22px)
    ticker_strip_ = new NewsTickerStrip(this);
    root->addWidget(ticker_strip_);
}

void NewsScreen::connect_signals() {
    // Command bar
    connect(command_bar_, &NewsCommandBar::category_changed, this, &NewsScreen::on_category_changed);
    connect(command_bar_, &NewsCommandBar::time_range_changed, this, &NewsScreen::on_time_range_changed);
    connect(command_bar_, &NewsCommandBar::sort_changed, this, &NewsScreen::on_sort_changed);
    connect(command_bar_, &NewsCommandBar::view_mode_changed, this, &NewsScreen::on_view_mode_changed);
    connect(command_bar_, &NewsCommandBar::search_changed, this, &NewsScreen::on_search_changed);
    connect(command_bar_, &NewsCommandBar::refresh_clicked, this, &NewsScreen::on_refresh);
    connect(command_bar_, &NewsCommandBar::drawer_toggle_requested, this, &NewsScreen::on_drawer_toggle);
    // BREAKING counter click → switch the feed to clusters view, where the
    // breaking clusters sort to the top (cluster_articles() in
    // NewsClusterService promotes is_breaking ahead of everything else).
    // Gives the user a one-click jump from "8 BREAKING" → seeing what
    // those 8 are.
    connect(command_bar_, &NewsCommandBar::breaking_filter_requested, this,
            [this]() { on_view_mode_changed(QStringLiteral("CLUSTERS")); });
    // "X NEW" click — back-out from the BREAKING/clusters view to the
    // default WIRE feed. Gives the user a one-click escape from the
    // alert filter without hunting for the WIRE pill.
    connect(command_bar_, &NewsCommandBar::unseen_clicked, this,
            [this]() { on_view_mode_changed(QStringLiteral("WIRE")); });

    // PTF pill — toggle the holdings-intersection filter. apply_filters_async
    // refreshes portfolio_tickers_ on every pass, so a user who just added a
    // position via the Portfolio screen sees their change reflected without
    // any cross-screen signal contract.
    connect(command_bar_, &NewsCommandBar::portfolio_filter_toggled, this, [this](bool active) {
        portfolio_filter_active_ = active;
        visible_article_count_ = PAGE_SIZE;
        apply_filters_async();
    });

    // DIGEST — a broader, fuller AI read of the WHOLE feed (top ~30 across
    // all_articles_, not just the current filtered view — that concise brief is
    // the command-row TL;DR).
    //
    // Renders into the INTEL drawer, not the reading pane: the button lives on
    // the INTEL strip, so its output belongs in the pane that strip owns.
    // Results appearing where the control is beats hunting for them, and it
    // also decouples the two briefs — a whole-feed DIGEST can sit on the left
    // while a filtered TL;DR is read on the right, which the old shared
    // surface made impossible.
    connect(command_bar_, &NewsCommandBar::tldr_clicked, this, [this]() {
        if (tldr_in_flight_)
            return;
        // Make sure the output is actually on screen before generating into it.
        ensure_drawer_open_for_digest();
        if (all_articles_.isEmpty()) {
            // Surface the empty-feed case instead of silently no-op'ing.
            side_panel_->show_digest(QStringLiteral("No headlines yet. Refresh the feed and try again."));
            return;
        }
        if (!finterm::ai_chat::LlmService::instance().is_configured()) {
            side_panel_->show_digest(QStringLiteral("LLM not configured. Open Settings -> AI Chat to add an API key."));
            return;
        }
        set_tldr_in_flight(true);
        side_panel_->show_digest_loading();

        // DIGEST and TL;DR are the same brief over different scopes — the whole
        // feed versus the filtered view — so they go through the same pipeline.
        // They used to be two prompts written months apart, and they had drifted
        // into disagreeing about almost everything that matters: DIGEST allowed
        // four categories to TL;DR's six, carried its own copy of the grounding
        // rules and its own category list, and was fed thirty raw headlines off
        // the top of the feed with no deduplication. Two surfaces answering the
        // same question differently is not a feature, and the weaker of the two
        // was the one labelled "the whole market".
        //
        // The streaming render goes with it. The pipeline fetches article bodies
        // before it can write anything, so there is no first token to stream at
        // the point the old code started rendering, and the drawer already shows
        // a "Generating digest…" placeholder for exactly this wait.
        QPointer<NewsScreen> digest_self = this;
        services::NewsService::instance().summarize_headlines(
            all_articles_, kBriefStoryCount, [digest_self](bool ok, QString summary) {
                if (!digest_self)
                    return;
                digest_self->set_tldr_in_flight(false);
                if (ok && !summary.trimmed().isEmpty()) {
                    digest_self->side_panel_->show_digest(summary);
                    return;
                }
                // Say why. A bare "unavailable" is indistinguishable between
                // "the local model isn't running", "it timed out" and "it
                // returned nothing", and the reason was only ever logged.
                digest_self->side_panel_->show_digest(
                    finterm::ai_chat::LlmService::instance().is_configured()
                        ? QStringLiteral("**Digest unavailable.** The model returned nothing — "
                                         "check that hearth is running and the chat model is loaded.")
                        : QStringLiteral("**Digest unavailable.** No LLM is configured. "
                                         "Open Settings -> AI Chat."));
            });
    });

    // Feed panel
    connect(feed_panel_, &NewsFeedPanel::article_clicked, this, &NewsScreen::on_article_clicked);
    connect(feed_panel_, &NewsFeedPanel::cluster_clicked, this, &NewsScreen::on_cluster_clicked);
    connect(feed_panel_, &NewsFeedPanel::near_bottom, this, &NewsScreen::on_near_bottom);

    // Side panel (drawer)
    connect(whats_on_, &WhatsOnPanel::article_clicked, this, &NewsScreen::on_sidebar_article_clicked);
    connect(whats_on_, &WhatsOnPanel::open_beside, this, &NewsScreen::open_beside);
    connect(weekly_brief_, &WeeklyBriefPanel::open_beside, this, &NewsScreen::open_beside);
    connect(peek_, &NewsPeekPane::close_requested, this, &NewsScreen::close_peek);
    connect(side_panel_, &NewsSidePanel::article_clicked, this, &NewsScreen::on_sidebar_article_clicked);
    connect(side_panel_, &NewsSidePanel::monitor_added, this, &NewsScreen::on_monitor_added);
    connect(side_panel_, &NewsSidePanel::monitor_toggled, this, &NewsScreen::on_monitor_toggled);
    connect(side_panel_, &NewsSidePanel::monitor_deleted, this, &NewsScreen::on_monitor_deleted);
    connect(side_panel_, &NewsSidePanel::close_requested, this, &NewsScreen::on_drawer_toggle);

    // Detail reading pane (permanent right pane)
    connect(detail_panel_, &NewsDetailPanel::analyze_requested, this, &NewsScreen::on_analyze_requested);
    connect(detail_panel_, &NewsDetailPanel::bookmark_requested, this, [this](const services::NewsArticle& article) {
        // Off the UI thread: a fetch's store may hold the database. A story
        // shown from the cache may not be stored yet: store it first.
        // The saved list comes back on this screen's thread, and not at all
        // once the screen is gone (the continuation's context).
        (void)QtConcurrent::run([article]() -> std::optional<QVector<services::NewsArticle>> {
            auto& repo = finterm::NewsArticleRepository::instance();
            auto stored = repo.insert_new({article});
            auto toggled = stored.is_ok() ? repo.toggle_saved(article.id) : Result<bool>::err(stored.error());
            if (toggled.is_err()) {
                LOG_WARN("NewsScreen", QString("bookmark failed: %1").arg(QString::fromStdString(toggled.error())));
                return std::nullopt;
            }
            auto saved = repo.load_saved();
            if (saved.is_err())
                return std::nullopt;
            return saved.value();
        }).then(this, [this](const std::optional<QVector<services::NewsArticle>>& list) {
            if (list)
                side_panel_->update_saved(*list);
        });
    });

    // RTL toggle
    connect(command_bar_, &NewsCommandBar::rtl_toggled, this, []() { ui::set_rtl(!ui::is_rtl()); });

    // Variant selector
    connect(command_bar_, &NewsCommandBar::variant_changed, this, [this](const QString& variant) {
        active_variant_ = variant;
        ScreenStateManager::instance().notify_changed(this);
        on_refresh();
    });

    // Language filter
    connect(command_bar_, &NewsCommandBar::language_filter_changed, this, [this](const QString& lang) {
        Q_UNUSED(lang);
        apply_filters_async();
    });

    // Brief watchdog — clears the shared TL;DR/DIGEST gate if a request dies
    // without delivering a completion callback. Without this a single dropped
    // stream leaves both buttons permanently inert.
    tldr_watchdog_ = new QTimer(this);
    tldr_watchdog_->setSingleShot(true);
    connect(tldr_watchdog_, &QTimer::timeout, this, [this]() {
        if (!tldr_in_flight_)
            return;
        LOG_WARN("NewsScreen", "brief watchdog fired — clearing a stuck in-flight gate");
        set_tldr_in_flight(false);
    });

    // Debounced DB seen-write timer
    seen_flush_timer_ = new QTimer(this);
    seen_flush_timer_->setInterval(1000);
    seen_flush_timer_->setSingleShot(true);
    connect(seen_flush_timer_, &QTimer::timeout, this, [this]() {
        if (pending_seen_ids_.isEmpty())
            return;
        const QSet<QString> ids = std::move(pending_seen_ids_);
        pending_seen_ids_.clear();
        // A read mark is a column on the stored story: store the story first
        // (one read before its fetch's store commits, or shown from the cache).
        QVector<services::NewsArticle> read;
        for (const auto& a : std::as_const(all_articles_))
            if (ids.contains(a.id))
                read.append(a);
        (void)QtConcurrent::run([ids, read]() {
            auto& repo = finterm::NewsArticleRepository::instance();
            repo.insert_new(read);
            for (const auto& id : ids)
                repo.mark_seen(id);
            LOG_DEBUG("NewsScreen", QString("Flushed %1 seen IDs to DB").arg(ids.size()));
        });
    });

    // Scroll-based seen tracking. The panel walks the headline list's
    // viewport and reports the article ids that became visible.
    connect(feed_panel_->list_view()->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        feed_panel_->mark_visible_seen(pending_seen_ids_);
        if (!pending_seen_ids_.isEmpty())
            seen_flush_timer_->start();
    });

    // Summarize button
    connect(command_bar_, &NewsCommandBar::summarize_clicked, this, [this]() {
        // Share the in-flight flag with the TL;DR button: both render into the
        // same detail-panel TL;DR surface, so one must finish before the other
        // starts — otherwise a double-click fans out duplicate LLM requests or
        // two briefs clobber each other in the shared label.
        if (tldr_in_flight_)
            return;
        // TL;DR briefs what the user is actually looking at — the filtered
        // view. That is the whole point of having it alongside DIGEST, which
        // reads the entire feed regardless of filters. Collapsing the two
        // would leave no way to brief a drill-down.
        //
        // The confusion this caused was never about scope, it was that the
        // scope was invisible: a stale MKT filter made the brief cover 28 of
        // several hundred articles with nothing on screen saying so. Fixed at
        // both ends — the category no longer persists across sessions (see the
        // constructor), and the section title below names the active scope.
        // Say so rather than doing nothing. The DIGEST path already reports its
        // empty-feed case; this one returned silently, which is indistinguishable
        // from a broken button — the exact failure mode that made the stranded
        // in-flight gate so hard to diagnose.
        if (filtered_articles_.isEmpty()) {
            // Say it without taking the pane. There is no brief to show, so
            // evicting the story the reader has open — headline, body,
            // analysis and all — to display one sentence is a worse answer
            // than the sentence alone.
            detail_panel_->show_brief_unavailable(
                QStringLiteral("No articles in the current view to brief. Widen the filters or "
                               "refresh the feed."),
                (active_category_ == "ALL") ? QStringLiteral("TL;DR")
                                            : QStringLiteral("TL;DR — %1").arg(active_category_));
            return;
        }
        set_tldr_in_flight(true);

        // "TL;DR" when unfiltered, "TL;DR — MKT" when drilled in, so the brief
        // can never be mistaken for a read of the whole market.
        const QString scope_title =
            (active_category_ == "ALL") ? QStringLiteral("TL;DR") : QStringLiteral("TL;DR — %1").arg(active_category_);

        // Render the brief in the detail panel's TL;DR section (a proper, full-size
        // surface that opens the panel) instead of cramming it into the 60px
        // command bar, where it overlapped the INTEL strip.
        detail_panel_->show_tldr_loading(scope_title);

        // Twenty STORIES, not twenty headlines — summarize_headlines clusters
        // the pool first, so this is twenty distinct things that happened
        // rather than twenty rows off the top of a feed that may hold six
        // copies of one of them. The whole filtered pool goes in; narrowing
        // the input here would re-impose the sampling cap the pipeline exists
        // to remove, since a category absent from the sample is a category the
        // breakdown cannot name however generous the prompt is.
        QPointer<NewsScreen> self = this;
        const int request_gen = ++tldr_request_gen_;
        services::NewsService::instance().summarize_headlines(
            filtered_articles_, kBriefStoryCount,
            [self, scope_title](bool ok, QString summary) {
                if (!self)
                    return;
                self->set_tldr_in_flight(false);
                // Treat ok-but-empty as a failure so the panel doesn't stay stuck on
                // "Generating brief…" (show_tldr_summary hides the section on empty).
                const bool have_text = ok && !summary.trimmed().isEmpty();
                if (have_text) {
                    self->detail_panel_->show_tldr_summary(summary, scope_title);
                    return;
                }
                // Say why. This used to render a bare "AI brief is unavailable
                // right now", which is indistinguishable between "the local model
                // isn't running", "it timed out" and "it returned nothing" — the
                // reason was logged but never shown, so the one person who could
                // act on it never saw it.
                const QString why = finterm::ai_chat::LlmService::instance().is_configured()
                                        ? QStringLiteral("The local model returned nothing — check that hearth is "
                                                         "running and the chat model is loaded.")
                                        : QStringLiteral("No LLM is configured. Open Settings -> AI Chat.");
                // The user opened an article while the model was working: this
                // notice is about a brief they have left, so drop it.
                if (!self->detail_panel_->brief_pending())
                    return;
                // Same reasoning as the empty-feed branch: a one-line failure
                // notice is not worth evicting the story the reader has open.
                self->detail_panel_->show_brief_unavailable(QStringLiteral("**AI brief unavailable.** %1").arg(why),
                                                            scope_title);
            },
            // The top half lands while the category breakdown is still being
            // written: start synthesising the read-aloud's opening now, so the
            // speaker plays at once when the brief appears.
            [self, request_gen](const QString& top) {
                if (self && request_gen == self->tldr_request_gen_ && self->detail_panel_->brief_pending())
                    self->detail_panel_->prewarm_brief(top);
            });
    });
    connect(detail_panel_, &NewsDetailPanel::related_article_clicked, this, &NewsScreen::on_related_clicked);

    // Ticker strip
    connect(ticker_strip_, &NewsTickerStrip::article_clicked, this, &NewsScreen::on_article_clicked);

    // Service auto-refresh
    connect(&services::NewsService::instance(), &services::NewsService::articles_updated, this,
            [this](QVector<services::NewsArticle> articles) {
                if (!visible_)
                    return;
                all_articles_ = std::move(articles);
                apply_filters_async();
            });

    // Keyboard shortcuts via KeyConfigManager
    auto& km = KeyConfigManager::instance();

    auto* act_next = km.action(KeyAction::NewsNext);
    act_next->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(act_next);
    connect(act_next, &QAction::triggered, this, [this]() { feed_panel_->select_next(); });

    auto* act_prev = km.action(KeyAction::NewsPrev);
    act_prev->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(act_prev);
    connect(act_prev, &QAction::triggered, this, [this]() { feed_panel_->select_previous(); });

    auto* act_open = km.action(KeyAction::NewsOpen);
    act_open->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(act_open);
    connect(act_open, &QAction::triggered, this, [this]() {
        auto article = feed_panel_->current_article();
        if (!article.link.isEmpty())
            QDesktopServices::openUrl(QUrl(article.link));
    });

    auto* act_close = km.action(KeyAction::NewsClose);
    act_close->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(act_close);
    connect(act_close, &QAction::triggered, this, [this]() {
        // The reading pane is permanent now, so ESC has one job: close the
        // Intel drawer. Single path — closes + remembers width + syncs the
        // INTEL button.
        if (side_panel_->is_drawer_open())
            on_drawer_toggle();
    });
}

// ── Lifecycle ───────────────────────────────────────────────────────────────

void NewsScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    visible_ = true;
    // Whatever was published before this open is backlog, not an alert — even
    // after hours on another screen (see alert_since_ts_).
    alert_since_ts_ = QDateTime::currentSecsSinceEpoch();
    ticker_strip_->resume();
    services::NewsService::instance().start_auto_refresh();
    services::NewsService::instance().connect_live_feed();

    if (first_show_) {
        first_show_ = false;

        finterm::NewsArticleRepository::instance().ensure_seen_column();
        finterm::NewsArticleRepository::instance().ensure_saved_column();

        int64_t since_ts = QDateTime::currentSecsSinceEpoch() - (30LL * 86400);
        auto seen_result = finterm::NewsArticleRepository::instance().load_seen_ids(since_ts);
        if (seen_result.is_ok()) {
            for (const auto& id : seen_result.value())
                feed_panel_->model()->mark_seen(id);
        }

        auto saved_result = finterm::NewsArticleRepository::instance().load_saved();
        if (saved_result.is_ok())
            side_panel_->update_saved(saved_result.value());

        // Open the INTEL drawer by default. It carries the stats, monitors,
        // categories and now the DIGEST output, so starting closed hid a whole
        // pane's worth of the screen behind a button most sessions never
        // pressed. Only on first show — a user who closes it keeps it closed
        // for the rest of the session, and restore_state() (below) wins when a
        // saved session says otherwise.
        // Deferred a turn: at first show the content splitter has no geometry
        // yet, so default_drawer_width() would fall back to its floor and the
        // proportional seed would be computed against a width of zero.
        QTimer::singleShot(0, this, [this]() {
            if (!side_panel_->is_drawer_open())
                on_drawer_toggle();
        });
    }

    // Force-fresh on every tab activation — user re-opening NEWS expects to
    // see the latest articles, not whatever was last loaded.
    on_refresh();
}

void NewsScreen::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    visible_ = false;
    ticker_strip_->pause();
    services::NewsService::instance().stop_auto_refresh();
    services::NewsService::instance().disconnect_live_feed();
    filter_generation_.fetch_add(1, std::memory_order_relaxed);
}

// ── Slots ───────────────────────────────────────────────────────────────────

void NewsScreen::on_category_changed(const QString& category) {
    active_category_ = category;
    visible_article_count_ = PAGE_SIZE;
    // Not persisted — see the constructor. The screen always reopens on ALL.
    // Still recorded in save_state() so a restored *session* keeps the
    // drill-down the user was in.
    ScreenStateManager::instance().notify_changed(this);
    apply_filters_async();
}

void NewsScreen::on_time_range_changed(const QString& range) {
    time_range_ = range;
    visible_article_count_ = PAGE_SIZE;
    settings_.setValue("news/time_range", range);
    schedule_settings_write();
    ScreenStateManager::instance().notify_changed(this);
    apply_filters_async();
}

void NewsScreen::on_sort_changed(const QString& sort) {
    sort_mode_ = sort;
    settings_.setValue("news/sort_mode", sort);
    schedule_settings_write();
    ScreenStateManager::instance().notify_changed(this);
    apply_filters_async();
}

void NewsScreen::on_view_mode_changed(const QString& mode) {
    view_mode_ = mode;
    settings_.setValue("news/view_mode", mode);
    schedule_settings_write();
    ScreenStateManager::instance().notify_changed(this);
    feed_panel_->model()->set_view_mode(mode);
}

void NewsScreen::schedule_settings_write() {
    // Trailing-edge debounce. Rapid filter changes (pill spam, dropdown
    // walking) collapse into a single sync() 500ms after the last edit;
    // the QSettings destructor still syncs on quit so the latest value
    // always persists.
    if (settings_write_debounce_)
        settings_write_debounce_->start();
}

void NewsScreen::on_search_changed(const QString& query) {
    search_query_ = query;
    visible_article_count_ = PAGE_SIZE;
    ScreenStateManager::instance().notify_changed(this);
    apply_filters_async();
}

void NewsScreen::on_group_symbol_changed(const SymbolRef& ref) {
    if (!ref.is_valid())
        return;
    // Route through the same pipeline the search box uses so caching,
    // highlighting, and notifications stay consistent. We don't touch
    // the command bar's text box — the search query is the data-layer
    // filter, which is what drives feed filtering.
    on_search_changed(ref.symbol);
}

// Drop hook installed in the constructor below is wired via symbol_dnd —
// see constructor edits for the installDropFilter call that forwards to
// on_search_changed().

void NewsScreen::on_refresh() {
    refresh_data(true);
}

void NewsScreen::on_article_clicked(const services::NewsArticle& article) {
    close_peek(); // the detail pane needs its room back
    // Any previous TL;DR brief belongs to the feed snapshot the user clicked
    // it for — once they navigate to a specific article, the brief is stale.
    // Hide it so the detail pane reflects the chosen article cleanly.
    detail_panel_->hide_tldr();
    detail_panel_->show_article(article);
    feed_panel_->set_selected(article.id);

    // Find related articles from the same cluster
    for (const auto& cluster : clusters_) {
        if (cluster.lead_article.id == article.id ||
            std::any_of(cluster.articles.begin(), cluster.articles.end(),
                        [&](const services::NewsArticle& a) { return a.id == article.id; })) {
            QVector<services::NewsArticle> related;
            for (const auto& a : cluster.articles) {
                if (a.id != article.id)
                    related.append(a);
            }
            detail_panel_->show_related(related);
            break;
        }
    }

    // Check monitor matches for this article
    auto monitors = services::NewsMonitorService::instance().get_monitors();
    QVector<QPair<services::NewsMonitor, QStringList>> article_matches;
    for (const auto& monitor : monitors) {
        if (!monitor.enabled)
            continue;
        for (const auto& kw : monitor.keywords) {
            if (article.headline.contains(kw, Qt::CaseInsensitive) ||
                article.summary.contains(kw, Qt::CaseInsensitive)) {
                QStringList matched_kws;
                for (const auto& k : monitor.keywords) {
                    if (article.headline.contains(k, Qt::CaseInsensitive) ||
                        article.summary.contains(k, Qt::CaseInsensitive))
                        matched_kws.append(k);
                }
                article_matches.append({monitor, matched_kws});
                break;
            }
        }
    }
    detail_panel_->show_monitor_matches(article_matches);
}

void NewsScreen::on_cluster_clicked(const services::NewsCluster& cluster) {
    close_peek(); // the detail pane needs its room back
    detail_panel_->show_article(cluster.lead_article);

    QVector<services::NewsArticle> related;
    for (const auto& a : cluster.articles) {
        if (a.id != cluster.lead_article.id)
            related.append(a);
    }
    detail_panel_->show_related(related);
}

void NewsScreen::on_near_bottom() {
    if (visible_article_count_ >= filtered_articles_.size())
        return;
    visible_article_count_ += PAGE_SIZE;
    auto visible = filtered_articles_.mid(0, visible_article_count_);
    feed_panel_->model()->set_wire_articles(visible);
    LOG_INFO("NewsScreen", QString("Lazy-loaded to %1 articles").arg(visible.size()));
}

void NewsScreen::on_sidebar_article_clicked(const services::NewsArticle& article) {
    on_article_clicked(article);
}

void NewsScreen::on_monitor_added(const QString& label, const QStringList& keywords) {
    services::NewsMonitorService::instance().add_monitor(label, keywords);
    update_monitors();
}

void NewsScreen::on_monitor_toggled(const QString& id) {
    services::NewsMonitorService::instance().toggle_monitor(id);
    update_monitors();
}

void NewsScreen::on_monitor_deleted(const QString& id) {
    services::NewsMonitorService::instance().delete_monitor(id);
    update_monitors();
}

void NewsScreen::on_analyze_requested(const QString& url) {
    if (!analyzing_url_.isEmpty()) { // one at a time, in order
        if (url != analyzing_url_ && !analyze_queue_.contains(url))
            analyze_queue_ << url;
        return;
    }
    analyzing_url_ = url;
    detail_panel_->analysis_begins(url);
    QPointer<NewsScreen> self = this;
    services::NewsService::instance().analyze_article(url, [self, url](bool ok, services::NewsAnalysis analysis) {
        if (!self)
            return;
        self->analyzing_url_.clear();
        if (ok) {
            // Name the model that actually wrote it when a quota fallback
            // switched away from the configured one (display only).
            if (analysis.fell_back && !analysis.model_used.isEmpty())
                analysis.summary +=
                    QStringLiteral("\n\n(Answered by %1 via %2 — fell back from %3 after a quota limit.)")
                        .arg(analysis.model_used, analysis.provider_used,
                             analysis.requested_model.isEmpty() ? QStringLiteral("the configured model")
                                                                : analysis.requested_model);
            self->detail_panel_->show_analysis(url, analysis);
        } else
            self->detail_panel_->show_analysis_error(url, "AI analysis is unavailable right now.");
        if (!self->analyze_queue_.isEmpty())
            self->on_analyze_requested(self->analyze_queue_.takeFirst());
    });
}

void NewsScreen::on_related_clicked(const services::NewsArticle& article) {
    on_article_clicked(article);
}

// Opens the INTEL drawer if it is closed, and widens it to a readable width
// if it is narrower than one. The drawer's ~280px default is tuned for stat
// rows and monitor chips; a DIGEST is long-form prose plus a category
// breakdown, and at 280px that wraps to roughly 30 characters a line.
//
// Deliberately a one-time nudge on a user-initiated action, never a lock: it
// only ever widens, so a width the user dragged wider is left alone, and the
// splitter handle keeps behaving like a normal QSplitter afterwards.
int NewsScreen::default_drawer_width() const {
    const int total = content_splitter_ ? content_splitter_->width() : 0;
    return std::max(kDrawerMinWidth, total / kDrawerFraction);
}

void NewsScreen::ensure_drawer_open_for_digest() {
    if (!side_panel_->is_drawer_open())
        on_drawer_toggle();

    // Widen-only: never shrink a drawer the user dragged wider.
    const int total = content_splitter_->width();
    const int want = default_drawer_width();
    const int current = content_splitter_->sizes().value(0);
    if (total <= want + 200 || current >= want)
        return;
    drawer_width_ = want;
    set_content_sizes(want);
}

void NewsScreen::set_content_sizes(int drawer_w, int peek_w) {
    // Always the full list [drawer, peek, feed]: a short list leaves the
    // trailing sizes to Qt's guess. A closed pane's entry is ignored. The
    // pane's OWN state (isHidden), not isVisible(): this can run while the
    // News screen itself is off screen.
    const int total = content_splitter_->width();
    const bool peek_on = peek_ && !peek_->isHidden();
    if (peek_w < 0)
        peek_w = peek_on ? content_splitter_->sizes().value(1) : 0;
    if (!peek_on)
        peek_w = 0;
    content_splitter_->setSizes({drawer_w, peek_w, std::max(0, total - drawer_w - peek_w)});
}

namespace {
// FULL SCREEN: open the real screen beside News, then point it at the
// subject. The follow-up is queued so it lands after the split has
// materialized the screen (its subscriptions exist by then).
void open_full(const QString& screen_id, const char* event, const QVariantMap& payload, QObject* ctx) {
    EventBus::instance().publish("nav.split_alongside", QVariantMap{{"screen_id", screen_id}});
    if (!event)
        return;
    const QString ev = QString::fromLatin1(event);
    QMetaObject::invokeMethod(
        ctx, [ev, payload]() { EventBus::instance().publish(ev, payload); }, Qt::QueuedConnection);
}
} // namespace

QWidget* NewsScreen::build_whats_on_tabs() {
    // WHAT'S ON | WEEKLY BRIEF — the week as it happens, and the brief that
    // sums it up and shares it.
    auto* box = new QWidget;
    auto* v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(6, 4, 6, 2);
    bar->setSpacing(2);
    auto* stack = new QStackedWidget;
    stack->addWidget(whats_on_);
    stack->addWidget(weekly_brief_);
    const QString ss = QStringLiteral("QPushButton{ background:%5; border:1px solid %6; border-radius:3px; color:%1;font-weight:700;padding:3px 8px;letter-spacing:1px;}"
                                      "QPushButton:checked{ background:%7; color:%8; border-color:%8; }"
                                      "QPushButton:hover{ background:%3; border-color:%4; color:%2;}")
                           .arg(ui::colors::TEXT_ACTION(), ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
                           .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION())
                           .arg(finterm::ui::colors::ACCENT_BG()).arg(finterm::ui::colors::AMBER());
    auto* group = new QButtonGroup(box);
    int i = 0;
    for (const char* t : {"WHAT'S ON", "WEEKLY BRIEF"}) {
        auto* b = new QPushButton(QString::fromLatin1(t));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet(ss);
        group->addButton(b, i++);
        bar->addWidget(b);
    }
    bar->addStretch(1);
    group->button(0)->setChecked(true);
    connect(group, &QButtonGroup::idClicked, stack, &QStackedWidget::setCurrentIndex);
    weekly_tab_ = group->button(1);
    v->addLayout(bar);
    v->addWidget(stack, 1);
    return box;
}

void NewsScreen::show_weekly_brief() {
    // A turn later: on a first show NEWS opens its own drawer then (with its
    // width laid out); this follows it rather than racing it.
    QTimer::singleShot(0, this, [this]() {
        if (!side_panel_->is_drawer_open())
            on_drawer_toggle(); // the drawer's width and the INTEL toggle follow
        if (weekly_tab_)
            weekly_tab_->click();
    });
}

void NewsScreen::open_beside(const QString& screen_id, const QVariantMap& args) {
    const bool was_open = !peek_->isHidden();
    if (screen_id == QLatin1String("equity_research")) {
        const QString sym = args.value("symbol").toString();
        if (sym.isEmpty())
            return;
        // A hosted instance: it follows this pane (and its own search box)
        // only — not the app-wide load_symbol event, not the Finnhub ticks.
        QPointer<EquityResearchScreen> er = static_cast<EquityResearchScreen*>(
            peek_->show_view(QStringLiteral("equity_research"), QStringLiteral("EQUITY RESEARCH"),
                             []() { return new EquityResearchScreen(nullptr, /*hosted=*/true); }, {}));
        // FULL SCREEN opens whatever the pane shows now (its search may have
        // moved on from the row's symbol).
        peek_->set_pop_out([this, er]() {
            if (!er || er->current_symbol().symbol.isEmpty())
                return;
            open_full(QStringLiteral("equity_research"), "equity_research.load_symbol",
                      QVariantMap{{"symbol", er->current_symbol().symbol}}, this);
        });
        // Not broadcast: the pane is not a linked panel and must not drive the
        // user's symbol groups.
        er->show_symbol(sym);
    } else if (screen_id == QLatin1String("pre_ipo")) {
        const QString deal = args.value("deal_id").toString(), key = args.value("key").toString();
        auto* ipo = static_cast<widgets::IpoWatchView*>(peek_->show_view(
            QStringLiteral("pre_ipo"), QStringLiteral("PRIVATE MARKET"), []() { return new widgets::IpoWatchView; },
            [this, deal, key]() {
                open_full(QStringLiteral("pre_ipo"), "ipo_watch.select", QVariantMap{{"deal_id", deal}, {"key", key}},
                          this);
            }));
        ipo->select_deal(deal, key);
    } else if (screen_id == QLatin1String("social")) {
        // The weekly brief's workspace: accounts (CHANNELS), the briefs to
        // review, correct, schedule and publish, what is live and posted.
        auto* social = static_cast<SocialScreen*>(peek_->show_view(
            QStringLiteral("social"), QStringLiteral("WEEKLY BRIEF"), []() { return new SocialScreen; }, {}));
        social->show_accounts(args.value("tab").toString() == QLatin1String("channels"));
    } else {
        return;
    }
    // A page to read takes the headlines' room too, until it is closed.
    const bool page = screen_id == QLatin1String("social");
    const bool reflow = !was_open || page == !feed_panel_->isHidden();
    feed_panel_->setVisible(!page);
    if (page) {
        detail_panel_->hide();
        const int drawer = content_splitter_->sizes().value(0);
        if (reflow)
            set_content_sizes(drawer, content_splitter_->width() - drawer);
    } else if (reflow) {
        // The article detail steps aside while the pane is open: drawer +
        // pane + headlines + detail left the headlines a column of source
        // names. Reading an article (or ×) brings it back.
        detail_panel_->hide();
        // Room for a research view: ~45% of the content area, the drawer kept
        // at its width, the feed takes what is left; a wider view scrolls
        // inside the pane (NewsPeekPane).
        const int total = content_splitter_->width();
        const int drawer = content_splitter_->sizes().value(0);
        // What the feed can give up without squeezing the drawer: Qt would
        // otherwise take an over-request out of the drawer too.
        const int room = total - drawer - feed_panel_->minimumSizeHint().width();
        set_content_sizes(drawer, std::max(360, std::min(total * 45 / 100, room)));
    }
}

void NewsScreen::close_peek() {
    if (peek_->isHidden())
        return;
    const int drawer = content_splitter_->sizes().value(0);
    peek_->hide();
    feed_panel_->show();
    detail_panel_->show();
    set_content_sizes(drawer, 0);
}

// Single owner of the shared brief gate. Both TL;DR and DIGEST route through
// it so the busy state of the two buttons and the flag can never disagree,
// and so a stuck flag self-heals rather than silently killing both briefs for
// the rest of the session.
void NewsScreen::set_tldr_in_flight(bool in_flight) {
    tldr_in_flight_ = in_flight;
    command_bar_->set_summarizing(in_flight);
    command_bar_->set_tldr_busy(in_flight);
    if (!tldr_watchdog_)
        return;
    if (in_flight)
        tldr_watchdog_->start(kBriefWatchdogMs);
    else
        tldr_watchdog_->stop();
}

void NewsScreen::on_drawer_toggle() {
    const bool was_open = side_panel_->is_drawer_open();
    if (was_open) {
        // Remember the user's dragged width before hiding so re-open restores it.
        const int w = content_splitter_->sizes().value(0);
        if (w > 0)
            drawer_width_ = w;
    }
    side_panel_->toggle_drawer(); // flips visibility
    const bool now_open = side_panel_->is_drawer_open();
    if (now_open) {
        // Give the freshly-shown drawer its remembered width; feed takes the rest.
        // Only when the splitter is actually laid out wide enough — otherwise the
        // over-request makes Qt rescale proportionally and the drawer opens too
        // wide; in that case let the stretch factors + minimumWidth place it.
        const int total = content_splitter_->width();
        const int w = drawer_width_ > 0 ? drawer_width_ : default_drawer_width();
        if (total > w + 200)
            set_content_sizes(w);
    } else {
        close_peek(); // it belongs to the drawer's rows
    }
    // Keep the INTEL toggle button's checked state in sync — the in-drawer
    // close button reaches here too, and otherwise the button would go stale.
    command_bar_->set_drawer_open(now_open);
}

// ── Core data pipeline ──────────────────────────────────────────────────────

void NewsScreen::refresh_data(bool force) {
    LOG_INFO("NewsScreen", "refresh_data: start");
    const int gen = ++fetch_gen_;
    loading_ = true;
    command_bar_->set_loading(true);
    feed_panel_->set_loading(true);

    auto* svc = &services::NewsService::instance();

    QPointer<NewsScreen> self = this;
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(svc, &services::NewsService::articles_partial, this,
                    [self, conn, gen](QVector<services::NewsArticle> articles, int done, int total) {
                        if (!self)
                            return;
                        if (gen != self->fetch_gen_) {
                            QObject::disconnect(*conn);
                            return;
                        }
                        self->all_articles_ = std::move(articles);
                        self->command_bar_->set_loading_progress(done, total);
                        // Hide skeleton as soon as we have any articles to render —
                        // otherwise the overlay traps progressive partials and the
                        // user sees a blank list until the slowest feed times out.
                        if (!self->all_articles_.isEmpty()) {
                            self->feed_panel_->set_loading(false);
                        }
                        self->apply_filters_async();
                        if (done == total)
                            QObject::disconnect(*conn);
                    });

    svc->fetch_all_news_progressive(force, [self, gen](bool ok, QVector<services::NewsArticle> articles) {
        if (!self || gen != self->fetch_gen_)
            return;
        self->loading_ = false;
        self->command_bar_->set_loading(false);
        self->feed_panel_->set_loading(false);
        if (!ok) {
            LOG_ERROR("NewsScreen", "Failed to fetch news");
            self->feed_panel_->set_empty_state(true);
            return;
        }
        self->all_articles_ = std::move(articles);
        // Show empty state only when literally no articles came back across
        // every feed — otherwise apply_filters_async will populate the list.
        self->feed_panel_->set_empty_state(self->all_articles_.isEmpty());
        self->apply_filters_async();
    });
}

void NewsScreen::apply_filters_async() {
    int gen = filter_generation_.fetch_add(1, std::memory_order_relaxed) + 1;

    // Refresh portfolio holdings cheaply on every filter pass so the PTF
    // pill availability + intersection reflects whatever the user just did
    // in the Portfolio screen. Reads a tiny indexed table (active = 1).
    reload_portfolio_holdings();

    QPointer<NewsScreen> self = this;
    auto articles_copy = all_articles_;
    const QString category = active_category_;
    const QString time_range = time_range_;
    const QString search_lower = search_query_.toLower();
    const QString sort = sort_mode_;
    const QString variant = active_variant_;
    const bool ptf_active = portfolio_filter_active_;
    const QSet<QString> ptf_tickers = portfolio_tickers_;

    (void)QtConcurrent::run([self, gen, articles_copy = std::move(articles_copy), category, time_range, search_lower,
                             sort, variant, ptf_active, ptf_tickers]() mutable {
        // 7D / 30D: the stored history too, read here off the UI thread (the
        // table holds every story of the last 30 days).
        if (time_range == "7D" || time_range == "30D") {
            const int64_t window_sec = (time_range == "30D") ? (30LL * 86400) : (7LL * 86400);
            const int64_t cutoff = QDateTime::currentSecsSinceEpoch() - window_sec;

            // A stored story already showing live is skipped by id, or by
            // link (stored under another copy's id).
            QSet<QString> live_ids, live_links;
            live_ids.reserve(articles_copy.size());
            for (const auto& a : std::as_const(articles_copy)) {
                live_ids.insert(a.id);
                if (!a.link.trimmed().isEmpty())
                    live_links.insert(a.link.trimmed());
            }

            auto merge_into = [&](const QVector<services::NewsArticle>& extras) {
                for (const auto& a : extras)
                    if (!live_ids.contains(a.id) && !live_links.contains(a.link.trimmed()))
                        articles_copy.append(a);
            };

            if (!search_lower.isEmpty()) {
                auto fts_result = finterm::NewsArticleRepository::instance().search_fts(search_lower, cutoff, 1000);
                if (fts_result.is_ok())
                    merge_into(fts_result.value());
            } else {
                auto db_result = finterm::NewsArticleRepository::instance().load_recent(cutoff, {}, 5000);
                if (db_result.is_ok())
                    merge_into(db_result.value());
            }
        }

        int64_t window_sec = 0;
        if (time_range == "1H")
            window_sec = 3600;
        else if (time_range == "6H")
            window_sec = 21600;
        else if (time_range == "24H")
            window_sec = 86400;
        else if (time_range == "48H")
            window_sec = 172800;
        else if (time_range == "7D")
            window_sec = 604800;
        else if (time_range == "30D")
            window_sec = 30LL * 86400;

        int64_t cutoff = 0;
        if (window_sec > 0)
            cutoff = QDateTime::currentSecsSinceEpoch() - window_sec;

        QVector<services::NewsArticle> filtered;
        filtered.reserve(articles_copy.size());

        // Precompute the combined company-name regex once per filter pass.
        // The NewsService tagger only catches all-caps tickers in article
        // text, but financial reporting writes "Apple" rather than "AAPL",
        // so for the PTF filter we also scan headline+summary with this
        // regex when the tag intersection misses.
        const QRegularExpression ptf_text_re =
            ptf_active ? build_portfolio_text_regex(ptf_tickers) : QRegularExpression{};

        int bullish = 0, bearish = 0, neutral = 0;

        // Per-stage rejection counters — surface the cause when we silently
        // filter the entire input down to zero (the single highest-impact
        // failure mode in this pipeline).
        int rejected_time = 0, rejected_variant = 0, rejected_category = 0, rejected_search = 0, rejected_ptf = 0;

        for (const auto& a : articles_copy) {
            if (cutoff > 0 && a.sort_ts < cutoff) {
                ++rejected_time;
                continue;
            }

            // Variant filter
            if (variant == "FINANCE" && a.category != "MARKETS" && a.category != "EARNINGS" &&
                a.category != "ECONOMIC" && a.category != "REGULATORY") {
                ++rejected_variant;
                continue;
            }
            if (variant == "CRYPTO" && a.category != "CRYPTO" && a.category != "TECH") {
                ++rejected_variant;
                continue;
            }
            if (variant == "MACRO" && a.category != "ECONOMIC" && a.category != "REGULATORY" &&
                a.category != "GEOPOLITICS" && a.category != "ENERGY") {
                ++rejected_variant;
                continue;
            }

            // Region filter: every category, restricted to one region.
            if (finterm::news::is_region_code(category)) {
                if (!finterm::news::in_region(category, a.region, a.headline, a.summary)) {
                    ++rejected_category;
                    continue;
                }
            } else if (category != "ALL") {
                static const QHash<QString, QString> cat_map = {
                    {"MKT", "MARKETS"}, {"EARN", "EARNINGS"}, {"ECO", "ECONOMIC"},    {"TECH", "TECH"},
                    {"NRG", "ENERGY"},  {"CRPT", "CRYPTO"},   {"GEO", "GEOPOLITICS"}, {"DEF", "DEFENSE"},
                };
                auto it = cat_map.find(category);
                if (it != cat_map.end() && a.category != it.value()) {
                    ++rejected_category;
                    continue;
                }
            }

            // PTF filter — accept the article if (a) any tagged ticker
            // is in the user's portfolio, or (b) any portfolio symbol /
            // company-name alias appears in headline+summary text. The
            // text-regex fallback exists because NewsService's tagger
            // misses tickers referenced by company name (the dominant
            // case for US-equity news), and without it the PTF feature
            // would surface zero of the ~tens-to-hundreds of articles
            // that actually discuss the user's holdings.
            if (ptf_active) {
                if (ptf_tickers.isEmpty()) {
                    ++rejected_ptf;
                    continue;
                }
                bool overlap = false;
                for (const auto& t : std::as_const(a.tickers)) {
                    if (ptf_tickers.contains(t.toUpper())) {
                        overlap = true;
                        break;
                    }
                }
                if (!overlap && ptf_text_re.isValid() && !ptf_text_re.pattern().isEmpty()) {
                    overlap = ptf_text_re.match(a.headline).hasMatch() || ptf_text_re.match(a.summary).hasMatch();
                }
                if (!overlap) {
                    ++rejected_ptf;
                    continue;
                }
            }

            // Search filter
            if (!search_lower.isEmpty()) {
                const QString hl = a.headline.toLower();
                const QString sum = a.summary.toLower();
                bool match = hl.contains(search_lower) || sum.contains(search_lower) ||
                             a.source.toLower().contains(search_lower) ||
                             a.also_sources.join(' ').toLower().contains(search_lower);
                if (!match) {
                    for (const auto& t : std::as_const(a.tickers)) {
                        if (t.toLower().contains(search_lower)) {
                            match = true;
                            break;
                        }
                    }
                }
                if (!match) {
                    ++rejected_search;
                    continue;
                }
            }

            filtered.append(a);

            if (a.sentiment == services::Sentiment::BULLISH)
                bullish++;
            else if (a.sentiment == services::Sentiment::BEARISH)
                bearish++;
            else
                neutral++;
        }

        // Sort
        if (sort == "NEWEST") {
            std::sort(filtered.begin(), filtered.end(),
                      [](const auto& a, const auto& b) { return a.sort_ts > b.sort_ts; });
        } else {
            std::sort(filtered.begin(), filtered.end(), [](const auto& a, const auto& b) {
                if (a.priority != b.priority)
                    return static_cast<int>(a.priority) < static_cast<int>(b.priority);
                return a.sort_ts > b.sort_ts;
            });
        }

        auto clusters = services::cluster_articles(filtered);

        // Surface where the articles went. This used to log only when the
        // filter rejected *everything*, which meant the far more common
        // "why is the feed showing 28 of 900 articles?" left no trace at all.
        // Log the per-stage breakdown whenever most of the input is dropped;
        // keep the all-rejected case at WARN since that one is always a bug
        // or a misconfigured filter.
        if (!articles_copy.isEmpty()) {
            const int kept = static_cast<int>(filtered.size());
            const int total = static_cast<int>(articles_copy.size());
            const QString breakdown = QString("kept=%1/%2 (time=%3 variant=%4 category=%5 search=%6 ptf=%7 range=%8)")
                                          .arg(kept)
                                          .arg(total)
                                          .arg(rejected_time)
                                          .arg(rejected_variant)
                                          .arg(rejected_category)
                                          .arg(rejected_search)
                                          .arg(rejected_ptf)
                                          .arg(time_range);
            if (kept == 0)
                LOG_WARN("NewsScreen", "Filter rejected ALL articles — " + breakdown);
            else if (kept * 2 < total)
                LOG_INFO("NewsScreen", "Filter dropped most articles — " + breakdown);
        }

        QMetaObject::invokeMethod(
            self,
            [self, gen, filtered, clusters, bullish, bearish, neutral]() {
                if (!self)
                    return;
                if (gen < self->filter_generation_.load(std::memory_order_relaxed)) {
                    LOG_INFO("NewsScreen", QString("Rejected stale filter gen %1").arg(gen));
                    return;
                }
                self->update_ui_from_filtered(gen, filtered, clusters, bullish, bearish, neutral);
            },
            Qt::QueuedConnection);
    });
}

void NewsScreen::update_ui_from_filtered(int /*generation*/, const QVector<services::NewsArticle>& filtered,
                                         const QVector<services::NewsCluster>& clusters, int bullish, int bearish,
                                         int neutral) {

    LOG_INFO("NewsScreen",
             QString("update_ui_from_filtered: %1 articles, %2 clusters").arg(filtered.size()).arg(clusters.size()));
    filtered_articles_ = filtered;
    clusters_ = clusters;

    // No brief here: the TL;DR is made when the user asks for it (the TL;DR
    // button), never by opening the screen — a model call nobody asked for.

    // Update feed model
    auto visible = filtered.mid(0, visible_article_count_);
    feed_panel_->model()->set_wire_articles(visible);
    feed_panel_->model()->set_clusters(clusters);
    feed_panel_->model()->set_view_mode(view_mode_);

    // Empty-state toggle: only show "no articles" when we're not still loading
    // and the filter genuinely produced nothing. Hide it as soon as the user
    // has any rows to look at. Pick context-specific copy when the cause is
    // the PTF filter, not a network problem — the generic
    // "check your network connection" hint is wrong in those cases.
    if (!loading_) {
        if (filtered.isEmpty()) {
            if (portfolio_filter_active_ && portfolio_tickers_.isEmpty()) {
                feed_panel_->set_empty_state_message(
                    QStringLiteral("No portfolio loaded"),
                    QStringLiteral("Add positions on the Portfolio screen, then toggle PTF again."));
            } else if (portfolio_filter_active_ && !all_articles_.isEmpty()) {
                feed_panel_->set_empty_state_message(
                    QStringLiteral("No headlines match your portfolio"),
                    QStringLiteral("None of the visible articles mention your %1 holding(s). "
                                   "Try widening the time range, or clear PTF to see the full feed.")
                        .arg(portfolio_tickers_.size()));
            } else {
                feed_panel_->set_empty_state_message({}, {}); // reset to defaults
            }
        }
        feed_panel_->set_empty_state(filtered.isEmpty());
    } else if (!filtered.isEmpty()) {
        feed_panel_->set_empty_state(false);
    }

    // Command bar counts
    command_bar_->set_article_count(filtered.size());
    int alert_count = static_cast<int>(services::get_breaking_clusters(clusters).size());
    command_bar_->set_alert_count(alert_count);
    command_bar_->set_unseen_count(feed_panel_->model()->unseen_count());

    // PTF pill — always enabled; clicking with no holdings simply produces
    // an empty filtered feed (the user sees the empty-state instead of a
    // greyed-out button). Match count reflects the filtered feed when the
    // filter is on; previews potential matches when it's off.
    if (portfolio_filter_active_) {
        command_bar_->set_portfolio_match_count(filtered.size());
    } else {
        // When inactive, badge shows the count of feed items that WOULD
        // match — a useful preview so the user can see whether toggling
        // would yield anything before committing to the filter. Mirrors
        // the active-filter logic: tag intersection first, then a
        // company-name regex fallback against headline+summary.
        int preview = 0;
        if (!portfolio_tickers_.isEmpty()) {
            const QRegularExpression text_re = build_portfolio_text_regex(portfolio_tickers_);
            const bool text_re_valid = text_re.isValid() && !text_re.pattern().isEmpty();
            for (const auto& a : filtered) {
                bool overlap = false;
                for (const auto& t : a.tickers) {
                    if (portfolio_tickers_.contains(t.toUpper())) {
                        overlap = true;
                        break;
                    }
                }
                if (!overlap && text_re_valid) {
                    overlap = text_re.match(a.headline).hasMatch() || text_re.match(a.summary).hasMatch();
                }
                if (overlap)
                    ++preview;
            }
        }
        command_bar_->set_portfolio_match_count(preview);
    }

    // Intel strip stats + sentiment (replaces side panel stats)
    command_bar_->update_stats(services::NewsService::instance().feed_count(), filtered.size(), clusters.size(),
                               services::NewsService::instance().active_sources().size());
    command_bar_->update_sentiment(bullish, bearish, neutral);

    // Side panel (drawer) — still gets data for when user opens it
    // (the side panel had no-op stubs for these; the intel strip in the
    // command bar is where they actually render)

    // WHAT'S ON → TOP HEADLINES: the head of the ranked feed (priority, then
    // recency), minus coupon/promo posts — set_headlines() skips those, so it
    // gets a few spare rows to fill from.
    whats_on_->set_headlines(filtered.mid(0, 20));

    // Claim future-dated items before anything below can alert on them.
    const int64_t now = QDateTime::currentSecsSinceEpoch();
    for (const auto& a : std::as_const(all_articles_)) {
        if (a.sort_ts > now + kAlertFutureSlackSec)
            future_dated_.insert(alert_key(a));
    }

    // Breaking banner
    auto breaking = services::get_breaking_clusters(clusters);
    if (!breaking.isEmpty()) {
        // One story is one cluster, so claim the cluster: every member's key,
        // on every pass, whether or not it alerts. A syndicated copy arriving
        // later then joins an already-claimed story instead of re-alerting it,
        // and a backlog story cannot come back as "new" through a new copy.
        // Freshness is judged on the member that MADE the cluster breaking —
        // the lead is picked by tier, and need not be a FLASH/URGENT item.
        // Claimed independently of the notification setting, so the sound
        // plays once per story even with breaking pushes turned off.
        QVector<services::NewsCluster> fresh, rest;
        for (const auto& cluster : breaking) {
            const services::NewsArticle* trigger = nullptr;
            bool claimed_before = false;
            for (const auto& m : cluster.articles) {
                if ((m.priority == services::Priority::FLASH || m.priority == services::Priority::URGENT) &&
                    (!trigger || m.sort_ts > trigger->sort_ts))
                    trigger = &m;
                claimed_before = claimed_before || notified_breaking_.contains(alert_key(m));
            }
            for (const auto& m : cluster.articles)
                notified_breaking_.insert(alert_key(m));
            if (trigger && !claimed_before && is_alertable(*trigger, now))
                fresh.append(cluster);
            else
                rest.append(cluster);
        }
        // The banner shows the first cluster, so a fresh one leads — the sound
        // must not play over an old headline.
        feed_panel_->show_breaking(fresh + rest, !fresh.isEmpty());

        auto& repo = finterm::SettingsRepository::instance();
        auto get_bool = [&](const QString& key, bool def) -> bool {
            auto r = repo.get(key);
            return r.is_ok() && !r.value().isEmpty() ? (r.value() == "1") : def;
        };
        if (get_bool("notifications.news_breaking", true)) {
            using namespace finterm::notifications;
            for (const auto& cluster : fresh) {
                NotificationRequest req;
                req.title = QString("BREAKING: %1").arg(cluster.lead_article.headline.left(80));
                req.message = cluster.lead_article.summary.isEmpty() ? cluster.lead_article.source
                                                                     : cluster.lead_article.summary.left(160);
                req.level = cluster.lead_article.priority == services::Priority::FLASH ? NotifLevel::Critical
                                                                                       : NotifLevel::Alert;
                req.trigger = NotifTrigger::NewsAlert;
                NotificationService::instance().send(req);
            }
        }
    }

    // Ticker strip
    QVector<services::NewsArticle> ticker_articles;
    for (const auto& a : filtered) {
        if (a.priority == services::Priority::FLASH || a.priority == services::Priority::URGENT ||
            a.priority == services::Priority::BREAKING)
            ticker_articles.append(a);
    }
    ticker_strip_->set_articles(ticker_articles);

    // Monitors
    update_monitors();

    // Deviations
    compute_deviations();
}

bool NewsScreen::is_alertable(const services::NewsArticle& a, int64_t now) const {
    // The age cap bounds the late case: a story hidden by the active filter is
    // first seen when the filter is cleared, possibly hours on, and by then it
    // is not news. An hour clears the 10-minute refresh plus feed lag.
    return a.sort_ts > 0 && a.sort_ts >= alert_since_ts_ && a.sort_ts >= now - kAlertMaxAgeSec &&
           a.sort_ts <= now + kAlertFutureSlackSec && !future_dated_.contains(alert_key(a));
}

bool NewsScreen::claim_alert(QSet<QString>& notified, const services::NewsArticle& a, int64_t now) {
    const QString key = alert_key(a);
    if (notified.contains(key))
        return false;
    notified.insert(key);
    return is_alertable(a, now);
}

QString NewsScreen::alert_key(const services::NewsArticle& a) {
    const QString link = a.link.trimmed();
    return link.isEmpty() ? a.headline.trimmed() : link;
}

void NewsScreen::update_monitors() {
    auto monitors = services::NewsMonitorService::instance().get_monitors();
    auto matches = services::NewsMonitorService::instance().scan_monitors(monitors, filtered_articles_);
    side_panel_->update_monitors(monitors, matches);
    feed_panel_->model()->set_monitor_matches(matches, monitors);

    // Update intel strip monitor summary
    int total_alerts = 0;
    for (auto it = matches.begin(); it != matches.end(); ++it)
        total_alerts += it.value().size();
    command_bar_->update_monitor_summary(monitors.size(), total_alerts);

    // Notifications
    auto& repo = finterm::SettingsRepository::instance();
    auto get_bool = [&](const QString& key, bool def) -> bool {
        auto r = repo.get(key);
        return r.is_ok() && !r.value().isEmpty() ? (r.value() == "1") : def;
    };
    if (get_bool("notifications.news_monitors", true)) {
        using namespace finterm::notifications;
        for (const auto& monitor : monitors) {
            if (!monitor.enabled)
                continue;
            const auto& articles = matches.value(monitor.id);
            for (const auto& article : articles) {
                const QString dedup_key = monitor.id + ":" + article.id;
                if (notified_monitors_.contains(dedup_key))
                    continue;
                notified_monitors_.insert(dedup_key);

                NotificationRequest req;
                req.title = QString("WATCH \"%1\": %2").arg(monitor.label, article.headline.left(70));
                req.message = article.summary.isEmpty() ? article.source : article.summary.left(160);
                req.level = NotifLevel::Warning;
                req.trigger = NotifTrigger::NewsAlert;
                NotificationService::instance().send(req);
            }
        }
    }
}

void NewsScreen::compute_deviations() {
    // Volume z-scores per category: trailing-hour article count vs. a rolling
    // baseline of hourly counts. Both use the UNFILTERED feed — the user's
    // search/filter must not move the baseline or the score.
    const int64_t now = QDateTime::currentSecsSinceEpoch();
    const int64_t hour_ago = now - 3600;
    const int64_t bucket = now / 3600;

    QMap<QString, int> current_counts;
    for (const auto& a : all_articles_) {
        if (a.sort_ts >= hour_ago && a.sort_ts <= now)
            current_counts[a.category]++;
    }

    // Recompute mean/stddev from a baseline's hourly samples.
    auto refresh_stats = [](CategoryBaseline& baseline) {
        if (baseline.hourly_counts.isEmpty()) {
            baseline.mean_count = 0;
            baseline.stddev = 0;
            return;
        }
        double sum = 0;
        for (int c : baseline.hourly_counts)
            sum += c;
        baseline.mean_count = sum / baseline.hourly_counts.size();

        double var_sum = 0;
        for (int c : baseline.hourly_counts) {
            const double diff = c - baseline.mean_count;
            var_sum += diff * diff;
        }
        baseline.stddev = std::sqrt(var_sum / baseline.hourly_counts.size());
    };

    static constexpr int kMaxBaselineHours = 168;

    // Seed once from what is already loaded: the completed hour buckets of
    // the dated articles (undated items have sort_ts 0 and are skipped), with
    // a zero for every known category in an hour it had no articles. The
    // oldest bucket is dropped because it is only partially covered. After
    // this the per-hour live sampling below takes over.
    if (!baseline_seeded_) {
        int64_t oldest = 0;
        for (const auto& a : all_articles_) {
            if (a.sort_ts > 0 && a.sort_ts <= now && (oldest == 0 || a.sort_ts < oldest))
                oldest = a.sort_ts;
        }
        if (oldest > 0) {
            const int64_t first = std::max(oldest / 3600 + 1, bucket - kMaxBaselineHours);
            const int64_t last = bucket - 1; // most recent completed hour
            const int hours = last >= first ? int(last - first + 1) : 0;
            QMap<QString, QVector<int>> seeded;
            for (const auto& a : all_articles_) {
                if (a.sort_ts <= 0 || a.sort_ts > now)
                    continue;
                auto& counts = seeded[a.category]; // every dated category is known
                if (counts.isEmpty())
                    counts.fill(0, hours);
                const int64_t b = a.sort_ts / 3600;
                if (b >= first && b <= last)
                    counts[int(b - first)]++;
            }
            for (auto it = baselines_.cbegin(); it != baselines_.cend(); ++it)
                if (!seeded.contains(it.key()))
                    seeded[it.key()].fill(0, hours);
            baselines_.clear();
            for (auto it = seeded.begin(); it != seeded.end(); ++it) {
                auto& baseline = baselines_[it.key()];
                baseline.hourly_counts = std::move(it.value());
                refresh_stats(baseline);
            }
            baseline_seeded_ = true;
            last_baseline_bucket_ = bucket; // bucket-1 is already sampled
        }
    }

    QVector<QPair<QString, double>> deviations;

    // Score against the baseline as it stood before this hour's sample.
    for (auto it = current_counts.begin(); it != current_counts.end(); ++it) {
        const auto bit = baselines_.constFind(it.key());
        if (bit == baselines_.constEnd())
            continue;
        const auto& baseline = bit.value();
        if (baseline.hourly_counts.size() < 24 || baseline.stddev < 0.5)
            continue;
        const double z_score = (it.value() - baseline.mean_count) / baseline.stddev;
        if (z_score >= 3.0)
            deviations.append({it.key(), z_score});
    }

    // One baseline sample per hour bucket: the article count of the hour that
    // just completed, for every known category — including 0-count ones, so a
    // quiet hour pulls the mean down instead of being skipped.
    if (bucket != last_baseline_bucket_) {
        last_baseline_bucket_ = bucket;
        const int64_t prev_start = (bucket - 1) * 3600;
        const int64_t prev_end = bucket * 3600;
        QMap<QString, int> prev_counts;
        for (const auto& a : all_articles_) {
            if (a.sort_ts >= prev_start && a.sort_ts < prev_end)
                prev_counts[a.category]++;
        }
        for (auto it = prev_counts.cbegin(); it != prev_counts.cend(); ++it)
            baselines_[it.key()]; // register newly seen categories
        for (auto it = current_counts.cbegin(); it != current_counts.cend(); ++it)
            baselines_[it.key()];

        for (auto it = baselines_.begin(); it != baselines_.end(); ++it) {
            auto& baseline = it.value();
            baseline.hourly_counts.append(prev_counts.value(it.key(), 0));
            while (baseline.hourly_counts.size() > kMaxBaselineHours)
                baseline.hourly_counts.removeFirst();
            refresh_stats(baseline);
        }
    }

    std::sort(deviations.begin(), deviations.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

    side_panel_->update_deviations(deviations);
    command_bar_->update_deviations(deviations); // intel strip

    // Notifications
    auto& repo = finterm::SettingsRepository::instance();
    auto get_bool = [&](const QString& key, bool def) -> bool {
        auto r = repo.get(key);
        return r.is_ok() && !r.value().isEmpty() ? (r.value() == "1") : def;
    };

    if (get_bool("notifications.news_deviations", true)) {
        using namespace finterm::notifications;
        for (const auto& [category, z_score] : deviations) {
            if (notified_deviations_.contains(category))
                continue;
            notified_deviations_.insert(category);

            NotificationRequest req;
            req.title = QString("DEVIATION: %1 news spike").arg(category);
            req.message = QString("Unusual volume detected (z-score: %1). More %2 articles than normal.")
                              .arg(z_score, 0, 'f', 1)
                              .arg(category);
            req.level = z_score >= 5.0 ? NotifLevel::Critical : NotifLevel::Warning;
            req.trigger = NotifTrigger::NewsAlert;
            NotificationService::instance().send(req);
        }
    }

    // FLASH articles
    if (get_bool("notifications.news_flash", true)) {
        using namespace finterm::notifications;
        for (const auto& article : filtered_articles_) {
            if (article.priority != services::Priority::FLASH)
                continue;
            if (article.impact != services::Impact::HIGH)
                continue;
            if (!claim_alert(notified_flash_, article, now))
                continue;

            NotificationRequest req;
            req.title = QString("FLASH: %1").arg(article.headline.left(80));
            req.message = article.summary.isEmpty() ? article.source : article.summary.left(160);
            req.level = NotifLevel::Critical;
            req.trigger = NotifTrigger::NewsAlert;
            NotificationService::instance().send(req);
        }
    }
}

// ── Portfolio holdings (PTF pill) ───────────────────────────────────────────

void NewsScreen::reload_portfolio_holdings() {
    // Union of asset symbols across every portfolio the user has defined.
    // The Portfolio screen writes to portfolios + portfolio_assets (the
    // canonical tables under PortfolioRepository); the older portfolio_holdings
    // table is unused by current flows. Reading the union here means the
    // filter works the moment a user adds a position, with no extra signal.
    portfolio_tickers_.clear();
    auto pf_list = finterm::PortfolioRepository::instance().list_portfolios();
    if (!pf_list.is_ok())
        return;
    for (const auto& pf : pf_list.value()) {
        auto assets = finterm::PortfolioRepository::instance().get_assets(pf.id);
        if (!assets.is_ok())
            continue;
        for (const auto& a : assets.value()) {
            if (!a.symbol.isEmpty())
                portfolio_tickers_.insert(a.symbol.toUpper());
        }
    }
}

// ── IStatefulScreen ─────────────────────────────────────────────────────────

QVariantMap NewsScreen::save_state() const {
    // search_query_ is intentionally NOT persisted — it's a transient
    // typed-in filter, and restoring it would silently filter the feed
    // on next launch (the search input widget doesn't display restored
    // queries, so users can't see what's hiding articles).
    return {
        {"category", active_category_}, {"time_range", time_range_},  {"sort_mode", sort_mode_},
        {"view_mode", view_mode_},      {"variant", active_variant_},
    };
}

void NewsScreen::restore_state(const QVariantMap& state) {
    active_category_ = state.value("category", "ALL").toString();
    time_range_ = state.value("time_range", "24H").toString();
    sort_mode_ = state.value("sort_mode", "RELEVANCE").toString();
    view_mode_ = state.value("view_mode", "WIRE").toString();
    // Drop any legacy "search_query" stored by an older build — see save_state().
    search_query_.clear();
    active_variant_ = state.value("variant", "FULL").toString();

    if (command_bar_)
        command_bar_->set_active_category(active_category_);
}

} // namespace finterm::screens
