// src/screens/algo_trading/ScannerPanel.cpp
#include "screens/algo_trading/ScannerPanel.h"

#include "core/logging/Logger.h"
#include "screens/algo_trading/AlgoStyle.h"
#include "screens/algo_trading/RuleEditor.h"
#include "services/algo_trading/AlgoTradingService.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTableWidget>
#include <QTextEdit>
#include <QVBoxLayout>

#include <cmath>

namespace finterm::screens {

using namespace finterm::services::algo;

namespace {

QLabel* caption(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setStyleSheet(algo_style::label());
    return l;
}

QString reading(const QJsonValue& v) {
    if (!v.isDouble())
        return QStringLiteral("—");
    const double x = v.toDouble();
    return QString::number(x, 'f', std::fabs(x) >= 1 ? 2 : 4); // a price, or a ratio like a band width
}

} // namespace

ScannerPanel::ScannerPanel(QWidget* parent) : QWidget(parent) {
    build_ui();
    auto& svc = AlgoTradingService::instance();
    connect(&svc, &AlgoTradingService::scan_result, this, &ScannerPanel::on_result);
    connect(&svc, &AlgoTradingService::error_occurred, this, [this](const QString& context, const QString& msg) {
        if (context != QLatin1String("scan") || !scanning_)
            return;
        scanning_ = false;
        scan_btn_->setEnabled(true);
        if (drop_reply())
            return;
        set_status(tr("Scan failed: %1").arg(msg), QStringLiteral("neg"));
    });
}

void ScannerPanel::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(algo_style::scroll_area());
    root->addWidget(scroll);
    auto* content = new QWidget;
    content->setStyleSheet(algo_style::inputs());
    auto* v = new QVBoxLayout(content);
    v->setContentsMargins(16, 12, 16, 12);
    v->setSpacing(8);

    auto* cols = new QHBoxLayout;
    cols->setSpacing(24);
    auto* left = new QVBoxLayout;
    left->setSpacing(6);
    auto* preset_row = new QHBoxLayout;
    preset_row->addWidget(caption(tr("START FROM"), content));
    preset_combo_ = new QComboBox(content);
    preset_combo_->addItem(tr("— a preset —"));
    for (const ScannerPreset& p : scanner_presets())
        preset_combo_->addItem(p.name);
    preset_row->addWidget(preset_combo_);
    preset_row->addStretch(1);
    left->addLayout(preset_row);
    const QJsonObject new_cond{{"indicator", "RSI"},     {"params", QJsonObject{{"period", 14}}},
                               {"field", "value"},       {"operator", "<"},
                               {"compareMode", "value"}, {"value", 30}};
    rules_ = new RuleListEditor(tr("MATCH WHEN"), new_cond, content);
    left->addWidget(rules_);
    left->addStretch(1);
    cols->addLayout(left, 3);

    auto* right = new QVBoxLayout;
    right->setSpacing(6);
    right->addWidget(caption(tr("SYMBOLS"), content));
    symbols_edit_ = new QTextEdit(content);
    symbols_edit_->setAcceptRichText(false);
    symbols_edit_->setFixedHeight(110);
    symbols_edit_->setPlaceholderText(tr("AAPL, MSFT, NVDA … (comma or one per line)"));
    right->addWidget(symbols_edit_);
    auto* quick = new QHBoxLayout;
    quick->setSpacing(6);
    for (auto [label, list] : {std::pair{tr("MEGA CAPS"), megacap_symbols()}, std::pair{tr("BANKS"), bank_symbols()}}) {
        auto* b = new QPushButton(label, content);
        b->setStyleSheet(algo_style::ghost_button());
        b->setCursor(Qt::PointingHandCursor);
        const QStringList syms = list;
        connect(b, &QPushButton::clicked, this, [this, syms]() { symbols_edit_->setPlainText(syms.join(QLatin1Char('\n'))); });
        quick->addWidget(b);
    }
    quick->addStretch(1);
    right->addLayout(quick);
    right->addWidget(caption(tr("BARS"), content));
    timeframe_combo_ = new QComboBox(content);
    for (const QString& tf : algo_timeframes())
        timeframe_combo_->addItem(tf, tf);
    timeframe_combo_->setToolTip(tr("Each symbol's latest bar of this size is checked"));
    timeframe_combo_->setMaximumWidth(140);
    right->addWidget(timeframe_combo_);
    right->addStretch(1);
    cols->addLayout(right, 2);
    v->addLayout(cols);

