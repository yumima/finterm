// src/screens/algo_trading/AlgoTradingScreen.h
#pragma once
#include "screens/IStatefulScreen.h"
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QLabel>
#include <QPushButton>
#include <QShowEvent>
#include <QStackedWidget>
#include <QWidget>

namespace finterm::screens {

class StrategyBuilderPanel;
class StrategyListPanel;
class ScannerPanel;

/// ALGO: build rule strategies (BUILDER), keep them (MY STRATEGIES), scan for them (SCANNER); a strategy is
/// tested in the BACKTEST tab as strategy "rules".
class AlgoTradingScreen : public QWidget, public IStatefulScreen {
    Q_OBJECT
  public:
    explicit AlgoTradingScreen(QWidget* parent = nullptr);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "algo_trading"; }
    int state_version() const override { return 1; }

  protected:
    void showEvent(QShowEvent* event) override;

  private slots:
    void on_tab_changed(int index);

  private:
    void build_ui();
    QWidget* build_top_bar();
    void update_tab_buttons();

    QStackedWidget* content_stack_ = nullptr;
    StrategyBuilderPanel* builder_ = nullptr;
    StrategyListPanel* strategies_ = nullptr;
    ScannerPanel* scanner_ = nullptr;

    QVector<QPushButton*> tab_buttons_;
    int active_tab_ = 0;
    bool first_show_ = true;
};

} // namespace finterm::screens
