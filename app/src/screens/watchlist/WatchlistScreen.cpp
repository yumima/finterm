#include "screens/watchlist/WatchlistScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "core/symbol/SymbolContext.h"
#include "core/symbol/SymbolDragSource.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "services/ownership/OwnershipService.h"
#include "ui/alerts/AlertsDialog.h"
#include "ui/formatting/CsvWriter.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QSet>
#include <QShowEvent>
#include <QSplitter>
#include <QTextStream>
#include <QVBoxLayout>

namespace finterm::screens {

using namespace finterm::ui;

// ── Style builders (read live theme tokens) ─────────────────────────────────

static QString accent_btn_style() {
    QColor acc(colors::AMBER());
    auto rgb = QString("%1,%2,%3").arg(acc.red()).arg(acc.green()).arg(acc.blue());
    return QString("QPushButton { background:rgba(%1,0.1); color:%2; "
                   "border:1px solid %3; padding:0 12px; height:24px; "
                   "font-size:%4px; font-weight:700; font-family:%5; }"
                   "QPushButton:hover { background:%2; color:%6; }")
        .arg(rgb)
        .arg(colors::AMBER())
        .arg(colors::AMBER_DIM())
        .arg(fonts::TINY)
        .arg(fonts::DATA_FAMILY())
        .arg(colors::BG_BASE());
}

static QString std_btn_style() {
    return QString("QPushButton { background:%7; border:1px solid %8; border-radius:3px; color:%1; "
                   "padding:0 10px; height:24px; "
                   "font-size:%2px; font-weight:700; font-family:%3; }"
                   "QPushButton:hover { background:%5; border-color:%6; color:%4; }")
        .arg(colors::TEXT_ACTION())
        .arg(fonts::TINY)
        .arg(fonts::DATA_FAMILY())
        .arg(colors::TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
        .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION());
}

static QString danger_btn_style() {
    QColor neg(colors::NEGATIVE());
    auto rgb = QString("%1,%2,%3").arg(neg.red()).arg(neg.green()).arg(neg.blue());
    return QString("QPushButton { background:rgba(%1,0.1); color:%2; "
                   "border:1px solid rgba(%1,0.3); padding:0 10px; height:24px; "
                   "font-size:%3px; font-weight:700; font-family:%4; }"
                   "QPushButton:hover { background:%2; color:%5; }")
        .arg(rgb)
        .arg(colors::NEGATIVE())
        .arg(fonts::TINY)
        .arg(fonts::DATA_FAMILY()).arg(finterm::ui::colors::TEXT_ON_ACCENT());
}

static QString input_style() {
    QColor acc(colors::AMBER());
    auto acc_rgb = QString("%1,%2,%3").arg(acc.red()).arg(acc.green()).arg(acc.blue());
    return QString("QLineEdit { background:%1; color:%2; border:1px solid %3; "
                   "padding:3px 6px; font-size:%4px; font-family:%5; height:28px; }"
                   "QLineEdit:focus { border-color:%6; }"
                   "QLineEdit::selection { background:%7; color:%8; }")
        .arg(colors::BG_BASE())
        .arg(colors::TEXT_PRIMARY())
        .arg(colors::BORDER_DIM())
        .arg(fonts::SMALL)
        .arg(fonts::DATA_FAMILY())
        .arg(colors::BORDER_BRIGHT())
        .arg(colors::AMBER())
        .arg(colors::BG_BASE());
}

static QString list_style() {
    return QString("QListWidget { background:%1; border:none; font-family:%2; font-size:%3px; }"
                   "QListWidget::item { padding:6px 12px; color:%4; border-bottom:1px solid %5; height:26px; }"
                   "QListWidget::item:selected { background:%6; }"
                   "QListWidget::item:hover { background:%6; }")
        .arg(colors::BG_SURFACE())
        .arg(fonts::DATA_FAMILY())
        .arg(fonts::TINY)
        .arg(colors::TEXT_PRIMARY())
        .arg(colors::BORDER_DIM())
        .arg(colors::BG_HOVER());
}

// ── Constructor ──────────────────────────────────────────────────────────────

WatchlistScreen::WatchlistScreen(QWidget* parent) : QWidget(parent) {
    build_ui();
    load_watchlists();

    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });
    refresh_theme();
}

void WatchlistScreen::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!current_wl_id_.isEmpty() && !stocks_.isEmpty())
        hub_resubscribe_stocks(/*force=*/false); // the same symbols: only what is due
}

void WatchlistScreen::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    hub_unsubscribe_all();
}

