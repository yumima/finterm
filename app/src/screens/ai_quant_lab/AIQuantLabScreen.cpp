// src/screens/ai_quant_lab/AIQuantLabScreen.cpp
#include "screens/ai_quant_lab/AIQuantLabScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/ai_quant_lab/QuantModulePanel.h"
#include "screens/quantlib/QuantLibScreen.h"
#include "ui/widgets/PageBar.h"

#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace finterm::screens {

using namespace finterm::services::quant;

namespace {
const QString kPricing = QStringLiteral("PRICING");
} // namespace

AIQuantLabScreen::AIQuantLabScreen(QWidget* parent) : QWidget(parent), modules_(all_quant_modules()) {
    build_ui();
    LOG_DEBUG("AIQuantLab", "Screen constructed");
}

void AIQuantLabScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    stage_bar_ = new ui::PageBar(ui::PageBar::Style::Header, tr("QUANT LAB"), this);
    bool on_path = false;
    for (const QuantStage& s : quant_stages()) {
        if (on_path && !s.step)
            stage_bar_->add_rule();
        stage_bar_->add_page(s.id, s.id, s.description, on_path && s.step);
        on_path = s.step;
    }
    connect(stage_bar_, &ui::PageBar::page_selected, this, &AIQuantLabScreen::show_stage);
    root->addWidget(stage_bar_);

    module_bar_ = new ui::PageBar(ui::PageBar::Style::Tabs, QString(), this);
    module_bar_->setAccessibleName(tr("Quant module list"));
    connect(module_bar_, &ui::PageBar::page_selected, this, &AIQuantLabScreen::show_module);
    root->addWidget(module_bar_);

    stack_ = new QStackedWidget(this);
    root->addWidget(stack_, 1);
}

void AIQuantLabScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stage_.isEmpty()) // nothing restored, no page asked for
        show_stage(quant_stages().first().id);
}

// ── Pages ─────────────────────────────────────────────────────────────────────

void AIQuantLabScreen::show_stage(const QString& stage) {
    if (stage == kPricing) {
        show_pricing();
        return;
    }
    QString id = last_module_.value(stage);
    if (id.isEmpty())
        for (const QuantModule& m : modules_)
            if (id.isEmpty() && m.category == stage)
                id = m.id;
    show_module(id);
}

void AIQuantLabScreen::show_module(const QString& id) {
    const auto it = std::find_if(modules_.cbegin(), modules_.cend(), [&id](const QuantModule& m) { return m.id == id; });
    if (it == modules_.cend())
        return;
    enter_stage(it->category);
    last_module_[it->category] = id;
    module_bar_->set_current(id);
    stack_->setCurrentWidget(panel(*it));
    ScreenStateManager::instance().notify_changed(this);
}

void AIQuantLabScreen::show_pricing() {
    if (!pricing_) {
        pricing_ = new QuantLibScreen(stack_);
        ScreenStateManager::instance().restore(pricing_);
        stack_->addWidget(pricing_);
    }
    enter_stage(kPricing);
    stack_->setCurrentWidget(pricing_);
    ScreenStateManager::instance().notify_changed(this);
}

void AIQuantLabScreen::enter_stage(const QString& stage) {
    if (stage_ == stage)
        return;
    stage_ = stage;
    stage_bar_->set_current(stage);
    module_bar_->clear();
    for (const QuantModule& m : modules_)
        if (m.category == stage)
            module_bar_->add_page(m.id, m.label, m.description);
    module_bar_->setVisible(stage != kPricing);
}

QuantModulePanel* AIQuantLabScreen::panel(const QuantModule& module) {
    QuantModulePanel*& p = panels_[module.id];
    if (!p) {
        p = new QuantModulePanel(module, stack_);
        stack_->addWidget(p);
        LOG_INFO("AIQuantLab", QString("Panel constructed: %1").arg(module.id));
    }
    return p;
}

// ── IStatefulScreen ───────────────────────────────────────────────────────────

QList<IStatefulScreen*> AIQuantLabScreen::hosted_screens() const {
    return pricing_ ? QList<IStatefulScreen*>{pricing_} : QList<IStatefulScreen*>{};
}

QVariantMap AIQuantLabScreen::save_state() const {
    QVariantMap open;
    for (auto it = last_module_.cbegin(); it != last_module_.cend(); ++it)
        open.insert(it.key(), it.value());
    return {{"stage", stage_}, {"modules", open}};
}

void AIQuantLabScreen::restore_state(const QVariantMap& state) {
    const QVariantMap open = state.value("modules").toMap();
    for (const QuantModule& m : modules_) // only what still exists, in the stage it is in now
        if (open.value(m.category).toString() == m.id)
            last_module_[m.category] = m.id;
    show_stage(state.value("stage").toString());
}

} // namespace finterm::screens
