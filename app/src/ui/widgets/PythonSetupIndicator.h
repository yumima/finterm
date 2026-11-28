#pragma once
#include <QWidget>

class QLabel;

namespace finterm::ui {

/// The status bar's Python setup slot: "INSTALLING PYTHON PACKAGES…" while
/// PythonSetupManager::run_setup() runs, nothing otherwise. Mostly the
/// background package sync after an update (main.cpp), which showed nothing
/// at all: the app looked ready, and what the new packages provide (the TV's
/// yt-dlp, 4.2.3) said "missing" for minutes. The tooltip has the current
/// step.
class PythonSetupIndicator : public QWidget {
    Q_OBJECT
  public:
    explicit PythonSetupIndicator(QWidget* parent = nullptr);

  private:
    void refresh_theme();

    QLabel* label_ = nullptr;
};

} // namespace finterm::ui
