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

/// STRATEGY › SCAN: which symbols meet a set of rules on their latest bar (scripts/algo_trading/scanner_engine.py:
/// the rule engine and the bars a backtest uses).
class ScannerPanel : public QWidget {
    Q_OBJECT
  public:
    explicit ScannerPanel(QWidget* parent = nullptr);

    /// Scan for a strategy: MATCH WHEN becomes its BUY WHEN rules, on its bars.
    void load_strategy(const services::algo::AlgoStrategy& s);

  private:
    void build_ui();
    void on_scan();
    void on_result(const QJsonObject& data);
    /// True when the reply was for rules that have been replaced since.
    bool drop_reply();
    void set_status(const QString& text, const QString& tone);

    QComboBox* preset_combo_ = nullptr;
    RuleListEditor* rules_ = nullptr;
    QTextEdit* symbols_edit_ = nullptr;
    QComboBox* timeframe_combo_ = nullptr;
    QPushButton* scan_btn_ = nullptr;
    QLabel* status_ = nullptr;
    QTableWidget* results_ = nullptr;
    bool scanning_ = false;
    QString ready_text_; ///< not empty: the running scan was for other rules; its reply only brings this line
    QJsonArray scanned_; ///< the conditions of the scan in flight (labels for its readings)
};

} // namespace finterm::screens
