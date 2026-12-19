#pragma once
// QuantLibScreen.h — QUANTLIB: option, bond, swap, curve, volatility and calendar calculations on
// the QuantLib library, run on this computer (scripts/ql_local). The tree, each calculation's
// description and its input form all come from the engine's catalogue, so the screen lists only
// what the engine computes.

#include "screens/IStatefulScreen.h"

#include <QHash>
#include <QJsonObject>
#include <QWidget>

class QFormLayout;
class QLabel;
class QPushButton;
class QTreeWidget;
class QVBoxLayout;

namespace finterm::screens {

class QuantLibScreen : public QWidget, public IStatefulScreen {
    Q_OBJECT
  public:
    explicit QuantLibScreen(QWidget* parent = nullptr);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "quantlib"; }
    int state_version() const override { return 2; }

  protected:
    void showEvent(QShowEvent* e) override;

  private:
    void build_ui();
    void load_catalog();
    void build_tree();
    void select_endpoint(const QString& id);
    void build_form(const QJsonObject& entry);
    /// The form's values as the engine's params; a blank field is left out (the engine says it is required).
    QJsonObject form_params() const;
    void remember_inputs();
    void run();
    void reset_form();
    void clear_result();
    void show_message(const QString& text, bool error);
    void show_result(const QJsonObject& data);
    void set_running(bool running);

    QJsonObject catalog_;
    QHash<QString, QJsonObject> entries_;
    QString current_;
    /// What the user typed per calculation (kept across switching, and in the screen state).
    QHash<QString, QJsonObject> inputs_;
    QString pending_select_;
    bool catalog_loading_ = false;
    bool running_ = false;
    int run_seq_ = 0;

    QTreeWidget* tree_ = nullptr;
    QLabel* badge_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* summary_ = nullptr;
    QWidget* form_host_ = nullptr;
    QFormLayout* form_ = nullptr;
    QHash<QString, QWidget*> fields_;
    QPushButton* run_btn_ = nullptr;
    QPushButton* reset_btn_ = nullptr;
    QWidget* result_host_ = nullptr;
    QVBoxLayout* result_layout_ = nullptr;
    QLabel* status_ = nullptr;
};

} // namespace finterm::screens