void WatchlistScreen::build_ui() {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    splitter_ = new QSplitter(Qt::Horizontal);

    splitter_->addWidget(build_sidebar());
    splitter_->addWidget(build_main_panel());
    splitter_->setStretchFactor(0, 0);
    splitter_->setStretchFactor(1, 1);

    root->addWidget(splitter_);
}

// ── Sidebar ──────────────────────────────────────────────────────────────────

QWidget* WatchlistScreen::build_sidebar() {
    sidebar_ = new QWidget(this);
    sidebar_->setMinimumWidth(180);
    sidebar_->setMaximumWidth(280);

    auto* lay = new QVBoxLayout(sidebar_);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);

    // Panel header
    sidebar_header_ = new QWidget(this);
    sidebar_header_->setFixedHeight(34);
    auto* hl = new QHBoxLayout(sidebar_header_);
    hl->setContentsMargins(12, 0, 8, 0);
    hl->setSpacing(6);

    sidebar_title_ = new QLabel("WATCHLISTS");
    hl->addWidget(sidebar_title_);
    hl->addStretch();

    add_wl_btn_ = new QPushButton("+");
    add_wl_btn_->setFixedSize(24, 24);
    connect(add_wl_btn_, &QPushButton::clicked, this, &WatchlistScreen::on_add_watchlist);
    hl->addWidget(add_wl_btn_);

    lay->addWidget(sidebar_header_);

    // Watchlist list
    wl_list_ = new QListWidget;
    connect(wl_list_, &QListWidget::currentRowChanged, this, &WatchlistScreen::on_watchlist_selected);
    lay->addWidget(wl_list_);

    // Footer count
    wl_count_ = new QLabel("0 lists");
    wl_count_->setFixedHeight(26);
    wl_count_->setAlignment(Qt::AlignCenter);
    lay->addWidget(wl_count_);

    return sidebar_;
}

// ── Main Panel ───────────────────────────────────────────────────────────────

