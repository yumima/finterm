#pragma once
// QUANT LAB › FACTORS › Indicator Ranking: does an indicator rank stocks by their next returns?
// (scripts/algo_trading/factor_research.py does the measuring.)

#include <QJsonObject>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTextEdit;

namespace finterm::ui {
class BarChart;
class TimeSeriesChart;
} // namespace finterm::ui

namespace finterm::screens {

class RuleSeriesEditor;

class FactorPanel : public QWidget {
    Q_OBJECT
  public:
    explicit FactorPanel(QWidget* parent = nullptr);

  private:
    void build_ui();
    void on_run();
    void on_result(const QJsonObject& r);
    void set_status(const QString& text, const QString& tone);

    QComboBox* preset_combo_ = nullptr;
    RuleSeriesEditor* factor_ = nullptr;
    QComboBox* direction_combo_ = nullptr;
    QTextEdit* symbols_edit_ = nullptr;
    QComboBox* horizon_combo_ = nullptr;
    QSpinBox* years_spin_ = nullptr;
    QSpinBox* groups_spin_ = nullptr;
    QSpinBox* choose_spin_ = nullptr;
    QPushButton* run_btn_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* idea_ = nullptr;
    QLabel* verdict_ = nullptr;
    QLabel* stats_ = nullptr;
    QLabel* invest_chosen_ = nullptr;  // the stocks known at the start
    QLabel* invest_beside_ = nullptr;  // today's whole list, SPY
    QLabel* invest_missing_ = nullptr; // what flatters even the first
    QLabel* invest_ = nullptr;
    QLabel* notes_ = nullptr;
    ui::BarChart* groups_chart_ = nullptr;
    ui::TimeSeriesChart* spread_chart_ = nullptr;
    ui::TimeSeriesChart* invest_chart_ = nullptr;
    bool running_ = false;
};

} // namespace finterm::screens
