// src/screens/algo_trading/RuleEditor.cpp
#include "screens/algo_trading/RuleEditor.h"

#include "screens/algo_trading/AlgoStyle.h"
#include "services/algo_trading/AlgoTradingTypes.h"
#include "ui/widgets/FlowLayout.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

namespace finterm::screens {

using namespace finterm::services::algo;

namespace {

/// A number box that shows 30 as "30" and 0.05 as "0.05" (no padded decimals).
class NumberSpin : public QDoubleSpinBox {
  public:
    using QDoubleSpinBox::QDoubleSpinBox;

  protected:
    QString textFromValue(double v) const override {
        QString t = locale().toString(v, 'f', decimals());
        const QChar dp = locale().decimalPoint().at(0);
        if (t.contains(dp)) {
            while (t.endsWith(QLatin1Char('0')))
                t.chop(1);
            if (t.endsWith(dp))
                t.chop(1);
        }
        return t;
    }
};

/// Whole-number parameters (periods) vs multipliers.
bool param_is_whole(const IndicatorParam& p) {
    return p.default_value == std::floor(p.default_value) && p.name != QLatin1String("multiplier") &&
           p.name != QLatin1String("std_dev");
}

const QString kCategoryOrder[] = {QStringLiteral("stock"), QStringLiteral("ma"), QStringLiteral("momentum"),
                                  QStringLiteral("trend"), QStringLiteral("volatility"), QStringLiteral("volume")};

} // namespace

// ── RuleSeriesEditor ─────────────────────────────────────────────────────────

RuleSeriesEditor::RuleSeriesEditor(QWidget* parent) : QWidget(parent) {
    auto* h = new QHBoxLayout(this);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(4);
    indicator_ = new QComboBox(this);
    const auto defs = algo_indicators();
    for (const QString& cat : kCategoryOrder)
        for (const IndicatorDef& d : defs)
            if (d.category == cat)
                indicator_->addItem(d.label, d.id);
    indicator_->setToolTip(tr("Indicator"));
    params_box_ = new QWidget(this);
    auto* ph = new QHBoxLayout(params_box_);
    ph->setContentsMargins(0, 0, 0, 0);
    ph->setSpacing(4);
    field_ = new QComboBox(this);
    field_->setToolTip(tr("Which line of the indicator"));
    h->addWidget(indicator_);
    h->addWidget(params_box_);
    h->addWidget(field_);
    connect(indicator_, &QComboBox::currentIndexChanged, this, [this]() {
        rebuild_params({});
        emit changed();
    });
    connect(field_, &QComboBox::currentIndexChanged, this, &RuleSeriesEditor::changed);
    rebuild_params({});
}

void RuleSeriesEditor::rebuild_params(const QJsonObject& values) {
    qDeleteAll(param_spins_);
    param_spins_.clear();
    const IndicatorDef* def = algo_indicator(indicator());
    if (!def)
        return;
    for (const IndicatorParam& p : def->params) {
        auto* sp = new NumberSpin(params_box_);
        const bool whole = param_is_whole(p);
        sp->setDecimals(whole ? 0 : 2);
        sp->setRange(whole ? 1 : 0.1, whole ? 1000 : 20);
        sp->setSingleStep(whole ? 1 : 0.1);
        sp->setValue(values.value(p.name).toDouble(p.default_value));
        sp->setPrefix(p.name + QLatin1Char(' '));
        sp->setToolTip(tr("%1 (default %2)").arg(p.name).arg(p.default_value));
        sp->setProperty("param", p.name);
        params_box_->layout()->addWidget(sp);
        connect(sp, &QDoubleSpinBox::valueChanged, this, &RuleSeriesEditor::changed);
        param_spins_.append(sp);
    }
    params_box_->setVisible(!param_spins_.isEmpty());
    const QString keep = field_->currentData().toString();
    {
        const QSignalBlocker block(field_);
        field_->clear();
        for (const QString& f : def->fields)
            field_->addItem(f, f);
        const int i = field_->findData(keep);
        field_->setCurrentIndex(i >= 0 ? i : 0);
    }
    field_->setVisible(def->fields.size() > 1);
}

void RuleSeriesEditor::set_series(const QString& indicator, const QJsonObject& params, const QString& field) {
    {
        const QSignalBlocker block(indicator_);
        int i = indicator_->findData(indicator);
        if (i < 0 && !indicator.isEmpty()) {
            indicator_->addItem(indicator, indicator); // unknown here: kept so a save does not change it
            i = indicator_->count() - 1;
        }
        indicator_->setCurrentIndex(std::max(0, i));
    }
    rebuild_params(params);
    const QSignalBlocker block(field_);
    const int f = field_->findData(field.isEmpty() ? QStringLiteral("value") : field);
    if (f >= 0)
        field_->setCurrentIndex(f);
}

QString RuleSeriesEditor::indicator() const {
    return indicator_->currentData().toString();
}

QJsonObject RuleSeriesEditor::params() const {
    QJsonObject out;
    for (const QDoubleSpinBox* sp : param_spins_)
        out.insert(sp->property("param").toString(),
                   sp->decimals() == 0 ? QJsonValue(static_cast<int>(std::lround(sp->value()))) : QJsonValue(sp->value()));
    return out;
}

QString RuleSeriesEditor::field() const {
    const QString f = field_->currentData().toString();
    return f.isEmpty() ? QStringLiteral("value") : f;
}

// ── RuleRow ──────────────────────────────────────────────────────────────────

RuleRow::RuleRow(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("algoRuleRow"));
    setStyleSheet(QStringLiteral("QFrame#algoRuleRow { background: %1; border: 1px solid %2; }")
                      .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
    auto* flow = new ui::FlowLayout(this, 6, 4);
    flow->setContentsMargins(6, 4, 6, 4);
    lhs_ = new RuleSeriesEditor(this);
    op_ = new QComboBox(this);
    for (const OperatorDef& d : algo_operators())
        op_->addItem(d.label, d.id);
    op_->setToolTip(tr("Crosses: the bar before was on the other side. Within / for: over the last N bars."));
    mode_ = new QComboBox(this);
    mode_->addItem(tr("number"), QStringLiteral("value"));
    mode_->addItem(tr("indicator"), QStringLiteral("indicator"));
    mode_->setToolTip(tr("Compare with a number or with another indicator"));
    value_ = new NumberSpin(this);
    value_->setRange(-1e9, 1e9);
    value_->setDecimals(4);
    value_->setMinimumWidth(80);
    rhs_ = new RuleSeriesEditor(this);
    lookback_ = new QSpinBox(this);
    lookback_->setRange(2, 500);
    lookback_->setValue(5);
    lookback_->setSuffix(tr(" bars"));
    auto* remove = new QPushButton(QStringLiteral("✕"), this);
    remove->setStyleSheet(algo_style::ghost_button());
    remove->setToolTip(tr("Remove this condition"));
    remove->setCursor(Qt::PointingHandCursor);
    for (QWidget* w : std::initializer_list<QWidget*>{lhs_, op_, mode_, value_, rhs_, lookback_, remove})
        flow->addWidget(w);
    connect(remove, &QPushButton::clicked, this, [this]() { emit remove_requested(this); });
    connect(lhs_, &RuleSeriesEditor::changed, this, &RuleRow::changed);
    connect(rhs_, &RuleSeriesEditor::changed, this, &RuleRow::changed);
    connect(op_, &QComboBox::currentIndexChanged, this, [this]() {
        update_visibility();
        emit changed();
    });
    connect(mode_, &QComboBox::currentIndexChanged, this, [this]() {
        update_visibility();
        emit changed();
    });
    connect(value_, &QDoubleSpinBox::valueChanged, this, &RuleRow::changed);
    connect(lookback_, &QSpinBox::valueChanged, this, &RuleRow::changed);
    update_visibility();
}

void RuleRow::update_visibility() {
    const QString op = op_->currentData().toString();
    bool target = true;
    bool lookback = false;
    for (const OperatorDef& d : algo_operators())
        if (d.id == op) {
            target = d.needs_target;
            lookback = d.needs_lookback;
        }
    if (op == QLatin1String("between"))
        target = false; // a loaded between (value .. value2) is kept as it was: not editable here
    const bool ind = mode_->currentData().toString() == QLatin1String("indicator");
    mode_->setVisible(target);
    value_->setVisible(target && !ind);
    rhs_->setVisible(target && ind);
    lookback_->setVisible(lookback);
}

void RuleRow::set_condition(const QJsonObject& c) {
    loaded_ = c;
    const QSignalBlocker b1(op_), b2(mode_), b3(value_), b4(lookback_);
    lhs_->set_series(c.value("indicator").toString(QStringLiteral("CLOSE")), c.value("params").toObject(),
                     c.value("field").toString());
    const QString op = c.value("operator").toString(QStringLiteral(">"));
    int i = op_->findData(op);
    if (i < 0) {
        op_->addItem(op, op); // an operator the builder does not offer (==, between): kept as loaded
        i = op_->count() - 1;
    }
    op_->setCurrentIndex(i);
    const bool ind = c.value("compareMode").toString() == QLatin1String("indicator");
    mode_->setCurrentIndex(ind ? 1 : 0);
    value_->setValue(c.value("value").toDouble());
    rhs_->set_series(c.value("compareIndicator").toString(QStringLiteral("SMA")), c.value("compareParams").toObject(),
                     c.value("compareField").toString());
    lookback_->setValue(c.value("lookback").toInt(5));
    update_visibility();
}

QJsonObject RuleRow::condition() const {
    QJsonObject c = loaded_;
    c["indicator"] = lhs_->indicator();
    c["params"] = lhs_->params();
    c["field"] = lhs_->field();
    const QString op = op_->currentData().toString();
    c["operator"] = op;
    for (const char* k : {"compareMode", "compareIndicator", "compareParams", "compareField", "lookback"})
        c.remove(QLatin1String(k));
    if (op != QLatin1String("between"))
        c.remove(QStringLiteral("value"));
    if (mode_->isVisibleTo(this)) {
        if (mode_->currentData().toString() == QLatin1String("indicator")) {
            c["compareMode"] = QStringLiteral("indicator");
            c["compareIndicator"] = rhs_->indicator();
            c["compareParams"] = rhs_->params();
            c["compareField"] = rhs_->field();
        } else {
            c["compareMode"] = QStringLiteral("value");
            c["value"] = value_->value();
        }
    }
    if (lookback_->isVisibleTo(this))
        c["lookback"] = lookback_->value();
    return c;
}

// ── RuleListEditor ───────────────────────────────────────────────────────────

RuleListEditor::RuleListEditor(const QString& title, const QJsonObject& new_condition, QWidget* parent)
    : QWidget(parent), new_condition_(new_condition) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    auto* t = new QLabel(title, this);
    t->setStyleSheet(algo_style::section());
    logic_ = new QComboBox(this);
    logic_->addItem(tr("all of these"), QStringLiteral("AND"));
    logic_->addItem(tr("any of these"), QStringLiteral("OR"));
    logic_->setToolTip(tr("All conditions must hold (AND), or any one is enough (OR)"));
    head->addWidget(t);
    head->addWidget(logic_);
    head->addStretch(1);
    v->addLayout(head);
    rows_layout_ = new QVBoxLayout;
    rows_layout_->setSpacing(4);
    v->addLayout(rows_layout_);
    empty_ = new QLabel(tr("No conditions."), this);
    empty_->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    v->addWidget(empty_);
    auto* add = new QPushButton(tr("+ CONDITION"), this);
    add->setStyleSheet(algo_style::ghost_button(true));
    add->setCursor(Qt::PointingHandCursor);
    v->addWidget(add, 0, Qt::AlignLeft);
    connect(add, &QPushButton::clicked, this, [this]() {
        add_row(new_condition_);
        emit changed();
    });
    connect(logic_, &QComboBox::currentIndexChanged, this, &RuleListEditor::changed);
    update_empty();
}

