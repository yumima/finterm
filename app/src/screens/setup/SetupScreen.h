// src/screens/setup/SetupScreen.h
// First-run setup screen — shown when Python environment is not installed.
// Displays setup steps with progress bars; setup starts by itself (RETRY SETUP if it stops).
#pragma once

#include <QCheckBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

namespace finterm::python {
struct SetupProgress;
}

namespace finterm::net {
class NetSpeedMeter;
}

namespace finterm::ui {
class SpeedSparkline;
}

namespace finterm::screens {

class SetupScreen : public QWidget {
    Q_OBJECT
  public:
    explicit SetupScreen(QWidget* parent = nullptr);

  signals:
    void setup_complete();

  private slots:
    void on_begin_setup();
    void on_progress(const finterm::python::SetupProgress& progress);
    void on_setup_done(bool success, const QString& error);
    void on_skip_clicked();  // user-initiated skip
    void on_setup_timeout(); // still running after kSlowAfterMinutes
    void on_net_speed(qint64 down_bps, qint64 up_bps);
    void on_elapsed_tick();

  private:
    void build_ui();
    QWidget* build_step_row(const QString& key, const QString& label, const QString& sublabel);
    void prefill_completed_steps();
    void keep_update_choice(); ///< the update box, taken as the answer when setup hands over
    void mark_step_done(const QString& key);
    void mark_step_active(const QString& key); // highlights the currently running step
    void set_busy(const QString& key, bool busy); // a step at work with no figure to show

    QPushButton* begin_btn_ = nullptr;
    QPushButton* skip_btn_ = nullptr;
    QCheckBox* auto_update_ = nullptr; ///< "check for updates automatically": only while unanswered
    QElapsedTimer shown_;              ///< since that box was put up (an answer needs time to be read)
    QLabel* status_label_ = nullptr;
    QLabel* subtitle_lbl_ = nullptr;
    QLabel* summary_lbl_ = nullptr;
    /// When "taking longer than expected — skip" is offered: past the 10–20
    /// minutes the screen states (PythonSetupManager::kSetupTimeText).
    static constexpr int kSlowAfterMinutes = 30;
    QTimer* timeout_timer_ = nullptr;

    // Liveness indicator — shown while setup is running so users can see
    // network activity even during long silent package installs.
    QWidget* live_row_ = nullptr;
    QLabel* down_lbl_ = nullptr;
    QLabel* up_lbl_ = nullptr;
    QLabel* elapsed_lbl_ = nullptr;
    finterm::ui::SpeedSparkline* sparkline_ = nullptr;
    finterm::net::NetSpeedMeter* net_meter_ = nullptr;
    QTimer* elapsed_timer_ = nullptr;
    qint64 setup_started_ms_ = 0;

    // Step progress bars (keyed by step name)
    struct StepUI {
        QLabel* label = nullptr;
        QLabel* sublabel = nullptr; // plain-English description below the label
        QProgressBar* bar = nullptr;
        QLabel* status = nullptr;
    };
    QMap<QString, StepUI> steps_;
};

} // namespace finterm::screens