QWidget* WatchlistScreen::build_main_panel() {
    main_panel_ = new QWidget(this);

    auto* lay = new QVBoxLayout(main_panel_);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);

    // Top bar: title + controls
    top_bar_ = new QWidget(this);
    top_bar_->setFixedHeight(34);
    auto* tl = new QHBoxLayout(top_bar_);
    tl->setContentsMargins(14, 0, 14, 0);
    tl->setSpacing(8);

    panel_title_ = new QLabel("Select a watchlist");
    tl->addWidget(panel_title_);

    tl->addStretch();

    stock_count_ = new QLabel;
    tl->addWidget(stock_count_);

    refresh_btn_ = new QPushButton("REFRESH");
    connect(refresh_btn_, &QPushButton::clicked, this, &WatchlistScreen::on_refresh);
    tl->addWidget(refresh_btn_);

    del_wl_btn_ = new QPushButton("DELETE LIST");
    connect(del_wl_btn_, &QPushButton::clicked, this, &WatchlistScreen::on_delete_watchlist);
    tl->addWidget(del_wl_btn_);

    import_csv_btn_ = new QPushButton("IMPORT CSV");
    import_csv_btn_->setEnabled(false);
    connect(import_csv_btn_, &QPushButton::clicked, this, &WatchlistScreen::on_import_csv);
    tl->addWidget(import_csv_btn_);

    export_csv_btn_ = new QPushButton("EXPORT CSV");
    export_csv_btn_->setEnabled(false);
    connect(export_csv_btn_, &QPushButton::clicked, this, &WatchlistScreen::on_export_csv);
    tl->addWidget(export_csv_btn_);

    lay->addWidget(top_bar_);

    // Add stock bar
    add_bar_ = new QWidget(this);
    add_bar_->setFixedHeight(34);
    auto* al = new QHBoxLayout(add_bar_);
    al->setContentsMargins(14, 0, 14, 0);
    al->setSpacing(6);

    add_label_ = new QLabel("ADD:");
    al->addWidget(add_label_);

    add_input_ = new QLineEdit;
    add_input_->setPlaceholderText("AAPL, MSFT, TSLA...");
    add_input_->setFixedHeight(28);
    al->addWidget(add_input_, 1);

    add_btn_ = new QPushButton("ADD");
    connect(add_btn_, &QPushButton::clicked, this, &WatchlistScreen::on_add_stock);
    connect(add_input_, &QLineEdit::returnPressed, this, &WatchlistScreen::on_add_stock);
    al->addWidget(add_btn_);

    remove_btn_ = new QPushButton("REMOVE SELECTED");
    connect(remove_btn_, &QPushButton::clicked, this, &WatchlistScreen::on_remove_stock);
    al->addWidget(remove_btn_);

    lay->addWidget(add_bar_);

    // Table — the main data area
    table_ = new ui::DataTable;
    // The quote columns, then ownership from the local stores (Koyfin's
    // pattern: ownership as watchlist columns, not only a tab). Each is
    // dated in its header tooltip once the rows land.
    table_->set_headers({"SYMBOL", "NAME", "PRICE", "CHANGE", "CHG %", "HIGH", "LOW", "VOLUME", "13F HOLDERS",
                         "Δ HOLDERS", "SI ÷ 13F", "DAYS TO COVER", "INSIDER BUYS 30D"});
    table_->set_column_widths({100, 160, 100, 90, 80, 90, 90, 110, 110, 100, 90, 135, 160});
    connect(&services::OwnershipService::instance(), &services::OwnershipService::watch_updated, this, [this]() {
        refresh_ownership_headers();
        apply_ownership_columns();
    });
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);

    // When the user selects a row, publish its symbol into the linked group.
    // Use itemSelectionChanged rather than cellClicked so keyboard navigation
    // also propagates.
    connect(table_, &QTableWidget::itemSelectionChanged, this, &WatchlistScreen::publish_selection_to_group);

    // Right-click a row: set an alert on it (prefilled with its price), or
    // open it in Equity Research.
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const int row = table_->rowAt(pos.y());
        if (row < 0 || row >= stocks_.size())
            return;
        table_->selectRow(row);
        const QString sym = stocks_[row].symbol;
        QMenu menu(this);
        QAction* add = menu.addAction(QStringLiteral("Add alert on %1…").arg(sym));
        QAction* manage = menu.addAction(QStringLiteral("Manage alerts…"));
        menu.addSeparator();
        QAction* research = menu.addAction(QStringLiteral("Open %1 in Equity Research").arg(sym));
        QAction* chosen = menu.exec(table_->viewport()->mapToGlobal(pos));
        if (chosen == add) {
            const auto it = row_cache_.constFind(sym);
            ui::open_add_alert(this, sym, it != row_cache_.constEnd() ? it->price : qQNaN());
        } else if (chosen == manage) {
            ui::open_alerts_manager(this);
        } else if (chosen == research) {
            ui::open_in_equity_research(sym);
        }
    });

    // Drag-out: hold-and-drag a symbol row to broadcast the ticker to any
    // panel. The provider callback reads the current row at drag-start so
    // keyboard row-changes are reflected without reinstalling the filter.
    symbol_dnd::installDragSource(table_->viewport(), [this]() { return current_symbol(); }, link_group_);

    lay->addWidget(table_, 1);

    // Drop: dropping a symbol onto the watchlist body adds it to the current
    // watchlist. Happens on the main_panel_ so the drop target is generous
    // (header, table, sidebar edge all count).
    symbol_dnd::installDropFilter(main_panel_, [this](const SymbolRef& ref, SymbolGroup) {
        if (current_wl_id_.isEmpty() || !ref.is_valid())
            return;
        finterm::WatchlistRepository::instance().add_stock(current_wl_id_, ref.symbol);
        load_stocks();
    });

    return main_panel_;
}

// ── Theme refresh ───────────────────────────────────────────────────────────

