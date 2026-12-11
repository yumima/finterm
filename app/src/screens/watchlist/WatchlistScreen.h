#pragma once
#include "core/symbol/IGroupLinked.h"
#include "screens/IStatefulScreen.h"
#include "services/markets/MarketDataService.h"
#include "storage/repositories/WatchlistRepository.h"
#include "ui/RenderCoalescer.h"
#include "ui/tables/DataTable.h"

#include <QHash>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QShowEvent>
#include <QSplitter>
#include <QTimer>
#include <QWidget>

namespace finterm::screens {

/// Full-screen Watchlist — manage multiple watchlists with live quotes.
/// Layout: Watchlist Sidebar | Stock Table + Controls
class WatchlistScreen : public QWidget, public IStatefulScreen, public IGroupLinked {
    Q_OBJECT
    Q_INTERFACES(finterm::IGroupLinked)
  public:
    explicit WatchlistScreen(QWidget* parent = nullptr);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "watchlist"; }
    int state_version() const override { return 1; }

    // IGroupLinked
    void set_group(SymbolGroup g) override { link_group_ = g; }
    SymbolGroup group() const override { return link_group_; }
    void on_group_symbol_changed(const SymbolRef& ref) override;
    SymbolRef current_symbol() const override;

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private slots:
    void on_watchlist_selected(int row);
    void on_add_watchlist();
    void on_delete_watchlist();
    void on_add_stock();
    void on_remove_stock();
    void on_refresh();
    void on_export_csv();
    void on_import_csv();
    void refresh_theme();

  private:
    void build_ui();
    QWidget* build_sidebar();
    QWidget* build_main_panel();
    void load_watchlists();
    void load_stocks();
    void fetch_quotes();
    void populate_table(const QVector<services::QuoteData>& quotes);

    void hub_resubscribe_stocks(bool force);
    void hub_unsubscribe_all();
    void rebuild_from_cache();

    // Data
    QVector<finterm::Watchlist> watchlists_;
    QVector<finterm::WatchlistStock> stocks_;
    /// Ownership columns arrive after the quotes, from the local stores, and
    /// are re-applied whenever the quote rows are rebuilt.
    void request_ownership_columns();
    /// Header tooltips carry the three dates; set once per watch result.
    void refresh_ownership_headers();
    /// Cell values; re-applied whenever the quote rows are rebuilt.
    void apply_ownership_columns();
    QString current_wl_id_;

    // Sidebar
    QWidget* sidebar_ = nullptr;
    QWidget* sidebar_header_ = nullptr;
    QLabel* sidebar_title_ = nullptr;
    QListWidget* wl_list_ = nullptr;
    QLabel* wl_count_ = nullptr;
    QPushButton* add_wl_btn_ = nullptr;

    // Main panel
    QWidget* main_panel_ = nullptr;
    QWidget* top_bar_ = nullptr;
    QWidget* add_bar_ = nullptr;
    QLabel* panel_title_ = nullptr;
    QLabel* stock_count_ = nullptr;
    QLabel* add_label_ = nullptr;
    QLineEdit* add_input_ = nullptr;
    QPushButton* refresh_btn_ = nullptr;
    QPushButton* del_wl_btn_ = nullptr;
    QPushButton* import_csv_btn_ = nullptr;
    QPushButton* export_csv_btn_ = nullptr;
    QPushButton* add_btn_ = nullptr;
    QPushButton* remove_btn_ = nullptr;
    ui::DataTable* table_ = nullptr;
    QSplitter* splitter_ = nullptr;

    QHash<QString, services::QuoteData> row_cache_;
    bool hub_active_ = false;

    // Symbol group link — SymbolGroup::None when unlinked.
    SymbolGroup link_group_ = SymbolGroup::None;

    // Emit the currently-selected symbol into the linked group, if any.
    // Safe to call with no selection — no-op.
    void publish_selection_to_group();

  private:
    /// Coalesces the per-quote re-render: one rebuild_from_cache() per tick batch.
    ui::RenderCoalescer quote_render_{this, [this]() { rebuild_from_cache(); }};
};

} // namespace finterm::screens
