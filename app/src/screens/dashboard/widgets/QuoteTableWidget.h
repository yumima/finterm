#pragma once
#include "screens/dashboard/widgets/BaseWidget.h"
#include "services/markets/IndexFutures.h"
#include "services/markets/MarketDataService.h"
#include "ui/RenderCoalescer.h"
#include "ui/tables/DataTable.h"

#include <QHash>
#include <QMap>
#include <QSet>
#include <QTimer>

#include <functional>

namespace finterm::screens::widgets {

/// Reusable quote-table widget. Fetches symbols via MarketDataService and
/// displays them in a DataTable with customizable formatting.
///
/// The widget subscribes to `market:quote:<sym>` on the DataHub for each
/// symbol. Subscriptions are attached in `showEvent()` and torn down in
/// `hideEvent()` so the hub sees an accurate subscriber count (CLAUDE.md
/// P3 / D3).
class QuoteTableWidget : public BaseWidget {
    Q_OBJECT
  public:
    /// label_map: maps raw symbol -> display name (e.g. "^GSPC" -> "S&P 500").
    /// price_decimals: number of decimal places for price column.
    explicit QuoteTableWidget(const QString& title, const QStringList& symbols,
                              const QMap<QString, QString>& label_map = {}, int price_decimals = 2,
                              const QString& accent_color = {}, QWidget* parent = nullptr);

    void refresh_data();

    /// Add the FUT% column: each index's futures quote (~10 min delayed) — its change
    /// since the previous settle (services::IndexFutures). Rows without a
    /// future show a dash.
    void enable_futures();

  protected:
    void on_theme_changed() override;
    void showEvent(QShowEvent* e) override;
    bool eventFilter(QObject* obj, QEvent* e) override;
    void hideEvent(QHideEvent* e) override;

  private:
    void apply_styles();
    /// (Re)create the DataTable. Called from the ctor and again after a
    /// full-batch fetch error replaced it via set_error().
    void build_table();

    /// Hub path: subscribe to every symbol's quote topic and apply updates
    /// into the row cache + redraw. Called from showEvent.
    void hub_subscribe_all();
    /// Hub path: unsubscribe and clear row cache. Called from hideEvent.
    void hub_unsubscribe_all();
    /// Render current `row_cache_` in the order the symbols were supplied:
    /// one row per symbol, a STALE quote dimmed, a missing one all dashes.
    void render_from_cache();
    QSet<QString> stale_symbols() const;
    void recheck_stale();

    QStringList symbols_;
    // Raw symbol per displayed row. Rows show display names, so the text
    // does not map back.
    QStringList row_symbols_;
    QMap<QString, QString> label_map_;
    int price_decimals_;
    ui::DataTable* table_ = nullptr;

    /// Per-symbol latest quote, keyed by raw symbol. Used to rebuild the
    /// table preserving the declared symbol order when any one row
    /// updates.
    QHash<QString, finterm::services::QuoteData> row_cache_;
    bool hub_active_ = false;
    QSet<QString> stale_shown_; // rows render_from_cache() last drew as STALE
    QTimer* stale_timer_ = nullptr;

    void fetch_futures();
    void sync_fut_stream();
    void apply_fut_columns();
    void fit_columns();
    void schedule_fit();
    bool fit_pending_ = false;
    void set_fut_header(const QString& suffix, const QString& extra_tip = {});
    bool fut_enabled_ = false;
    QHash<QString, finterm::services::IndexFutureQuote> fut_;
    QTimer* fut_timer_ = nullptr;
    bool fut_in_flight_ = false;
    bool fut_failed_ = false;

  private:
    /// Coalesces the per-quote re-render: one render_from_cache() per tick batch.
    ui::RenderCoalescer quote_render_{this, [this]() { render_from_cache(); }};
};

} // namespace finterm::screens::widgets
