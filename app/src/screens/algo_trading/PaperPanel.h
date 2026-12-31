#pragma once
// src/screens/algo_trading/PaperPanel.h
//
// STRATEGY › PAPER TRADE: strategies being paper traded. Each is a frozen copy of a strategy on one symbol from a
// start date (AlgoTradingService::start_paper). Shown, it is recomputed with the BACKTEST engine from the
// start date to the last price bar received — the indicators warmed on the bars before, so the rules act
// from the first close — and the table says how it stands and what the rules ask for at the next open.
// Selecting one opens its replay. Nothing is sent to a broker.
// REPLAY LAST YEAR plays the selected one's strategy over the past year instead: a backtest, shown until another
// is selected or the list is refreshed, never stored and never in the table.

#include "screens/algo_trading/PaperRules.h"
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QDate>
#include <QHash>
#include <QMap>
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
    bool eventFilter(QObject* watched, QEvent* e) override; ///< the list's: whether a mouse button is held on it

  private:
    struct Result {
        QJsonObject data;  ///< the run (performance, tradeStats, replay)
        QString message;   ///< why there is no run (waiting for the first close, or the error)
        bool waiting = false;
        /// One price bar since its start: no fill yet; `data` is a short run ENDING with that bar, read only for the
        /// rules' decision at its close (the paper trade is flat then).
        bool first_day = false;
        /// The symbol has one price bar in all, which the engine cannot run: no decision, and `message` says so.
        bool short_history = false;
    };

    void build_ui();
    void on_loaded(const QVector<services::algo::AlgoPaperTrade>& trades);
    void refresh();
    void run_next();
    void on_finished(quint64 run_id, const services::backtest::BtOutcome& outcome);
    void render_row(int row);
    void show_selected();
    void show_replay(bool on);
    /// The list's height: with a replay shown only its rows, at most three, so that the replay fits below it.
    /// While a mouse button is held on the list it stays as it is, and fits once the button is let go.
    void fit_list();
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
    QSet<QString> enough_bars_;        ///< ids whose short run found two bars or more since the start: run from there
    QHash<QString, int> lead_days_;    ///< by id, after a refusal for too few bars: days before its start to run from
    QSet<QString> no_bar_;             ///< ids the engine said have no bar since their start
    QSet<QString> only_bar_;           ///< ids whose symbol has one bar in all: their next run asks for its day
    QDate running_end_;                ///< the last day the run asked for
    bool running_probe_ = false;       ///< the run is a short one, whose dates say how far the trade is
    QMap<QString, QDate> last_bars_;   ///< the last price bar received, by symbol; an invalid date when none came
    quint64 run_id_ = 0;
    quint64 rehearsal_run_id_ = 0;
    QString rehearsal_id_;             ///< the paper trade last rehearsed, until its paper results are shown again
    QDateTime refreshed_at_;
    bool loaded_once_ = false;
    bool list_held_ = false;           ///< a mouse button is down on the list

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
