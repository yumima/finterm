// src/screens/algo_trading/ScannerPanel.h
#pragma once
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QJsonObject>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;
class QTextEdit;

namespace finterm::screens {

class RuleListEditor;

/// SCANNER: which symbols meet a set of rules on their latest bar (scripts/algo_trading/scanner_engine.py:
/// the rule engine and the bars a backtest uses).
class ScannerPanel : public QWidget {
    Q_OBJECT
  public:
    explicit ScannerPanel(QWidget* parent = nullptr);

  private:
    void build_ui();
    void on_scan();
    void on_result(const QJsonObject& data);
    void set_status(const QString& text, const QString& tone);

    QComboBox* preset_combo_ = nullptr;
    RuleListEditor* rules_ = nullptr;
    QTextEdit* symbols_edit_ = nullptr;
    QComboBox* timeframe_combo_ = nullptr;
    QPushButton* scan_btn_ = nullptr;
    QLabel* status_ = nullptr;
    QTableWidget* results_ = nullptr;
    bool scanning_ = false;
    QJsonArray scanned_; ///< the conditions of the scan in flight (labels for its readings)
};

} // namespace finterm::screens
