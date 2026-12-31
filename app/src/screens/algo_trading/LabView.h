#pragma once
// src/screens/algo_trading/LabView.h
//
// STRATEGY › LEARN › a lab: predict, run, check. The labs come from the reference engine's catalogue
// (vectorbt_provider.py lab_catalog → vbt_lab.lab_catalog): a question with choices, a strategy to
// run it on. CHECK runs the lab (vectorbt_provider.py lab) on the symbol and years given and shows
// what it measured, whether the prediction was right and why, with a chart, table or checklist.

#include "services/algo_trading/AlgoTradingTypes.h"
#include "services/backtesting/BacktestRequest.h"

#include <QJsonObject>
#include <QVector>
#include <QWidget>

class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QVBoxLayout;

namespace finterm::services::backtest {
struct BtOutcome;
}
namespace finterm::ui {
class InputMemory;
class TimeSeriesChart;
} // namespace finterm::ui

namespace finterm::screens {

/// The reference-engine request LEARN sends for `s` on `symbol`: `years` up to today, the cost preset, the
/// strategy's timeframe and stops (the demo and every lab).
services::backtest::BtSetup learn_setup(const services::algo::AlgoStrategy& s, const QString& symbol, int years,
                                        const QString& cost_preset);

class LabView : public QWidget {
    Q_OBJECT
  public:
    explicit LabView(QWidget* parent = nullptr);
    ~LabView() override;

    /// The strategies a lab can run: the lessons, then the user's saved ones.
    void set_lessons(const QVector<services::algo::AlgoTemplate>& lessons);
    /// Show `lab` (one catalogue entry); cancels a running check.
    void set_lab(const QJsonObject& lab);
    void cancel_run();

  private:
    void build_ui();
    void fill_strategies();
    void run_check();
    void on_finished(quint64 run_id, const services::backtest::BtOutcome& outcome);
    void show_result(const QJsonObject& d);
    void clear_result();
    void set_status(const QString& text, const QString& tone);
    void update_check_button();
    const services::algo::AlgoStrategy* chosen_strategy() const;

    QJsonObject lab_;
    QVector<services::algo::AlgoTemplate> lessons_;
    QVector<services::algo::AlgoStrategy> saved_;
    quint64 run_id_ = 0;
    QString asked_choice_; ///< the prediction the running check was started with

    QLabel* title_ = nullptr;
    QLabel* goal_ = nullptr;
    QLabel* question_ = nullptr;
    QWidget* choices_host_ = nullptr;
    QVBoxLayout* choices_layout_ = nullptr;
    QButtonGroup* choices_ = nullptr;
    QWidget* strategy_row_ = nullptr;
    QComboBox* strategy_ = nullptr;
    QWidget* symbol_box_ = nullptr;
    QWidget* years_box_ = nullptr;
    QWidget* costs_box_ = nullptr;
    QLineEdit* symbol_ = nullptr;
    QSpinBox* years_ = nullptr;
    QComboBox* costs_ = nullptr;
    QWidget* others_row_ = nullptr;
    QLineEdit* others_ = nullptr;
    QPushButton* check_btn_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* verdict_ = nullptr;
    QLabel* values_ = nullptr;
    QLabel* explain_ = nullptr;
    QLabel* checklist_ = nullptr;
    ui::TimeSeriesChart* chart_ = nullptr;
    QLabel* table_title_ = nullptr;
    QTableWidget* table_ = nullptr;
    ui::InputMemory* memory_ = nullptr;
};

} // namespace finterm::screens
