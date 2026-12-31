// src/screens/algo_trading/StrategyListPanel.h
#pragma once
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace finterm::screens {

/// STRATEGY › MY STRATEGIES: the saved rule strategies, with OPEN (edit in BUILD), BACKTEST, SCAN,
/// PAPER TRADE and DELETE.
class StrategyListPanel : public QWidget {
    Q_OBJECT
  public:
    explicit StrategyListPanel(QWidget* parent = nullptr);

  signals:
    void open_requested(const finterm::services::algo::AlgoStrategy& strategy);
    /// SCAN: find the symbols that meet its BUY WHEN rules now.
    void scan_requested(const finterm::services::algo::AlgoStrategy& strategy);
    /// A paper trade was asked for: show PAPER TRADE.
    void open_paper();

  private:
    void build_ui();
    void render();
    const services::algo::AlgoStrategy* selected() const;
    void update_actions();
    void set_status(const QString& text, const QString& tone);

    QLineEdit* search_ = nullptr;
    QLineEdit* symbol_edit_ = nullptr;
    QTableWidget* table_ = nullptr;
    QPushButton* open_btn_ = nullptr;
    QPushButton* backtest_btn_ = nullptr;
    QPushButton* scan_btn_ = nullptr;
    QPushButton* paper_btn_ = nullptr;
    QPushButton* delete_btn_ = nullptr;
    QLabel* status_ = nullptr;
    QVector<services::algo::AlgoStrategy> strategies_;
    bool loaded_ = false;
};

} // namespace finterm::screens