void WatchlistScreen::refresh_theme() {
    // Root
    setStyleSheet(QString("background:%1;").arg(colors::BG_BASE()));

    // Splitter
    if (splitter_)
        splitter_->setStyleSheet(QString("QSplitter::handle { background:%1; width:1px; }").arg(colors::BORDER_DIM()));

    // Sidebar
    if (sidebar_)
        sidebar_->setStyleSheet(
            QString("background:%1; border-right:1px solid %2;").arg(colors::BG_SURFACE(), colors::BORDER_DIM()));

    if (sidebar_header_)
        sidebar_header_->setStyleSheet(
            QString("background:%1; border-bottom:1px solid %2;").arg(colors::BG_RAISED(), colors::BORDER_DIM()));

    if (sidebar_title_)
        sidebar_title_->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; letter-spacing:0.5px; "
                                              "font-family:%3; background:transparent;%4")
                                          .arg(finterm::ui::colors::TEXT_PRIMARY())
                                          .arg(fonts::TINY)
                                          .arg(fonts::DATA_FAMILY()).arg(finterm::ui::colors::HEADING_MARK));

    if (add_wl_btn_)
        add_wl_btn_->setStyleSheet(accent_btn_style() + "QPushButton { padding:0; }"); // 24 px wide: padding would hide the +

    if (wl_list_)
        wl_list_->setStyleSheet(list_style());

    if (wl_count_)
        wl_count_->setStyleSheet(
            QString("background:%1; color:%2; font-size:%3px; border-top:1px solid %4; font-family:%5;")
                .arg(colors::BG_SURFACE())
                .arg(colors::TEXT_SECONDARY())
                .arg(fonts::TINY)
                .arg(colors::BORDER_DIM())
                .arg(fonts::DATA_FAMILY()));

    // Main panel
    if (main_panel_)
        main_panel_->setStyleSheet(QString("background:%1;").arg(colors::BG_BASE()));

    if (top_bar_)
        top_bar_->setStyleSheet(
            QString("background:%1; border-bottom:1px solid %2;").arg(colors::BG_RAISED(), colors::BORDER_DIM()));

    if (panel_title_)
        panel_title_->setStyleSheet(
            QString("color:%1; font-size:%2px; font-weight:700; font-family:%3; background:transparent;")
                .arg(colors::TEXT_PRIMARY())
                .arg(fonts::SMALL)
                .arg(fonts::DATA_FAMILY()));

    if (stock_count_)
        stock_count_->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3; background:transparent;")
                                        .arg(colors::TEXT_SECONDARY())
                                        .arg(fonts::TINY)
                                        .arg(fonts::DATA_FAMILY()));

    if (refresh_btn_)
        refresh_btn_->setStyleSheet(std_btn_style());

    if (del_wl_btn_)
        del_wl_btn_->setStyleSheet(danger_btn_style());

    // Add bar
    if (add_bar_)
        add_bar_->setStyleSheet(
            QString("background:%1; border-bottom:1px solid %2;").arg(colors::BG_SURFACE(), colors::BORDER_DIM()));

    if (add_label_)
        add_label_->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; letter-spacing:0.5px; "
                                          "font-family:%3; background:transparent;")
                                      .arg(colors::TEXT_SECONDARY())
                                      .arg(fonts::TINY)
                                      .arg(fonts::DATA_FAMILY()));

    if (add_input_)
        add_input_->setStyleSheet(input_style());

    if (add_btn_)
        add_btn_->setStyleSheet(accent_btn_style());

    if (remove_btn_)
        remove_btn_->setStyleSheet(danger_btn_style());
}

// ── Data Loading ─────────────────────────────────────────────────────────────

void WatchlistScreen::load_watchlists() {
    auto r = finterm::WatchlistRepository::instance().list_all();
    if (r.is_err()) {
        LOG_ERROR("Watchlist", "Failed to load watchlists");
        watchlists_.clear();
    } else {
        watchlists_ = r.value();
    }

    // Ensure at least one default watchlist exists
    if (watchlists_.isEmpty()) {
        QColor acc(colors::AMBER());
        auto cr = finterm::WatchlistRepository::instance().create("Default", acc.name());
        if (cr.is_ok()) {
            watchlists_.append(cr.value());
            // Add some starter symbols
            auto& repo = finterm::WatchlistRepository::instance();
            repo.add_stock(watchlists_.first().id, "AAPL", "Apple Inc");
            repo.add_stock(watchlists_.first().id, "MSFT", "Microsoft Corp");
            repo.add_stock(watchlists_.first().id, "GOOGL", "Alphabet Inc");
            repo.add_stock(watchlists_.first().id, "AMZN", "Amazon.com Inc");
            repo.add_stock(watchlists_.first().id, "NVDA", "NVIDIA Corp");
            repo.add_stock(watchlists_.first().id, "TSLA", "Tesla Inc");
            repo.add_stock(watchlists_.first().id, "META", "Meta Platforms");
            repo.add_stock(watchlists_.first().id, "JPM", "JPMorgan Chase");
        }
    }

    wl_list_->blockSignals(true);
    wl_list_->clear();
    for (const auto& wl : watchlists_) {
        wl_list_->addItem(wl.name);
    }
    wl_list_->blockSignals(false);

    wl_count_->setText(QString("%1 lists").arg(watchlists_.size()));

    // Select first watchlist
    if (!watchlists_.isEmpty()) {
        wl_list_->setCurrentRow(0);
    }
}

void WatchlistScreen::load_stocks() {
    if (current_wl_id_.isEmpty())
        return;

    auto r = finterm::WatchlistRepository::instance().get_stocks(current_wl_id_);
    if (r.is_err()) {
        stocks_.clear();
    } else {
        stocks_ = r.value();
    }

    stock_count_->setText(QString("%1 symbols").arg(stocks_.size()));
    fetch_quotes();
    request_ownership_columns();
}

