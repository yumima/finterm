#pragma once
// src/screens/algo_trading/PaperPanel.h
//
// ALGO › PAPER: strategies being paper traded. Each is a frozen copy of a strategy on one symbol from a
// start date (AlgoTradingService::start_paper). Shown, it is recomputed with the BACKTEST engine from the
// start date to the last completed session — the indicators warmed on the bars before, so the rules act
// from the first close — and the table says how it stands and what the rules ask for at the next open.
// Selecting one opens its replay. Nothing is sent to a broker.
// REPLAY LAST YEAR plays the selected one's strategy over the past year instead: a backtest, shown until another
// is selected or the list is refreshed, never stored and never in the table.

#include "screens/algo_trading/PaperRules.h"
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QDate>
#include <QHash>
#include <QSet>
#include <QJsonObject>
#include <QVector>
#include <QWidget>

class QLabel;
class QPushButton;
class QTableWidget;

namespace finterm::services::backtest {
struct BtOutcome;
}

namespace finterm::screens {

class ReplayView;

class PaperPanel : public QWidget {
    Q_OBJECT
  public:
    explicit PaperPanel(QWidget* parent = nullptr);
    ~PaperPanel() override;

  protected:
    void showEvent(QShowEvent* e) override;

  private:
    struct Result {
        QJsonObject data;  ///< the run (performance, tradeStats, replay)
        QString message;   ///< why there is no run (waiting for the first close, or the error)
        bool waiting = false;
        /// Its start day is the last close: no fill yet; `data` is a short run ENDING that day, read only for the
        /// rules' decision at its close (the paper trade is flat then).
        bool first_day = false;
    };

    void build_ui();
    void on_loaded(const QVector<services::algo::AlgoPaperTrade>& trades);
    void refresh();
    void run_next();
    void on_finished(quint64 run_id, const services::backtest::BtOutcome& outcome);
    void render_row(int row);
    void show_selected();
    void stop_selected();
    void rehearse_selected();
    void on_rehearsed(const services::backtest::BtOutcome& outcome);
    void cancel_rehearsal();
    void update_rehearse_button();
    void set_status(const QString& text, const QString& tone);
    void set_error(const QString& text);
    int selected_row() const;

    QVector<services::algo::AlgoPaperTrade> trades_;
    QHash<QString, Result> results_;   ///< by paper trade id
    QVector<int> queue_;               ///< rows still to compute
    QString running_id_;
    QSet<QString> one_bar_;            ///< ids whose period the engine found to hold one bar: run as a first day
    bool running_first_day_ = false;
    quint64 run_id_ = 0;
    quint64 rehearsal_run_id_ = 0;
    QString rehearsal_id_;             ///< the paper trade last rehearsed, until its paper results are shown again
    QDateTime refreshed_at_;
    bool loaded_once_ = false;

    QTableWidget* table_ = nullptr;
    QPushButton* rehearse_btn_ = nullptr;
    QPushButton* refresh_btn_ = nullptr;
    QPushButton* stop_btn_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* error_ = nullptr; ///< a refused start / stop: stays until the next one, the list's progress cannot hide it
    QLabel* summary_ = nullptr;
    ReplayView* replay_ = nullptr;
};

} // namespace finterm::screens
