// src/screens/economics/EconomicsScreen.cpp
// Economics Data Explorer — panel-based shell.
// Switches between 32 per-source EconPanelBase subclasses.
// Panels are lazy-constructed the first time their badge is clicked.
#include "screens/economics/EconomicsScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/economics/panels/AdbPanel.h"
#include "screens/economics/panels/AkShareChinaPanel.h"
#include "screens/economics/panels/BcbPanel.h"
#include "screens/economics/panels/BeaPanel.h"
#include "screens/economics/panels/BisPanel.h"
#include "screens/economics/panels/BlsPanel.h"
#include "screens/economics/panels/CensusPanel.h"
#include "screens/economics/panels/CftcPanel.h"
#include "screens/economics/panels/EcbPanel.h"
#include "screens/economics/panels/EconDbPanel.h"
#include "screens/economics/panels/EconPanelBase.h"
#include "screens/economics/panels/EconomicCalendarPanel.h"
#include "screens/economics/panels/EiaPanel.h"
#include "screens/economics/panels/EurostatPanel.h"
#include "screens/economics/panels/FederalReservePanel.h"
#include "screens/economics/panels/FiscalDataPanel.h"
#include "screens/economics/panels/FredAnalyticsPanel.h"
#include "screens/economics/panels/FredPanel.h"
#include "screens/economics/panels/GlobalCentralBanksPanel.h"
#include "screens/economics/panels/IlostatPanel.h"
#include "screens/economics/panels/ImfPanel.h"
#include "screens/economics/panels/OecdPanel.h"
#include "screens/economics/panels/OnsPanel.h"
#include "screens/economics/panels/OwIdPanel.h"
#include "screens/economics/panels/StatCanPanel.h"
#include "screens/economics/panels/TradingEconomicsPanel.h"
#include "screens/economics/panels/UnComtradePanel.h"
#include "screens/economics/panels/UnescoPanel.h"
#include "screens/economics/panels/WorldBankHealthPanel.h"
#include "screens/economics/panels/WorldBankPanel.h"
#include "screens/economics/panels/WtoPanel.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace finterm::screens {

// ── Source registry ───────────────────────────────────────────────────────────
// { id, display label }
static const struct {
    const char* id;
    const char* label;
} kSources[] = {
    {"worldbank", "World Bank"},
    {"imf", "IMF"},
    {"fred", "FRED"},
    {"fred_analytics", "FRED Analytics"},
    {"oecd", "OECD"},
    {"ecb", "ECB"},
    {"eurostat", "Eurostat"},
    {"bls", "BLS"},
    {"census", "US Census"},
    {"econdb", "EconDB"},
    {"trading_economics", "Trading Econ"},
    {"econ_calendar", "Econ Calendar"},
    {"bcb", "BCB Brazil"},
    {"akshare_cn", "AkShare China"},
    {"ons", "ONS UK"},
    {"global_cb", "Central Banks"},
    {"federal_reserve", "Federal Reserve"},
    {"fiscal_data", "Fiscal Data"},
    {"owid", "Our World In Data"},
    {"statcan", "StatCan"},
    {"ilostat", "ILO"},
    {"un_comtrade", "UN Comtrade"},
    {"wb_health", "WB Health"},
    {"bis", "BIS"},
    {"adb", "ADB"},
    {"cftc", "CFTC"},
    {"eia", "EIA"},
    {"wto", "WTO"},
    {"unesco", "UNESCO"},
    {"bea", "BEA"},
};

// ── Panel factory ─────────────────────────────────────────────────────────────
static EconPanelBase* make_panel(const QString& id, QWidget* parent) {
    if (id == "worldbank")
        return new WorldBankPanel(parent);
    if (id == "imf")
        return new ImfPanel(parent);
    if (id == "fred")
        return new FredPanel(parent);
    if (id == "fred_analytics")
        return new FredAnalyticsPanel(parent);
    if (id == "oecd")
        return new OecdPanel(parent);
    if (id == "ecb")
        return new EcbPanel(parent);
    if (id == "eurostat")
        return new EurostatPanel(parent);
    if (id == "bls")
        return new BlsPanel(parent);
    if (id == "census")
        return new CensusPanel(parent);
    if (id == "econdb")
        return new EconDbPanel(parent);
    if (id == "trading_economics")
        return new TradingEconomicsPanel(parent);
    if (id == "econ_calendar")
        return new EconomicCalendarPanel(parent);
    if (id == "bcb")
        return new BcbPanel(parent);
    if (id == "akshare_cn")
        return new AkShareChinaPanel(parent);
    if (id == "ons")
        return new OnsPanel(parent);
    if (id == "global_cb")
        return new GlobalCentralBanksPanel(parent);
    if (id == "federal_reserve")
        return new FederalReservePanel(parent);
    if (id == "fiscal_data")
        return new FiscalDataPanel(parent);
    if (id == "owid")
        return new OwIdPanel(parent);
    if (id == "statcan")
        return new StatCanPanel(parent);
    if (id == "ilostat")
        return new IlostatPanel(parent);
    if (id == "un_comtrade")
        return new UnComtradePanel(parent);
    if (id == "wb_health")
        return new WorldBankHealthPanel(parent);
    if (id == "bis")
        return new BisPanel(parent);
    if (id == "adb")
        return new AdbPanel(parent);
    if (id == "cftc")
        return new CftcPanel(parent);
    if (id == "eia")
        return new EiaPanel(parent);
    if (id == "wto")
        return new WtoPanel(parent);
    if (id == "unesco")
        return new UnescoPanel(parent);
    if (id == "bea")
        return new BeaPanel(parent);
    return nullptr;
}