void WatchlistScreen::request_ownership_columns() {
    QStringList syms;
    for (const auto& s : stocks_)
        syms << s.symbol;
    if (!syms.isEmpty())
        services::OwnershipService::instance().load_watch(syms);
}

void WatchlistScreen::refresh_ownership_headers() {
    const auto& w = services::OwnershipService::instance().watch_rows();
    if (!w.loaded || !table_)
        return;
    // A holder count is true as of a quarter end, a short figure as of a
    // settlement, an insider count as of the last day the store read — three
    // clocks, stated on the column that runs on each.
    if (auto* hh = table_->horizontalHeaderItem(8))
        hh->setToolTip(QStringLiteral("13F holders and change vs the prior quarter — as of %1")
                           .arg(w.quarter.isValid() ? w.quarter.toString(QStringLiteral("d MMM yyyy"))
                                                    : QStringLiteral("no index")));
    if (auto* hh = table_->horizontalHeaderItem(10))
        hh->setToolTip(
            QStringLiteral("Short interest ÷ 13F shares, days to cover — FINRA %1, published ~%2")
                .arg(w.settlement.isValid() ? w.settlement.toString(QStringLiteral("d MMM yyyy")) : QStringLiteral("—"),
                     w.published_after.isValid() ? w.published_after.toString(QStringLiteral("d MMM"))
                                                 : QStringLiteral("—")));
    if (auto* hh = table_->horizontalHeaderItem(12))
        hh->setToolTip(QStringLiteral("Open-market insider buys, last %1 days — read to %2")
                           .arg(w.days)
                           .arg(w.form4_scanned_to.isValid() ? w.form4_scanned_to.toString(QStringLiteral("d MMM"))
                                                             : QStringLiteral("—")));
}

void WatchlistScreen::apply_ownership_columns() {
    const auto& w = services::OwnershipService::instance().watch_rows();
    if (!w.loaded || !table_)
        return;
    namespace fmt = ui::formatting;
    const QString dim = colors::TEXT_SECONDARY;
    const QLocale loc;
    for (int row = 0; row < table_->rowCount(); ++row) {
        auto* sym_item = table_->item(row, 0);
        if (!sym_item)
            continue;
        const auto it = w.rows.constFind(sym_item->text().trimmed().toUpper());
        const bool have = it != w.rows.constEnd();
        auto put = [&](int col, const QString& text, const QString& colour = {}) {
            auto* item = table_->item(row, col);
            if (!item) {
                item = new QTableWidgetItem;
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                table_->setItem(row, col, item);
            }
            // Rows are reused in place (populate_table): set the colour every
            // time — a row now showing another symbol must not keep the old
            // one's — but touch the item only when something changed.
            if (item->text() != text)
                item->setText(text);
            const QColor fg(colour.isEmpty() ? QString(colors::WHITE()) : colour);
            if (item->foreground().color() != fg)
                item->setForeground(fg);
        };
        if (!have) {
            for (int c = 8; c <= 12; ++c)
                put(c, fmt::placeholder(), dim);
            continue;
        }
        const auto& r = it.value();
        put(8, r.holders ? loc.toString(*r.holders) : fmt::placeholder());
        put(9,
            r.delta_holders ? QStringLiteral("%1%2")
                                  .arg(*r.delta_holders > 0 ? QStringLiteral("+") : QString())
                                  .arg(loc.toString(*r.delta_holders))
                            : fmt::placeholder(),
            r.delta_holders ? (*r.delta_holders > 0   ? QString(colors::POSITIVE())
                               : *r.delta_holders < 0 ? QString(colors::NEGATIVE())
                                                      : dim)
                            : dim);
        put(10, r.sirio ? QString::number(*r.sirio, 'f', 3) : fmt::placeholder(),
            r.sirio && *r.sirio >= 0.2 ? QString(colors::WARNING()) : QString());
        put(11, r.days_to_cover ? QString::number(*r.days_to_cover, 'f', 1) : fmt::placeholder(),
            r.days_to_cover && *r.days_to_cover >= 5.0 ? QString(colors::WARNING()) : QString());
        // Absent means the Form 4 store has not read this window yet — a
        // dash, not a zero the store cannot vouch for.
        put(12,
            !r.insider_buys       ? fmt::placeholder()
            : *r.insider_buys > 0 ? QStringLiteral("%1 by %2 · $%3")
                                        .arg(*r.insider_buys)
                                        .arg(r.insider_buyers)
                                        .arg(fmt::format_compact(r.insider_buy_value))
                                  : QStringLiteral("0"),
            !r.insider_buys         ? dim
            : r.insider_buyers >= 2 ? QString(colors::POSITIVE())
            : *r.insider_buys > 0   ? QString()
                                    : dim);
    }
}

