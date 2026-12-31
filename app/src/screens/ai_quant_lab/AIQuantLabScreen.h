// src/screens/ai_quant_lab/AIQuantLabScreen.h
#pragma once
#include "screens/IStatefulScreen.h"
#include "services/ai_quant_lab/AIQuantLabTypes.h"

#include <QHash>
#include <QWidget>

class QStackedWidget;

namespace finterm::ui {
class PageBar;
}

namespace finterm::screens {

class QuantLibScreen;
class QuantModulePanel;

/// QUANT LAB: the path from data to signals, a page per stage — DATA › FACTORS › MODELS › PORTFOLIO ›
/// SIGNALS — with STATISTICS and PRICING beside it (quant_stages()). The second row lists the stage's
/// modules; PRICING is the QuantLibScreen, and every route to "quantlib" lands on it
/// (DockScreenRouter::host_of). A module's panel, and PRICING, are made when first shown.
class AIQuantLabScreen : public QWidget, public IStatefulScreen {
    Q_OBJECT
  public:
    explicit AIQuantLabScreen(QWidget* parent = nullptr);

    /// The stage with the module last open in it; an unknown id changes nothing.
    void show_stage(const QString& stage);
    /// The module, in its stage; an unknown id changes nothing.
    void show_module(const QString& id);
    void show_pricing();

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "ai_quant_lab"; }
    int state_version() const override { return 2; }
    QList<IStatefulScreen*> hosted_screens() const override;

  protected:
    void showEvent(QShowEvent* event) override;

  private:
    void build_ui();
    void enter_stage(const QString& stage);
    QuantModulePanel* panel(const services::quant::QuantModule& module);

    QVector<services::quant::QuantModule> modules_;
    QString stage_;                       ///< empty until the first show or a restore
    QHash<QString, QString> last_module_; ///< stage → the module open in it

    ui::PageBar* stage_bar_ = nullptr;
    ui::PageBar* module_bar_ = nullptr; ///< hidden in PRICING
    QStackedWidget* stack_ = nullptr;
    QHash<QString, QuantModulePanel*> panels_; ///< module id → its panel, once made
    QuantLibScreen* pricing_ = nullptr;
};

} // namespace finterm::screens