// ── Constructor ───────────────────────────────────────────────────────────────

EconomicsScreen::EconomicsScreen(QWidget* parent) : QWidget(parent) {
    setObjectName("econScreen");
    build_ui();

    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this, &EconomicsScreen::refresh_theme);

    // Activate first source
    if (!sources_.isEmpty())
        switch_to(sources_.first().id);
}

void EconomicsScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Header ────────────────────────────────────────────────────────────────
    header_ = new QWidget(this);
    header_->setFixedHeight(40);
    auto* hl = new QHBoxLayout(header_);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(8);

    title_ = new QLabel("ECONOMICS DATA EXPLORER");
    subtitle_ = new QLabel("32 global data sources · 1000+ indicators");

    hl->addWidget(title_);
    hl->addWidget(subtitle_);
    hl->addStretch();
    root->addWidget(header_);

    // ── Badge bar (scrollable) ────────────────────────────────────────────────
    scroll_ = new QScrollArea;
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setFixedHeight(34);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);

    badge_bar_ = new QWidget(this);
    auto* bhl = new QHBoxLayout(badge_bar_);
    bhl->setContentsMargins(6, 3, 6, 3);
    bhl->setSpacing(4);

    for (const auto& src : kSources) {
        SourceEntry entry;
        entry.id = src.id;
        entry.label = src.label;

        auto* btn = new QPushButton(src.label);
        btn->setCheckable(true);
        btn->setFixedHeight(26);

        const QString sid = src.id;
        connect(btn, &QPushButton::clicked, this, [this, sid]() { switch_to(sid); });

        entry.badge = btn;
        bhl->addWidget(btn);
        sources_.append(entry);
    }
    bhl->addStretch();

    scroll_->setWidget(badge_bar_);
    root->addWidget(scroll_);

    // ── Panel stack ───────────────────────────────────────────────────────────
    stack_ = new QStackedWidget;
    root->addWidget(stack_, 1);

    // Apply initial theme
    refresh_theme();
}

// ── Theme refresh ─────────────────────────────────────────────────────────────

void EconomicsScreen::refresh_theme() {
    using namespace ui::colors;

    header_->setStyleSheet(QString("background:%1; border-bottom:1px solid %2;").arg(BG_BASE(), BORDER_DIM()));

    title_->setStyleSheet(QString("color:%1; font-size:12px; font-weight:700;"
                                  "letter-spacing:1.5px; background:transparent;")
                              .arg(TEXT_PRIMARY()));

    subtitle_->setStyleSheet(QString("color:%1; font-size:12px; background:transparent;").arg(TEXT_TERTIARY()));

    scroll_->setStyleSheet(QString("background:%1; border-bottom:1px solid %2;").arg(BG_BASE(), BORDER_DIM()));

    badge_bar_->setStyleSheet(QString("background:%1;").arg(BG_BASE()));

    // Re-style all badge buttons
    for (const auto& entry : sources_) {
        if (!entry.badge)
            continue;
        const QColor c(AMBER());
        QString rgba = QString("%1,%2,%3").arg(c.red()).arg(c.green()).arg(c.blue());
        static_cast<QPushButton*>(entry.badge)
            ->setStyleSheet(QString("QPushButton { background:%5; border:1px solid %6; border-radius:3px; color:%1; "
                                    "  font-size:12px; font-weight:700; padding:0 10px; letter-spacing:0.3px; }"
                                    "QPushButton:hover { background:%3; border-color:%4; color:%2; }"
                                    "QPushButton:checked { background:%7; color:%8; border-color:%8; "
                                    "   }")
                                .arg(TEXT_ACTION(), TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
                                .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION())
                                .arg(finterm::ui::colors::ACCENT_BG()).arg(finterm::ui::colors::AMBER()));
    }

    stack_->setStyleSheet(QString("background:%1;").arg(BG_BASE()));
}

// ── Panel switching ───────────────────────────────────────────────────────────

EconPanelBase* EconomicsScreen::get_or_create_panel(SourceEntry& entry) {
    if (entry.panel)
        return entry.panel;

    EconPanelBase* panel = make_panel(entry.id, nullptr);
    if (!panel) {
        LOG_ERROR("EconomicsScreen", "No panel factory for source: " + entry.id);
        return nullptr;
    }

    entry.panel = panel;
    stack_->addWidget(panel);
    LOG_INFO("EconomicsScreen", "Created panel for: " + entry.id);
    return panel;
}

void EconomicsScreen::switch_to(const QString& source_id) {
    if (active_id_ == source_id)
        return;
    active_id_ = source_id;
    ScreenStateManager::instance().notify_changed(this);

    for (auto& entry : sources_) {
        if (entry.badge)
            static_cast<QPushButton*>(entry.badge)->setChecked(entry.id == source_id);

        if (entry.id == source_id) {
            EconPanelBase* panel = get_or_create_panel(entry);
            if (panel) {
                stack_->setCurrentWidget(panel);
                panel->activate();
            }
        }
    }
}

// ── IStatefulScreen ───────────────────────────────────────────────────────────

QVariantMap EconomicsScreen::save_state() const {
    return {{"source_id", active_id_}};
}

void EconomicsScreen::restore_state(const QVariantMap& state) {
    const QString id = state.value("source_id").toString();
    // A layout can name a source that has since been removed (the old
    // "Proprietary Macro" tab); switching to it would deselect
    // every badge and show no panel. Keep the default source instead.
    const bool known = std::any_of(sources_.cbegin(), sources_.cend(), [&](const auto& e) { return e.id == id; });
    if (known)
        switch_to(id);
}

} // namespace finterm::screens