void WatchlistScreen::fetch_quotes() {
    if (stocks_.isEmpty()) {
        table_->clear_data();
        hub_unsubscribe_all();
        return;
    }

    hub_resubscribe_stocks(/*force=*/true);
}

void WatchlistScreen::rebuild_from_cache() {
    QVector<services::QuoteData> quotes;
    quotes.reserve(stocks_.size());
    for (const auto& s : stocks_) {
        if (row_cache_.contains(s.symbol))
            quotes.append(row_cache_.value(s.symbol));
    }
    if (quotes.isEmpty()) {
        // No data yet — show placeholder rows.
        table_->clear_data();
        for (const auto& s : stocks_) {
            table_->add_row({s.symbol, s.name, "--", "--", "--", "--", "--", "--"});
        }
        return;
    }
    populate_table(quotes);
}

void WatchlistScreen::hub_resubscribe_stocks(bool force) {
    auto& hub = datahub::DataHub::instance();
    // Stocks set is dynamic (user selected another watchlist or added/removed
    // a stock). Drop every prior subscription owned by this screen.
    hub.unsubscribe(this);
    hub_active_ = false;
    row_cache_.clear();

    if (stocks_.isEmpty())
        return;

    QStringList topics;
    topics.reserve(stocks_.size());
    for (const auto& s : stocks_) {
        const QString sym = s.symbol;
        const QString topic = QStringLiteral("market:quote:") + sym;
        topics.append(topic);
        hub.subscribe(this, topic, [this, sym](const QVariant& v) {
            if (!v.canConvert<services::QuoteData>())
                return;
            row_cache_.insert(sym, v.value<services::QuoteData>());
            quote_render_.request(); // one render per tick batch
        });
    }
    // force: the user edited the list — bypass min_interval so newly-added
    // tickers resolve immediately instead of waiting for the scheduler tick.
    hub.request(topics, force);
    hub_active_ = true;
}

void WatchlistScreen::hub_unsubscribe_all() {
    if (!hub_active_)
        return;
    datahub::DataHub::instance().unsubscribe(this);
    hub_active_ = false;
}

void WatchlistScreen::populate_table(const QVector<services::QuoteData>& quotes) {
    // In place (DataTable::set_rows): this runs on every live tick batch, and a
    // clear-and-re-add would drop the selection, current row and scroll each time.
    QMap<QString, services::QuoteData> quote_map;
    for (const auto& q : quotes)
        quote_map[q.symbol] = q;

    QVector<QStringList> rows;
    QVector<QString> chg_colors; // per row; WHITE when there is no quote
    rows.reserve(stocks_.size());
    chg_colors.reserve(stocks_.size());
    for (const auto& s : stocks_) {
        auto it = quote_map.find(s.symbol);
        if (it != quote_map.end()) {
            const auto& q = it.value();
            rows.append({q.symbol, q.name.isEmpty() ? s.name : q.name, QString("$%1").arg(q.price, 0, 'f', 2),
                         std::isfinite(q.change)
                             ? QString("%1%2").arg(q.change >= 0 ? "+" : "").arg(q.change, 0, 'f', 2)
                             : ui::formatting::placeholder(),
                         ui::formatting::format_percent(q.change_pct, 2, true), QString("$%1").arg(q.high, 0, 'f', 2),
                         QString("$%1").arg(q.low, 0, 'f', 2), ui::formatting::format_compact_volume(q.volume)});
            chg_colors.append(ui::change_color(q.change_pct)); // neutral when unknown (NaN)
        } else {
            rows.append({s.symbol, s.name, "--", "--", "--", "--", "--", "--"});
            chg_colors.append(colors::WHITE());
        }
    }
    table_->set_rows(rows);
    for (int row = 0; row < rows.size(); ++row) {
        table_->set_cell_color(row, 3, chg_colors[row]);
        table_->set_cell_color(row, 4, chg_colors[row]);
    }
    apply_ownership_columns();
}

// ── Slots ────────────────────────────────────────────────────────────────────

void WatchlistScreen::on_watchlist_selected(int row) {
    if (row < 0 || row >= watchlists_.size())
        return;
    current_wl_id_ = watchlists_[row].id;
    panel_title_->setText(watchlists_[row].name.toUpper());
    load_stocks();
    if (import_csv_btn_)
        import_csv_btn_->setEnabled(true);
    if (export_csv_btn_)
        export_csv_btn_->setEnabled(true);
    ScreenStateManager::instance().notify_changed(this);
}