    auto* scan_row = new QHBoxLayout;
    scan_btn_ = new QPushButton(tr("SCAN"), content);
    scan_btn_->setStyleSheet(algo_style::primary_button(ui::colors::AMBER()));
    scan_btn_->setCursor(Qt::PointingHandCursor);
    scan_row->addWidget(scan_btn_);
    status_ = new QLabel(content);
    status_->setWordWrap(true);
    status_->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    scan_row->addWidget(status_, 1);
    v->addLayout(scan_row);

    results_ = new QTableWidget(0, 4, content);
    results_->setHorizontalHeaderLabels({tr("SYMBOL"), tr("PRICE"), tr("BAR"), tr("READINGS")});
    results_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    results_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    results_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    results_->setSelectionBehavior(QAbstractItemView::SelectRows);
    results_->setAlternatingRowColors(true);
    results_->setSortingEnabled(true);
    results_->verticalHeader()->setVisible(false);
    results_->setMinimumHeight(180);
    results_->setStyleSheet(algo_style::table());
    v->addWidget(results_, 1);
    scroll->setWidget(content);

    connect(preset_combo_, &QComboBox::activated, this, [this](int i) {
        const auto presets = scanner_presets();
        if (i >= 1 && i - 1 < presets.size())
            rules_->set_conditions(presets.at(i - 1).conditions, QStringLiteral("AND"));
    });
    connect(scan_btn_, &QPushButton::clicked, this, &ScannerPanel::on_scan);
    rules_->set_conditions(scanner_presets().first().conditions, QStringLiteral("AND"));
}

void ScannerPanel::load_strategy(const AlgoStrategy& s) {
    preset_combo_->setCurrentIndex(0);
    rules_->set_conditions(s.entry_conditions, s.entry_logic);
    if (const int tf = timeframe_combo_->findData(s.timeframe); tf >= 0)
        timeframe_combo_->setCurrentIndex(tf);
    const QString what = s.name.isEmpty() ? tr("The strategy's BUY WHEN rules.")
                                          : tr("The BUY WHEN rules of \"%1\".").arg(s.name);
    const bool listed = !symbols_edit_->toPlainText().trimmed().isEmpty();
    const QString ready =
        what + QLatin1Char(' ') + (listed ? tr("Press SCAN.") : tr("List the symbols, then press SCAN."));
    results_->setRowCount(0); // they matched the rules before these
    if (scanning_)
        ready_text_ = ready;
    set_status(scanning_ ? what + QLatin1Char(' ') + tr("The scan before it is finishing…") : ready,
               QStringLiteral("dim"));
}

bool ScannerPanel::drop_reply() {
    if (ready_text_.isEmpty())
        return false;
    set_status(ready_text_, QStringLiteral("dim"));
    ready_text_.clear();
    return true;
}

