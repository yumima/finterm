// src/screens/algo_trading/AlgoTradingScreen.h
#pragma once
#include "core/symbol/IGroupLinked.h"
#include "screens/IStatefulScreen.h"
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QHash>
#include <QWidget>

class QStackedWidget;

namespace finterm::ui {
class PageBar;
}

namespace finterm::screens {

class BacktestingScreen;
class ScannerPanel;
class StrategyBuilderPanel;

/// STRATEGY: one rule strategy from idea to paper trade, a page per step — BUILD › BACKTEST › SCAN ›
/// PAPER TRADE — with MY STRATEGIES (the saved ones) and LEARN beside them. Each step hands the strategy to
/// the next. BACKTEST is the BacktestingScreen, made when first shown; every route to "backtesting" lands on
/// it (DockScreenRouter::host_of).
class AlgoTradingScreen : public QWidget, public IStatefulScreen, public IGroupLinked {
    Q_OBJECT
    Q_INTERFACES(finterm::IGroupLinked)
  public:
    explicit AlgoTradingScreen(QWidget* parent = nullptr);

    /// "build", "backtest", "scan", "paper", "mine" or "learn"; any other id changes nothing.
    void show_page(const QString& id);
    QString page() const { return page_; }

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "algo_trading"; }
    int state_version() const override { return 1; }
    QList<IStatefulScreen*> hosted_screens() const override;

    // IGroupLinked — the symbol is BACKTEST's; a group chosen before that page exists reaches it when it is made.
    void set_group(SymbolGroup g) override;
    SymbolGroup group() const override { return group_; }
    void on_group_symbol_changed(const SymbolRef& ref) override;
    SymbolRef current_symbol() const override;

  private:
    void build_ui();
    void make_backtest();

    ui::PageBar* bar_ = nullptr;
    QStackedWidget* stack_ = nullptr;      ///< the rule pages, or BACKTEST
    QStackedWidget* rule_pages_ = nullptr; ///< every page but BACKTEST
    QHash<QString, QWidget*> pages_;       ///< page id → its widget in rule_pages_
    StrategyBuilderPanel* builder_ = nullptr;
    ScannerPanel* scanner_ = nullptr;
    BacktestingScreen* backtest_ = nullptr; ///< null until BACKTEST is first shown
    QString page_;
    SymbolGroup group_ = SymbolGroup::None;
};

} // namespace finterm::screens