void WatchlistScreen::on_add_watchlist() {
    bool ok = false;
    QString name = QInputDialog::getText(this, "New Watchlist", "Name:", QLineEdit::Normal, "", &ok);
    if (!ok || name.trimmed().isEmpty())
        return;

    auto r = finterm::WatchlistRepository::instance().create(name.trimmed());
    if (r.is_ok()) {
        load_watchlists();
        // Select the new one (last in list)
        wl_list_->setCurrentRow(watchlists_.size() - 1);
    }
}

void WatchlistScreen::on_delete_watchlist() {
    if (current_wl_id_.isEmpty())
        return;

    auto reply = QMessageBox::question(this, "Delete Watchlist",
                                       "Are you sure you want to delete this watchlist and all its stocks?",
                                       QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (reply != QMessageBox::Yes)
        return;

    finterm::WatchlistRepository::instance().remove(current_wl_id_);
    current_wl_id_.clear();
    table_->clear_data();
    panel_title_->setText("Select a watchlist");
    stock_count_->clear();
    if (import_csv_btn_)
        import_csv_btn_->setEnabled(false);
    if (export_csv_btn_)
        export_csv_btn_->setEnabled(false);
    load_watchlists();
}

void WatchlistScreen::on_add_stock() {
    if (current_wl_id_.isEmpty())
        return;

    QString text = add_input_->text().trimmed().toUpper();
    if (text.isEmpty())
        return;

    auto& repo = finterm::WatchlistRepository::instance();
    for (auto& s : text.split(",")) {
        QString symbol = s.trimmed();
        if (!symbol.isEmpty()) {
            repo.add_stock(current_wl_id_, symbol);
        }
    }

    add_input_->clear();
    load_stocks();
}

void WatchlistScreen::on_remove_stock() {
    if (current_wl_id_.isEmpty())
        return;

    int row = table_->currentRow();
    if (row < 0 || row >= stocks_.size())
        return;

    QString symbol = stocks_[row].symbol;
    finterm::WatchlistRepository::instance().remove_stock(current_wl_id_, symbol);
    load_stocks();
}

void WatchlistScreen::on_refresh() {
    if (!current_wl_id_.isEmpty()) {
        fetch_quotes();
    }
}

void WatchlistScreen::on_export_csv() {
    if (current_wl_id_.isEmpty())
        return;

    QString wl_name;
    for (const auto& wl : watchlists_) {
        if (wl.id == current_wl_id_) {
            wl_name = wl.name;
            break;
        }
    }
    if (wl_name.isEmpty())
        return;

    const QString path =
        QFileDialog::getSaveFileName(this, "Export Watchlist to CSV", wl_name + ".csv", "CSV Files (*.csv)");
    if (path.isEmpty())
        return;

    ui::formatting::CsvWriter writer(path);
    if (!writer.ok()) {
        QMessageBox::warning(this, "Export failed",
                             QString("Could not open file for writing:\n%1\n\n%2").arg(path).arg(writer.error()));
        return;
    }

    writer.write_row({"SYMBOL", "NAME", "PRICE", "CHANGE", "CHG %", "HIGH", "LOW", "VOLUME"});

    int written = 0;
    int unquoted = 0;
    for (const auto& s : stocks_) {
        const auto it = row_cache_.find(s.symbol);
        if (it == row_cache_.end()) {
            // No live quote yet — write symbol + saved name, leave the
            // numeric fields blank. Better than dropping the row silently.
            writer.write_row({s.symbol, s.name, {}, {}, {}, {}, {}, {}});
            ++unquoted;
            continue;
        }
        const auto& q = it.value();
        writer.write_row({q.symbol, q.name.isEmpty() ? s.name : q.name, QString::number(q.price, 'f', 2),
                          // Unknown change (NaN) exports as an empty cell, not "nan".
                          std::isfinite(q.change) ? QString::number(q.change, 'f', 2) : QString(),
                          std::isfinite(q.change_pct) ? QString::number(q.change_pct, 'f', 2) : QString(),
                          QString::number(q.high, 'f', 2), QString::number(q.low, 'f', 2),
                          ui::formatting::format_compact_volume(q.volume)});
        ++written;
    }

    if (!writer.finalize()) {
        QMessageBox::warning(this, "Export failed",
                             QString("Failed while writing CSV:\n%1\n\n%2").arg(path).arg(writer.error()));
        return;
    }

    if (unquoted > 0) {
        QMessageBox::information(this, "Export complete",
                                 QString("Exported %1 rows (%2 without live quotes — fields left blank).")
                                     .arg(written + unquoted)
                                     .arg(unquoted));
    }
}

void WatchlistScreen::on_import_csv() {
    if (current_wl_id_.isEmpty())
        return;

    const QString path = QFileDialog::getOpenFileName(this, "Import Watchlist CSV", {}, "CSV Files (*.csv)");
    if (path.isEmpty())
        return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, "Import failed",
                             QString("Could not open file for reading:\n%1\n\n%2").arg(path).arg(f.errorString()));
        return;
    }

    QTextStream in(&f);
    in.setEncoding(QStringConverter::Utf8);

    const QString header_line = in.readLine();
    if (header_line.isEmpty()) {
        QMessageBox::warning(this, "Import failed", "CSV is empty.");
        return;
    }

    const QStringList headers = ui::formatting::CsvWriter::parse_row(header_line);
    int sym_col = -1;
    int name_col = -1;
    for (int i = 0; i < headers.size(); ++i) {
        const QString h = headers[i].trimmed().toUpper();
        if (h == "SYMBOL")
            sym_col = i;
        else if (h == "NAME")
            name_col = i;
    }
    if (sym_col == -1) {
        QMessageBox::warning(this, "Import failed", "CSV is missing a SYMBOL column.");
        return;
    }

    // Build a case-insensitive set of symbols already in this watchlist so we
    // dedup without hitting the repository for every row.
    QSet<QString> existing;
    existing.reserve(stocks_.size());
    for (const auto& s : stocks_)
        existing.insert(s.symbol.trimmed().toUpper());

    int imported = 0;
    int skipped_dupe = 0;
    int skipped_blank = 0;

    auto& repo = finterm::WatchlistRepository::instance();

    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.trimmed().isEmpty())
            continue;

        const QStringList fields = ui::formatting::CsvWriter::parse_row(line);
        if (sym_col >= fields.size()) {
            ++skipped_blank;
            continue;
        }
        const QString sym = fields[sym_col].trimmed();
        if (sym.isEmpty()) {
            ++skipped_blank;
            continue;
        }
        const QString upper = sym.toUpper();
        if (existing.contains(upper)) {
            ++skipped_dupe;
            continue;
        }

        QString name;
        if (name_col != -1 && name_col < fields.size())
            name = fields[name_col].trimmed();

        repo.add_stock(current_wl_id_, sym, name);
        existing.insert(upper);
        ++imported;
    }

    load_stocks();

    QMessageBox::information(this, "Import complete",
                             QString("Imported %1 new symbols.\nSkipped %2 duplicates, %3 blank rows.")
                                 .arg(imported)
                                 .arg(skipped_dupe)
                                 .arg(skipped_blank));
}

