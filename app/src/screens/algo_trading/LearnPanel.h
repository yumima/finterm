#pragma once
// LEARN tab of ALGO: canonical strategies, each with what it bets on, when it wins and loses, and a
// one-click demo — a real backtest (the reference engine, costs on) shown bar by bar in ReplayView.

#include "services/algo_trading/AlgoTradingTypes.h"

#include <QVector>
#include <QJsonArray>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QStackedWidget;

namespace finterm::services::backtest {
struct BtOutcome;
}
namespace finterm::ui {
class InputMemory;
}

namespace finterm::screens {

class LabView;
class ReplayView;

class LearnPanel : public QWidget {
    Q_OBJECT
  public:
    explicit LearnPanel(QWidget* parent = nullptr);
    ~LearnPanel() override;

  signals:
    /// "Change it": the lesson's strategy, to open in the builder as a new one.
    void open_in_builder(const finterm::services::algo::AlgoStrategy& s);
    /// A paper trade was asked for: show ALGO › PAPER.
    void open_paper();

  private:
    void build_ui();
    void show_lesson(int row);
    void show_lab(int row);
    void load_labs();
    void run_demo();
    void on_finished(quint64 run_id, const services::backtest::BtOutcome& outcome);
    void set_status(const QString& text, const QString& tone);
    void cancel_run();

    QVector<services::algo::AlgoTemplate> lessons_;
    int current_ = -1;
    quint64 run_id_ = 0;
    quint64 catalog_run_ = 0;
    QJsonArray labs_;

    QListWidget* list_ = nullptr;
    QListWidget* labs_list_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    LabView* lab_view_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* meta_ = nullptr;
    QLabel* idea_ = nullptr;
    QLabel* rules_ = nullptr;
    QLabel* wins_ = nullptr;
    QLabel* loses_ = nullptr;
    QLabel* watch_ = nullptr;
    QLineEdit* symbol_ = nullptr;
    QSpinBox* years_ = nullptr;
    QComboBox* costs_ = nullptr;
    QPushButton* run_btn_ = nullptr;
    QPushButton* builder_btn_ = nullptr;
    QPushButton* backtest_btn_ = nullptr;
    QPushButton* paper_btn_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* summary_ = nullptr;
    ReplayView* replay_ = nullptr;
    ui::InputMemory* memory_ = nullptr;
};

} // namespace finterm::screens
