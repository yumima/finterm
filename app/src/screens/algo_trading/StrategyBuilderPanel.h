// src/screens/algo_trading/StrategyBuilderPanel.h
#pragma once
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QWidget>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace finterm::screens {

class RuleListEditor;

/// STRATEGY › BUILD: a strategy's entry and exit rules, timeframe and stops; a plain-language reading of
/// what it does; SAVE to MY STRATEGIES; NEXT STEP hands it as edited, saved or not, to BACKTEST (strategy
/// "rules"), SCAN or PAPER TRADE.
class StrategyBuilderPanel : public QWidget {
    Q_OBJECT
  public:
    explicit StrategyBuilderPanel(QWidget* parent = nullptr);

    /// Edit a saved strategy (MY STRATEGIES' OPEN).
    void load_strategy(const services::algo::AlgoStrategy& s);
    /// The strategy as edited (id empty until it is saved once).
    services::algo::AlgoStrategy current() const;

  signals:
    /// Any edit (the screen saves the draft with its state).
    void changed();
    /// SCAN: find the symbols that meet its BUY WHEN rules now.
    void scan_requested(const finterm::services::algo::AlgoStrategy& strategy);
    /// A paper trade was asked for: show PAPER TRADE.
    void open_paper();

  private:
    void build_ui();
    /// The symbol of NEXT STEP; empty (and said) when none is typed.
    QString next_symbol(const QString& missing);
    void start_new();
    void update_summary();
    void set_status(const QString& text, const QString& tone);
    QString entry_problem() const; ///< empty when its BUY WHEN rules can be scanned for
    QString problem() const;       ///< empty when the strategy can be tested

    QString id_;
    QLineEdit* name_edit_ = nullptr;
    QLineEdit* desc_edit_ = nullptr;
    QComboBox* template_combo_ = nullptr; ///< START FROM: the strategy library
    QComboBox* timeframe_combo_ = nullptr;
    RuleListEditor* entry_ = nullptr;
    RuleListEditor* exit_ = nullptr;
    QDoubleSpinBox* stop_spin_ = nullptr;
    QDoubleSpinBox* take_spin_ = nullptr;
    QDoubleSpinBox* trail_spin_ = nullptr;
    QLabel* summary_ = nullptr;
    QLineEdit* symbol_edit_ = nullptr;
    QPushButton* save_btn_ = nullptr;
    QPushButton* backtest_btn_ = nullptr;
    QPushButton* scan_btn_ = nullptr;
    QPushButton* paper_btn_ = nullptr;
    QLabel* status_ = nullptr;
    QString saving_id_;   ///< the strategy being saved (empty: no save in flight); NEW or OPEN may change id_ meanwhile
    QString saving_name_; ///< its name, for the status line
};

} // namespace finterm::screens
