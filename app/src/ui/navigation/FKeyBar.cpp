#include "ui/navigation/FKeyBar.h"

#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QAction>
#include <QMenu>

namespace finterm::ui {

TabBar::TabBar(QWidget* parent) : QWidget(parent) {
    setFixedHeight(32);
    auto* scroll_area = new QScrollArea(this);
    scroll_area->setWidgetResizable(true);
    scroll_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_area->setStyleSheet("QScrollArea{border:none;background:transparent;}");
    auto* container = new QWidget(scroll_area);
    tab_layout_ = new QHBoxLayout(container);
    tab_layout_->setContentsMargins(4, 0, 4, 0);
    tab_layout_->setSpacing(2);

    QVector<TabDef> tabs = {
        {"dashboard", "DASHBOARD"},
        {"markets", "MARKETS"},
        {"crypto_trading", "CRYPTO"},
        {"portfolio", "PORTFOLIO"},
        {"ownership", "INSIDER"},
        {"screener", "SCREENER"},
        {"pre_ipo", "PRIVATE MARKET"},
        // "equity_research" replaced "fingpt" (which had replaced "ai_chat"):
        // the per-stock AI — both forecast engines, headline sentiment and the
        // stock chat — now lives in Equity Research's AI tab, and the global
        // chat floats in the bubble.
        {"news", "NEWS"},
        // Publishing (the weekly brief to X & co.) — News is for reading.
        {"equity_research", "RESEARCH"},
        // "strategy" and "quant" name buttons, not screens: only their pages
        // are ever emitted through tab_changed.
        {"strategy", "STRATEGY", {{"algo_trading", "Build, scan and paper trade"}, {"backtesting", "Backtest"}}},
        {"node_editor", "NODES"},
        {"code_editor", "CODE"},
        {"quant", "QUANT LAB", {{"ai_quant_lab", "Research and models"}, {"quantlib", "QuantLib pricing"}}},
        {"knowledge", "KNOWLEDGE"},
        // SETTINGS and PROFILE deliberately absent: they merged into one screen
        // reached from the "Settings" button in the top bar, next to the user
        // name. Two tabs for "my account and my setup" was the redundancy.
    };
    for (const auto& def : tabs)
        add_tab(def);
    scroll_area->setWidget(container);
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(scroll_area);

    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });
    refresh_theme();
}

void TabBar::add_tab(const TabDef& def) {
    auto* btn = new QPushButton(def.label);
    btn->setFixedHeight(32);
    btn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setProperty("tab_id", def.id);
    const auto open = [this](const QString& id) {
        set_active(id);
        emit tab_changed(id);
    };
    if (def.pages.isEmpty()) {
        connect(btn, &QPushButton::clicked, this, [open, id = def.id]() { open(id); });
    } else {
        auto* menu = new QMenu(btn);
        QStringList page_ids;
        for (const auto& page : def.pages) {
            auto* action = menu->addAction(page.label);
            action->setData(page.id);
            connect(action, &QAction::triggered, this, [open, id = page.id]() { open(id); });
            page_ids.append(page.id);
        }
        btn->setProperty("page_ids", page_ids);
        btn->setMenu(menu);
    }
    tab_layout_->addWidget(btn);
    tab_buttons_.append(btn);
}

void TabBar::set_active(const QString& tab_id) {
    if (active_id_ == tab_id)
        return;
    active_id_ = tab_id;
    update_styles();
}

void TabBar::refresh_theme() {
    setStyleSheet(
        QString("background:%1;border-bottom:1px solid %2;").arg(colors::BG_BASE()).arg(colors::BORDER_DIM()));
    update_styles();
}

void TabBar::update_styles() {
    for (auto* btn : tab_buttons_) {
        bool active = btn->property("tab_id").toString() == active_id_ ||
                      btn->property("page_ids").toStringList().contains(active_id_);
        btn->setStyleSheet(active ? QString("QPushButton{background:%1;color:%2;border:1px solid %3;"
                                            "padding:0 8px;font-weight:600;letter-spacing:0.5px;}")
                                        .arg(colors::AMBER())
                                        .arg(colors::TEXT_PRIMARY())
                                        .arg(colors::AMBER_DIM())
                                  : QString("QPushButton{background:transparent;color:%1;border:none;"
                                            "padding:0 8px;letter-spacing:0.5px;}"
                                            "QPushButton:hover{color:%2;background:%3;}")
                                        .arg(colors::TEXT_PRIMARY())
                                        .arg(colors::AMBER())
                                        .arg(colors::BG_RAISED()));
        if (auto* menu = btn->menu())
            menu->setStyleSheet(QString("QMenu{background:%1;color:%2;border:1px solid %3;}"
                                        "QMenu::item{padding:6px 16px;}"
                                        "QMenu::item:selected{color:%4;}")
                                    .arg(colors::BG_RAISED())
                                    .arg(colors::TEXT_PRIMARY())
                                    .arg(colors::BORDER_DIM())
                                    .arg(colors::AMBER()));
    }
}

} // namespace finterm::ui
