// src/screens/algo_trading/AlgoTradingScreen.cpp
#include "screens/algo_trading/AlgoTradingScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "core/symbol/SymbolContext.h"
#include "screens/algo_trading/LearnPanel.h"
#include "screens/algo_trading/PaperPanel.h"
#include "screens/algo_trading/ScannerPanel.h"
#include "screens/algo_trading/StrategyBuilderPanel.h"
#include "screens/algo_trading/StrategyListPanel.h"
#include "screens/backtesting/BacktestingScreen.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/PageBar.h"

#include <QJsonDocument>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace finterm::screens {

using namespace finterm::services::algo;

AlgoTradingScreen::AlgoTradingScreen(QWidget* parent) : QWidget(parent) {
    build_ui();
    show_page(QStringLiteral("build"));
    LOG_INFO("AlgoTrading", "Screen constructed");
}

void AlgoTradingScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    bar_ = new ui::PageBar(ui::PageBar::Style::Header, tr("STRATEGY"), this);
    bar_->add_page("build", tr("BUILD"), tr("Write the rules: when to buy, when to sell, the stops"));
    bar_->add_page("backtest", tr("BACKTEST"), tr("Run a strategy on past prices, after costs"), true);
    bar_->add_page("scan", tr("SCAN"), tr("Find the symbols that meet the rules on their latest bar"), true);
    bar_->add_page("paper", tr("PAPER TRADE"), tr("Follow a strategy from today with fake money"), true);
    bar_->add_rule();
    bar_->add_page("mine", tr("MY STRATEGIES"), tr("The strategies you saved"));
    bar_->add_page("learn", tr("LEARN"), tr("Worked strategies and labs, step by step"));
    connect(bar_, &ui::PageBar::page_selected, this, &AlgoTradingScreen::show_page);
    root->addWidget(bar_);

    // Two stacks: the rule pages take their ground from the sheet below, BACKTEST styles itself.
    stack_ = new QStackedWidget(this);
    rule_pages_ = new QStackedWidget(stack_);
    rule_pages_->setStyleSheet(QString("background:%1;").arg(ui::colors::BG_BASE()));
    builder_ = new StrategyBuilderPanel(rule_pages_);
    scanner_ = new ScannerPanel(rule_pages_);
    auto* paper = new PaperPanel(rule_pages_);
    auto* mine = new StrategyListPanel(rule_pages_);
    auto* learn = new LearnPanel(rule_pages_);
    pages_ = {{"build", builder_}, {"scan", scanner_}, {"paper", paper}, {"mine", mine}, {"learn", learn}};
    for (QWidget* p : {static_cast<QWidget*>(builder_), static_cast<QWidget*>(scanner_), static_cast<QWidget*>(paper),
                       static_cast<QWidget*>(mine), static_cast<QWidget*>(learn)})
        rule_pages_->addWidget(p);
    stack_->addWidget(rule_pages_);
    root->addWidget(stack_, 1);

    // The hand-offs. BACKTEST's goes through AlgoTradingService::send_to_backtest and the router.
    const auto edit = [this](const AlgoStrategy& s) {
        builder_->load_strategy(s);
        show_page(QStringLiteral("build"));
    };
    const auto scan = [this](const AlgoStrategy& s) {
        scanner_->load_strategy(s);
        show_page(QStringLiteral("scan"));
    };
    const auto open_paper = [this]() { show_page(QStringLiteral("paper")); };
    connect(builder_, &StrategyBuilderPanel::changed, this,
            [this]() { ScreenStateManager::instance().notify_changed(this); });
    connect(builder_, &StrategyBuilderPanel::scan_requested, this, scan);
    connect(builder_, &StrategyBuilderPanel::open_paper, this, open_paper);
    connect(mine, &StrategyListPanel::open_requested, this, edit);
    connect(mine, &StrategyListPanel::scan_requested, this, scan);
    connect(mine, &StrategyListPanel::open_paper, this, open_paper);
    connect(learn, &LearnPanel::open_in_builder, this, edit);
    connect(learn, &LearnPanel::open_paper, this, open_paper);
}