// ── IStatefulScreen ───────────────────────────────────────────────────────────

QVariantMap WatchlistScreen::save_state() const {
    return {
        {"watchlist_id", current_wl_id_},
    };
}

void WatchlistScreen::restore_state(const QVariantMap& state) {
    const QString wl_id = state.value("watchlist_id").toString();
    if (wl_id.isEmpty())
        return;

    // Find and select the matching watchlist row
    for (int i = 0; i < watchlists_.size(); ++i) {
        if (watchlists_[i].id == wl_id) {
            wl_list_->setCurrentRow(i);
            on_watchlist_selected(i);
            return;
        }
    }
    // Watchlist not found (may have been deleted) — leave default selection
}

// ── IGroupLinked ─────────────────────────────────────────────────────────────

void WatchlistScreen::on_group_symbol_changed(const SymbolRef& ref) {
    if (!table_ || !ref.is_valid())
        return;
    // Select the row whose symbol matches; scroll into view. No-op if the
    // ticker isn't in this watchlist.
    for (int r = 0; r < stocks_.size(); ++r) {
        if (stocks_[r].symbol.compare(ref.symbol, Qt::CaseInsensitive) == 0) {
            QSignalBlocker block(table_); // avoid re-emitting publish
            table_->selectRow(r);
            table_->scrollToItem(table_->item(r, 0), QAbstractItemView::PositionAtCenter);
            return;
        }
    }
}

SymbolRef WatchlistScreen::current_symbol() const {
    if (!table_)
        return {};
    const int r = table_->currentRow();
    if (r < 0 || r >= stocks_.size())
        return {};
    return SymbolRef::equity(stocks_[r].symbol);
}

void WatchlistScreen::publish_selection_to_group() {
    if (link_group_ == SymbolGroup::None || !table_)
        return;
    const int r = table_->currentRow();
    if (r < 0 || r >= stocks_.size())
        return;
    const SymbolRef ref = SymbolRef::equity(stocks_[r].symbol);
    SymbolContext::instance().set_group_symbol(link_group_, ref, this);
}

} // namespace finterm::screens