RuleRow* RuleListEditor::add_row(const QJsonObject& c) {
    auto* row = new RuleRow(this);
    row->set_condition(c);
    rows_layout_->addWidget(row);
    rows_.append(row);
    connect(row, &RuleRow::changed, this, &RuleListEditor::changed);
    connect(row, &RuleRow::remove_requested, this, [this](RuleRow* r) {
        remove_row(r);
        emit changed();
    });
    update_empty();
    return row;
}

void RuleListEditor::remove_row(RuleRow* row) {
    rows_.removeAll(row);
    row->hide();
    row->deleteLater();
    update_empty();
}

void RuleListEditor::update_empty() {
    empty_->setVisible(rows_.isEmpty());
    logic_->setEnabled(rows_.size() > 1);
}

void RuleListEditor::set_conditions(const QJsonArray& conditions, const QString& logic) {
    for (RuleRow* r : QVector<RuleRow*>(rows_))
        remove_row(r);
    {
        const QSignalBlocker block(logic_);
        logic_->setCurrentIndex(logic.compare(QLatin1String("OR"), Qt::CaseInsensitive) == 0 ? 1 : 0);
    }
    for (const QJsonValue& c : conditions)
        if (c.isObject())
            add_row(c.toObject());
    emit changed();
}

QJsonArray RuleListEditor::conditions() const {
    QJsonArray out;
    for (const RuleRow* r : rows_)
        out.append(r->condition());
    return out;
}

QString RuleListEditor::logic() const {
    return logic_->currentData().toString();
}

} // namespace finterm::screens
