// src/screens/algo_trading/AlgoTradingScreen.cpp
#include "screens/algo_trading/AlgoTradingScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/algo_trading/FactorPanel.h"
#include "screens/algo_trading/LearnPanel.h"
#include "screens/algo_trading/PaperPanel.h"
#include "screens/algo_trading/ScannerPanel.h"
#include "screens/algo_trading/StrategyBuilderPanel.h"
#include "screens/algo_trading/StrategyListPanel.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "ui/theme/Theme.h"

#include <QHBoxLayout>
#include <QJsonDocument>
#include <QVBoxLayout>

namespace finterm::screens {

namespace {
// One accent per tab, in tab order: BUILDER, MY STRATEGIES, SCANNER, FACTORS.
const QStringList kTabColors = {"#FF6B35", "#00E5FF", "#FFC400", "#7CFC9A", "#B388FF", "#FF80AB"};
} // namespace

using namespace finterm::services::algo;

AlgoTradingScreen::AlgoTradingScreen(QWidget* parent) : QWidget(parent) {
    build_ui();

    LOG_INFO("AlgoTrading", "Screen constructed");
}

void AlgoTradingScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (first_show_) {
        first_show_ = false;
        on_tab_changed(0);
    }
}

void AlgoTradingScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(build_top_bar());

    content_stack_ = new QStackedWidget(this);
    builder_ = new StrategyBuilderPanel(this);
    strategies_ = new StrategyListPanel(this);
    scanner_ = new ScannerPanel(this);
    auto* factors = new FactorPanel(this);
    auto* learn = new LearnPanel(this);
    auto* paper = new PaperPanel(this);

    content_stack_->addWidget(builder_);
    content_stack_->addWidget(strategies_);
    content_stack_->addWidget(scanner_);
    content_stack_->addWidget(factors);
    content_stack_->addWidget(learn);
    content_stack_->addWidget(paper); // last: saved tab indexes keep their meaning
    root->addWidget(content_stack_, 1);
    connect(builder_, &StrategyBuilderPanel::changed, this,
            [this]() { ScreenStateManager::instance().notify_changed(this); });
    connect(learn, &LearnPanel::open_in_builder, this, [this](const AlgoStrategy& s) {
        builder_->load_strategy(s);
        on_tab_changed(0);
    });
    connect(learn, &LearnPanel::open_paper, this, [this]() { on_tab_changed(5); });
    connect(strategies_, &StrategyListPanel::open_paper, this, [this]() { on_tab_changed(5); });
    connect(strategies_, &StrategyListPanel::open_requested, this, [this](const AlgoStrategy& s) {
        builder_->load_strategy(s);
        on_tab_changed(0);
    });
    setStyleSheet(QString("background:%1;").arg(ui::colors::BG_BASE()));
}

QWidget* AlgoTradingScreen::build_top_bar() {
    auto* bar = new QWidget(this);
    bar->setFixedHeight(40);
    bar->setStyleSheet(
        QString("background:%1; border-bottom:1px solid %2;").arg(ui::colors::BG_BASE(), ui::colors::BORDER_DIM()));

    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(8);

    // Title + subtitle matching Economics header style
    auto* title = new QLabel(tr("ALGO"), bar);
    title->setStyleSheet(QString("color:%1; font-size:12px; font-weight:700;"
                                 "letter-spacing:1.5px; background:transparent;")
                             .arg(ui::colors::TEXT_PRIMARY()));
    hl->addWidget(title);

    auto* subtitle = new QLabel(tr("rules · scanner · factors · learn · paper · tested in BACKTEST"), bar);
    subtitle->setStyleSheet(
        QString("color:%1; font-size:12px; background:transparent;").arg(ui::colors::TEXT_SECONDARY()));
    hl->addWidget(subtitle);

    auto* div = new QWidget(bar);
    div->setFixedSize(1, 20);
    div->setStyleSheet(QString("background:%1;").arg(ui::colors::BORDER_DIM()));
    hl->addWidget(div);

    // Tab buttons
    const QStringList tabs = {tr("BUILDER"), tr("MY STRATEGIES"), tr("SCANNER"), tr("FACTORS"), tr("LEARN"),
                               tr("PAPER")};
    const QStringList colors = kTabColors;

    for (int i = 0; i < tabs.size(); ++i) {
        auto* btn = new QPushButton(tabs[i], bar);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setStyleSheet(QString("QPushButton { color:%1; font-size:12px; font-family:%2;"
                                   "padding:4px 12px; border:none;"
                                   "background:transparent; font-weight:400; }"
                                   "QPushButton:hover { color:%3; }")
                               .arg(ui::colors::TEXT_SECONDARY())
                               .arg(ui::fonts::DATA_FAMILY())
                               .arg(colors[i]));
        connect(btn, &QPushButton::clicked, this, [this, i]() { on_tab_changed(i); });
        hl->addWidget(btn);
        tab_buttons_.append(btn);
    }

    hl->addStretch(1);

    return bar;
}

void AlgoTradingScreen::on_tab_changed(int index) {
    if (index < 0 || index >= tab_buttons_.size())
        return;
    active_tab_ = index;
    content_stack_->setCurrentIndex(index);
    update_tab_buttons();
    ScreenStateManager::instance().notify_changed(this);

    // Refresh data when switching tabs
    if (index == 1)
        AlgoTradingService::instance().list_strategies();
}

void AlgoTradingScreen::update_tab_buttons() {
    const QStringList colors = kTabColors;
    for (int i = 0; i < tab_buttons_.size(); ++i) {
        bool active = (i == active_tab_);
        tab_buttons_[i]->setStyleSheet(active ? QString("QPushButton { color:%1; font-size:12px; font-family:%2;"
                                                        " padding:4px 12px; border:none; border-bottom:2px solid %1;"
                                                        " background:transparent; font-weight:700; }")
                                                    .arg(colors[i])
                                                    .arg(ui::fonts::DATA_FAMILY())
                                              : QString("QPushButton { color:%1; font-size:12px; font-family:%2;"
                                                        " padding:4px 12px; border:none;"
                                                        " background:transparent; font-weight:400; }"
                                                        "QPushButton:hover { color:%3; }")
                                                    .arg(ui::colors::TEXT_SECONDARY())
                                                    .arg(ui::fonts::DATA_FAMILY())
                                                    .arg(colors[i]));
    }
}

// ── IStatefulScreen ───────────────────────────────────────────────────────────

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
    return {{"tab_index", active_tab_},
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
    const int idx = state.value("tab_index", 0).toInt();
    if (idx >= 0 && idx < tab_buttons_.size())
        on_tab_changed(idx);
}

} // namespace finterm::screens
