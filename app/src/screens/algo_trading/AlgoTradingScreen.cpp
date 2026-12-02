// src/screens/algo_trading/AlgoTradingScreen.cpp
#include "screens/algo_trading/AlgoTradingScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/algo_trading/ScannerPanel.h"
#include "screens/algo_trading/StrategyBuilderPanel.h"
#include "screens/algo_trading/StrategyListPanel.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "ui/theme/Theme.h"

#include <QHBoxLayout>
#include <QVBoxLayout>

namespace finterm::screens {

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

    content_stack_->addWidget(builder_);
    content_stack_->addWidget(strategies_);
    content_stack_->addWidget(scanner_);
    root->addWidget(content_stack_, 1);

    root->addWidget(build_status_bar());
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
    auto* title = new QLabel("ALGO TRADING", bar);
    title->setStyleSheet(QString("color:%1; font-size:12px; font-weight:700;"
                                 "letter-spacing:1.5px; background:transparent;")
                             .arg(ui::colors::TEXT_PRIMARY()));
    hl->addWidget(title);

    auto* subtitle = new QLabel("strategy builder · backtesting · scanner", bar);
    subtitle->setStyleSheet(
        QString("color:%1; font-size:12px; background:transparent;").arg(ui::colors::TEXT_SECONDARY()));
    hl->addWidget(subtitle);

    auto* div = new QWidget(bar);
    div->setFixedSize(1, 20);
    div->setStyleSheet(QString("background:%1;").arg(ui::colors::BORDER_DIM()));
    hl->addWidget(div);

    // Tab buttons
    QStringList tabs = {"BUILDER", "MY STRATEGIES", "SCANNER"};
    QStringList colors = {"#FF6B35", "#00E5FF", "#FFC400"};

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

QWidget* AlgoTradingScreen::build_status_bar() {
    auto* bar = new QWidget(this);
    bar->setFixedHeight(24);
    bar->setStyleSheet(
        QString("background:%1; border-top:1px solid %2;").arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(16);
    auto s = QString("color:%1; font-size:12px; font-family:%2;")
                 .arg(ui::colors::TEXT_SECONDARY())
                 .arg(ui::fonts::DATA_FAMILY);
    auto* l1 = new QLabel("ENGINE:", bar);
    l1->setStyleSheet(s);
    auto* v1 = new QLabel("ALGO v1.0", bar);
    v1->setStyleSheet(QString("color:%1; font-size:12px; font-weight:700; font-family:%2;")
                          .arg(ui::colors::TEXT_PRIMARY())
                          .arg(ui::fonts::DATA_FAMILY));
    hl->addWidget(l1);
    hl->addWidget(v1);
    hl->addStretch();
    status_label_ = new QLabel("IDLE", bar);
    status_label_->setStyleSheet(QString("color:%1; font-size:12px; font-weight:700; font-family:%2;")
                                     .arg(ui::colors::POSITIVE())
                                     .arg(ui::fonts::DATA_FAMILY));
    hl->addWidget(status_label_);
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
    QStringList colors = {"#FF6B35", "#00E5FF", "#FFC400"};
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
    return {{"tab_index", active_tab_}};
}

void AlgoTradingScreen::restore_state(const QVariantMap& state) {
    const int idx = state.value("tab_index", 0).toInt();
    if (idx >= 0 && idx < tab_buttons_.size())
        on_tab_changed(idx);
}

} // namespace finterm::screens
