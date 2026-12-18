// src/screens/algo_trading/RuleEditor.h
#pragma once
// The rule editor of the ALGO builder and scanner: a list of conditions joined by AND / OR, each
// "indicator(params) field  operator  number | indicator(params) field  [lookback]". The JSON it
// reads and writes is the rule engine's (scripts/Analytics/backtesting/base/rules.py).

#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QVector>
#include <QWidget>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QVBoxLayout;

namespace finterm::screens {

/// One side of a condition: an indicator, its parameters and its field.
class RuleSeriesEditor : public QWidget {
    Q_OBJECT
  public:
    explicit RuleSeriesEditor(QWidget* parent = nullptr);
    void set_series(const QString& indicator, const QJsonObject& params, const QString& field);
    QString indicator() const;
    QJsonObject params() const;
    QString field() const;

  signals:
    void changed();

  private:
    void rebuild_params(const QJsonObject& values);

    QComboBox* indicator_ = nullptr;
    QWidget* params_box_ = nullptr;
    QVector<QDoubleSpinBox*> param_spins_;
    QComboBox* field_ = nullptr;
};

/// One condition row.
class RuleRow : public QFrame {
    Q_OBJECT
  public:
    explicit RuleRow(QWidget* parent = nullptr);
    void set_condition(const QJsonObject& c);
    QJsonObject condition() const;

  signals:
    void changed();
    void remove_requested(finterm::screens::RuleRow* row);

  private:
    void update_visibility();

    QJsonObject loaded_; ///< the condition as loaded: keys this row does not edit (value2, …) survive a save
    RuleSeriesEditor* lhs_ = nullptr;
    QComboBox* op_ = nullptr;
    QComboBox* mode_ = nullptr; ///< "value" | "indicator"
    QDoubleSpinBox* value_ = nullptr;
    RuleSeriesEditor* rhs_ = nullptr;
    QSpinBox* lookback_ = nullptr;
};

/// A titled list of conditions with its AND / OR logic and an "add" button.
class RuleListEditor : public QWidget {
    Q_OBJECT
  public:
    RuleListEditor(const QString& title, const QJsonObject& new_condition, QWidget* parent = nullptr);
    void set_conditions(const QJsonArray& conditions, const QString& logic);
    QJsonArray conditions() const;
    QString logic() const; ///< "AND" | "OR"
    bool is_empty() const { return rows_.isEmpty(); }

  signals:
    void changed();

  private:
    RuleRow* add_row(const QJsonObject& c);
    void remove_row(RuleRow* row);
    void update_empty();

    QJsonObject new_condition_;
    QComboBox* logic_ = nullptr;
    QVBoxLayout* rows_layout_ = nullptr;
    QLabel* empty_ = nullptr;
    QVector<RuleRow*> rows_;
};

} // namespace finterm::screens
