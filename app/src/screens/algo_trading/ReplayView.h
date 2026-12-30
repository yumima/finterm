#pragma once
// ReplayView — a rule set's backtest, bar by bar (the engine's `replay` block, vbt_engine.replay_block).
//
// The chart shows only what the strategy could know at the current bar: price, the indicators its
// rules read, the levels they compare with, the fills so far and the equity. Beside it, the bar
// itself: every condition with its values and whether it holds, the decision taken at the close,
// the fills on the bar (price, the open it filled against, slippage, commission) and the account.
// Step with the buttons or ← → (Home / End), play with Space.

#include <QJsonObject>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class QSplitter;
class QTimer;

namespace finterm::ui {
class TimeSeriesChart;
}

namespace finterm::screens {

class ReplayView : public QWidget {
    Q_OBJECT
  public:
    explicit ReplayView(QWidget* parent = nullptr);

    /// Load a run (`data.replay` of the replay command) and show its first bar.
    void set_replay(const QJsonObject& replay);
    void clear();
    /// Show the last bar (the present, for a paper trade).
    void go_to_last();
    /// Play from the first bar.
    void play_from_start() {
        set_playing(false);
        go_to(0);
        set_playing(true);
    }
    /// Puts the account's value at the shown bar on a line of its own above the chart and allows a lower chart,
    /// for a page that shows more than the replay (PAPER). Off unless called, so LEARN stays as it is.
    void keep_account_in_view();
    bool has_data() const { return n_ > 0; }

  protected:
    void keyPressEvent(QKeyEvent* e) override;
    void hideEvent(QHideEvent* e) override;

  private:
    struct Operand {
        QString label;
        QString indicator;
        bool price = false;
        QVector<double> v; ///< one per bar, NaN while it warms up
        int pane = 0;
    };
    struct Condition {
        QString side; ///< entry | exit
        QString text;
        QString op;
        int lookback = 0;
        int a = -1, b = -1; ///< operand indexes (b = -1: compared with levels, or none)
        QVector<double> levels;
        QVector<bool> met;
    };
    struct Fill {
        int bar = 0;
        bool buy = true;
        double qty = 0, price = 0, ref = 0, commission = 0;
        QString reason;
    };
    /// One drawn series: its finite points, and the bar of each (to reveal up to a bar).
    struct Drawn {
        int handle = -1;
        QVector<double> xs, ys;
        QVector<int> bars;
    };

    void build_ui();
    void build_chart();
    void add_drawn(const QString& name, const QVector<double>& values, int pane, bool dashed, int palette);
    void go_to(int bar);
    void step(int delta);
    void set_playing(bool on);
    void jump_trade(int direction);
    void render_chart();
    void render_bar();
    QString condition_html(const Condition& c) const;
    QString decision_text() const;
    QString account_text() const;
    QString fill_html(const Fill& f) const;

    // data
    int n_ = 0;
    QString symbol_;
    QString fill_mode_;
    QString entry_logic_, exit_logic_;
    QStringList dates_;
    QVector<double> xs_, open_, high_, low_, close_, position_, cash_, equity_;
    QVector<bool> entry_, exit_;
    QVector<Operand> operands_;
    QVector<Condition> conditions_;
    QVector<Fill> fills_;
    QVector<Drawn> drawn_;
    QVector<QPair<double, int>> hlines_; ///< level, pane
    int close_series_ = -1;
    int cur_ = 0;

    // widgets
    QPushButton* first_btn_ = nullptr;
    QPushButton* back_btn_ = nullptr;
    QPushButton* play_btn_ = nullptr;
    QPushButton* fwd_btn_ = nullptr;
    QPushButton* last_btn_ = nullptr;
    QPushButton* prev_trade_btn_ = nullptr;
    QPushButton* next_trade_btn_ = nullptr;
    QComboBox* speed_ = nullptr;
    QComboBox* window_ = nullptr;
    QSlider* slider_ = nullptr;
    QLabel* where_ = nullptr;
    QLabel* account_ = nullptr; ///< hidden unless keep_account_in_view()
    QSplitter* split_ = nullptr;
    ui::TimeSeriesChart* chart_ = nullptr;
    QLabel* bar_ = nullptr;
    QTimer* timer_ = nullptr;
};

} // namespace finterm::screens