void AlgoTradingScreen::show_page(const QString& id) {
    if (id == QLatin1String("backtest")) {
        if (!backtest_)
            make_backtest();
        stack_->setCurrentWidget(backtest_);
    } else if (QWidget* p = pages_.value(id)) {
        rule_pages_->setCurrentWidget(p);
        stack_->setCurrentWidget(rule_pages_);
    } else {
        return;
    }
    page_ = id;
    bar_->set_current(id);
    ScreenStateManager::instance().notify_changed(this);
    if (id == QLatin1String("mine"))
        AlgoTradingService::instance().list_strategies();
}

void AlgoTradingScreen::make_backtest() {
    backtest_ = new BacktestingScreen(stack_);
    ScreenStateManager::instance().restore(backtest_);
    stack_->addWidget(backtest_);
    backtest_->set_group(group_);
    if (group_ != SymbolGroup::None)
        on_group_symbol_changed(SymbolContext::instance().group_symbol(group_));
}

// ── IGroupLinked ──────────────────────────────────────────────────────────────

void AlgoTradingScreen::set_group(SymbolGroup g) {
    group_ = g;
    if (backtest_)
        backtest_->set_group(g);
}

void AlgoTradingScreen::on_group_symbol_changed(const SymbolRef& ref) {
    // BACKTEST publishes the first of its symbols itself: taking that back would drop the others.
    if (backtest_ && ref.is_valid() && ref.symbol != backtest_->current_symbol().symbol)
        backtest_->on_group_symbol_changed(ref);
}

SymbolRef AlgoTradingScreen::current_symbol() const {
    return backtest_ ? backtest_->current_symbol() : SymbolRef{};
}

// ── IStatefulScreen ───────────────────────────────────────────────────────────

QList<IStatefulScreen*> AlgoTradingScreen::hosted_screens() const {
    return backtest_ ? QList<IStatefulScreen*>{backtest_} : QList<IStatefulScreen*>{};
}

QVariantMap AlgoTradingScreen::save_state() const {
    // The builder's strategy as edited (saved or not), so a restart reopens it.
    const AlgoStrategy d = builder_->current();
    const QJsonObject draft{{"id", d.id},
                            {"name", d.name},
                            {"description", d.description},
                            {"timeframe", d.timeframe},
                            {"entry_conditions", d.entry_conditions},
                            {"exit_conditions", d.exit_conditions},
                            {"entry_logic", d.entry_logic},
                            {"exit_logic", d.exit_logic},
                            {"stop_loss", d.stop_loss},
                            {"take_profit", d.take_profit},
                            {"trailing_stop", d.trailing_stop}};
    return {{"page", page_},
            {"draft", QString::fromUtf8(QJsonDocument(draft).toJson(QJsonDocument::Compact))}};
}

void AlgoTradingScreen::restore_state(const QVariantMap& state) {
    const QJsonObject o = QJsonDocument::fromJson(state.value("draft").toString().toUtf8()).object();
    if (!o.isEmpty()) {
        AlgoStrategy d;
        d.id = o.value("id").toString();
        d.name = o.value("name").toString();
        d.description = o.value("description").toString();
        d.timeframe = o.value("timeframe").toString("1d");
        d.entry_conditions = o.value("entry_conditions").toArray();
        d.exit_conditions = o.value("exit_conditions").toArray();
        d.entry_logic = o.value("entry_logic").toString("AND");
        d.exit_logic = o.value("exit_logic").toString("AND");
        d.stop_loss = o.value("stop_loss").toDouble();
        d.take_profit = o.value("take_profit").toDouble();
        d.trailing_stop = o.value("trailing_stop").toDouble();
        builder_->load_strategy(d);
    }
    QString page = state.value("page").toString();
    if (page.isEmpty()) {
        // Saved when the pages were numbered tabs: BUILDER, MY STRATEGIES, SCANNER, FACTORS (now in
        // QUANT LAB), LEARN, PAPER.
        static const QStringList kOldTabs = {"build", "mine", "scan", "build", "learn", "paper"};
        page = kOldTabs.value(state.value("tab_index", 0).toInt(), QStringLiteral("build"));
    }
    show_page(page);
}

} // namespace finterm::screens