void ScannerPanel::on_scan() {
    const QJsonArray conds = rules_->conditions();
    if (conds.isEmpty()) {
        set_status(tr("Add at least one condition."), QStringLiteral("neg"));
        return;
    }
    QStringList symbols;
    for (const QString& t : symbols_edit_->toPlainText().split(QRegularExpression(QStringLiteral("[,;\\s]+")),
                                                               Qt::SkipEmptyParts)) {
        const QString s = t.trimmed().toUpper();
        if (!s.isEmpty() && !symbols.contains(s))
            symbols << s;
    }
    if (symbols.isEmpty()) {
        set_status(tr("Enter the symbols to scan."), QStringLiteral("neg"));
        symbols_edit_->setFocus();
        return;
    }
    scanning_ = true;
    scanned_ = conds;
    scan_btn_->setEnabled(false);
    set_status(tr("Scanning %n symbol(s)…", nullptr, static_cast<int>(symbols.size())), QStringLiteral("warn"));
    AlgoTradingService::instance().run_scan(conds, rules_->logic(), symbols, timeframe_combo_->currentData().toString());
    LOG_INFO("AlgoTrading", QStringLiteral("Scan started: %1 conditions, %2 symbols").arg(conds.size()).arg(symbols.size()));
}

void ScannerPanel::on_result(const QJsonObject& data) {
    if (!scanning_)
        return;
    scanning_ = false;
    scan_btn_->setEnabled(true);
    if (drop_reply())
        return;
    results_->setSortingEnabled(false);
    results_->setRowCount(0);
    const QJsonArray matches = data.value("matches").toArray();
    for (const QJsonValue& mv : matches) {
        const QJsonObject m = mv.toObject();
        // "CLOSE 121.78 > SMA(200) 110.2": each condition's value on the bar and what it was compared with.
        QStringList readings;
        const QJsonArray details = m.value("conditions").toArray();
        for (int i = 0; i < details.size() && i < scanned_.size(); ++i) {
            const QJsonObject d = details.at(i).toObject();
            const QJsonObject c = scanned_.at(i).toObject();
            QString t = algo_series_text(c.value("indicator").toString(), c.value("params").toObject(),
                                         c.value("field").toString()) +
                        QLatin1Char(' ') + reading(d.value("computed_value"));
            const QString op = c.value("operator").toString();
            if (op != QLatin1String("rising") && op != QLatin1String("falling")) {
                t += QLatin1Char(' ') + algo_operator_label(op) + QLatin1Char(' ');
                if (c.value("compareMode").toString() == QLatin1String("indicator"))
                    t += algo_series_text(c.value("compareIndicator").toString(), c.value("compareParams").toObject(),
                                          c.value("compareField").toString()) +
                         QLatin1Char(' ');
                t += reading(d.value("target"));
            }
            readings << t;
        }
        const int r = results_->rowCount();
        results_->insertRow(r);
        auto* sym = new QTableWidgetItem(m.value("symbol").toString());
        sym->setForeground(QColor(ui::colors::AMBER()));
        results_->setItem(r, 0, sym);
        auto* price = new QTableWidgetItem;
        price->setData(Qt::DisplayRole, m.value("price").toDouble());
        price->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        results_->setItem(r, 1, price);
        results_->setItem(r, 2, new QTableWidgetItem(m.value("asOf").toString()));
        results_->setItem(r, 3, new QTableWidgetItem(readings.join(QStringLiteral("  ·  "))));
    }
    results_->setSortingEnabled(true);
    const QJsonArray errors = data.value("errors").toArray();
    QString text = tr("%1 of %2 symbols match.").arg(matches.size()).arg(data.value("total_scanned").toInt());
    QStringList failed;
    for (const QJsonValue& e : errors)
        failed << QStringLiteral("%1: %2").arg(e.toObject().value("symbol").toString(),
                                               e.toObject().value("error").toString());
    if (!failed.isEmpty())
        text += QLatin1Char(' ') + tr("%n not scanned — %1", nullptr, static_cast<int>(failed.size())).arg(failed.join(QStringLiteral("; ")));
    set_status(text, failed.isEmpty() ? QStringLiteral("pos") : QStringLiteral("warn"));
}

void ScannerPanel::set_status(const QString& text, const QString& tone) {
    status_->setText(text);
    status_->setStyleSheet(algo_style::text(tone));
}

} // namespace finterm::screens
