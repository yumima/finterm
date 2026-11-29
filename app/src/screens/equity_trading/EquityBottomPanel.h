#pragma once
// Equity Bottom Panel — tabbed: Positions, Holdings, Orders, Funds, Stats

#include "screens/equity_trading/EquityTypes.h"
#include "trading/BrokerInterface.h"
#include "trading/TradingTypes.h"

#include <QLabel>
#include <QMap>
#include <QTabWidget>
#include <QTableWidget>
#include <QVector>
#include <QWidget>

// Qt classes at global scope: `class QX*` written inside the namespace
// would declare a different, namespaced QX where Qt's isn't yet seen.
class QPushButton;

namespace finterm::screens::equity {

class EquityBottomPanel : public QWidget {
    Q_OBJECT
  public:
    explicit EquityBottomPanel(QWidget* parent = nullptr);

    // Paper mode data
    void set_paper_positions(const QVector<trading::PtPosition>& positions);
    void set_paper_orders(const QVector<trading::PtOrder>& orders);
    void set_paper_trades(const QVector<trading::PtTrade>& trades);
    void set_paper_stats(const trading::PtStats& stats);

    // Live broker data
    void set_positions(const QVector<trading::BrokerPosition>& positions);
    void set_holdings(const QVector<trading::BrokerHolding>& holdings);
    void set_orders(const QVector<trading::BrokerOrderInfo>& orders);
    void set_funds(const trading::BrokerFunds& funds);
    void set_calendar(const QVector<trading::MarketCalendarDay>& days);
    void set_clock(const trading::MarketClock& clock);
    void set_time_sales(const QVector<trading::BrokerTrade>& trades); // bulk load
    void prepend_trade(const trading::BrokerTrade& trade);            // live append at top

  signals:
    void cancel_order_requested(const QString& order_id);
    void modify_order_requested(const QString& order_id, double new_qty, double new_price);
    void import_holdings_requested(const QVector<trading::BrokerHolding>& holdings);

  private:
    void setup_positions_tab();
    void setup_holdings_tab();
    void setup_orders_tab();
    void setup_funds_tab();
    void setup_stats_tab();
    void setup_calendar_tab();
    void setup_time_sales_tab();
    void setup_auctions_tab();

    static QTableWidgetItem* ensure_item(QTableWidget* table, int row, int col);

    QTabWidget* tabs_ = nullptr;

    QTableWidget* positions_table_ = nullptr;
    QTableWidget* holdings_table_ = nullptr;
    QLabel* holdings_invested_label_ = nullptr;
    QLabel* holdings_current_label_ = nullptr;
    QLabel* holdings_pnl_label_ = nullptr;
    QLabel* holdings_pnl_pct_label_ = nullptr;
    QLabel* holdings_count_label_ = nullptr;
    QPushButton* holdings_import_btn_ = nullptr;
    QVector<trading::BrokerHolding> last_holdings_;
    QTableWidget* orders_table_ = nullptr;
    QTableWidget* calendar_table_ = nullptr;
    QTableWidget* time_sales_table_ = nullptr;
    QMap<QString, QString> condition_codes_; // code → description cache
    QTableWidget* auctions_table_ = nullptr;

    // Clock banner labels
    QLabel* clock_status_label_ = nullptr;
    QLabel* clock_next_label_ = nullptr;

    // Funds labels
    QLabel* available_label_ = nullptr;
    QLabel* used_margin_label_ = nullptr;
    QLabel* total_label_ = nullptr;
    QLabel* collateral_label_ = nullptr;

    // Stats labels
    QLabel* stat_values_[5] = {};
};

} // namespace finterm::screens::equity
