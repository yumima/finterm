// src/screens/algo_trading/StrategyBuilderPanel.cpp
#include "screens/algo_trading/StrategyBuilderPanel.h"

#include "screens/algo_trading/AlgoStyle.h"
#include "screens/algo_trading/PaperRules.h"
#include "screens/algo_trading/RuleEditor.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "ui/widgets/FlowLayout.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QUuid>
#include <QVBoxLayout>

namespace finterm::screens {

using namespace finterm::services::algo;

namespace {

QJsonObject cross_sma(const char* op) {
    return QJsonObject{{"indicator", "CLOSE"},          {"field", "value"},
                       {"operator", op},                {"compareMode", "indicator"},
                       {"compareIndicator", "SMA"},     {"compareParams", QJsonObject{{"period", 50}}},
                       {"compareField", "value"}};
}

QJsonObject rsi(const char* op, double v) {
    return QJsonObject{{"indicator", "RSI"}, {"params", QJsonObject{{"period", 14}}}, {"field", "value"},
                       {"operator", op},     {"compareMode", "value"},                 {"value", v}};
}

QDoubleSpinBox* percent_spin(QWidget* parent, double max, const QString& tip) {
    auto* s = new QDoubleSpinBox(parent);
    s->setMaximumWidth(140);
    s->setRange(0, max);
    s->setDecimals(2);
    s->setSingleStep(0.5);
    s->setSuffix(QStringLiteral(" %"));
    s->setSpecialValueText(QObject::tr("off"));
    s->setToolTip(tip);
    return s;
}

QLabel* caption(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setStyleSheet(algo_style::label());
    return l;
}

} // namespace

StrategyBuilderPanel::StrategyBuilderPanel(QWidget* parent) : QWidget(parent) {
    build_ui();
    start_new();
    auto& svc = AlgoTradingService::instance();
    connect(&svc, &AlgoTradingService::strategy_saved, this, [this](const QString& id) {
        if (saving_id_.isEmpty() || id != saving_id_)
            return;
        set_status(tr("Saved \"%1\" to MY STRATEGIES.").arg(saving_name_), QStringLiteral("pos"));
        saving_id_.clear();
        saving_name_.clear();
        save_btn_->setEnabled(true);
    });
    connect(&svc, &AlgoTradingService::error_occurred, this, [this](const QString& context, const QString& msg) {
        if (context != QLatin1String("save_strategy") || saving_id_.isEmpty())
            return;
        set_status(tr("Not saved: %1").arg(msg), QStringLiteral("neg"));
        saving_id_.clear();
        saving_name_.clear();
        save_btn_->setEnabled(true);
    });
}

void StrategyBuilderPanel::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(algo_style::scroll_area());
    root->addWidget(scroll);

    auto* content = new QWidget;
    content->setStyleSheet(algo_style::inputs());
    auto* cols = new QHBoxLayout(content);
    cols->setContentsMargins(16, 12, 16, 12);
    cols->setSpacing(24);

    // ── left: the strategy ──────────────────────────────────────────────────
    auto* left = new QVBoxLayout;
    left->setSpacing(6);
    auto* from_row = new QHBoxLayout;
    from_row->setSpacing(8);
    from_row->addWidget(caption(tr("START FROM"), content));
    template_combo_ = new QComboBox(content);
    template_combo_->setToolTip(tr("A worked example to read, test and change: it opens as a new strategy"));
    template_combo_->addItem(tr("— an example strategy —"));
    QString last_cat;
    for (const AlgoTemplate& t : AlgoTradingService::library()) {
        if (t.category != last_cat) {
            if (!last_cat.isEmpty())
                template_combo_->insertSeparator(template_combo_->count());
            last_cat = t.category;
        }
        template_combo_->addItem(QStringLiteral("%1 · %2").arg(t.category, t.strategy.name), t.id);
    }
    from_row->addWidget(template_combo_, 1);
    left->addLayout(from_row);
    left->addSpacing(6);
    auto* def_title = new QLabel(tr("STRATEGY"), content);
    def_title->setStyleSheet(algo_style::section());
    left->addWidget(def_title);
    auto* grid = new QHBoxLayout;
    grid->setSpacing(8);
    auto* name_col = new QVBoxLayout;
    name_col->addWidget(caption(tr("NAME"), content));
    name_edit_ = new QLineEdit(content);
    name_edit_->setPlaceholderText(tr("e.g. 50-day trend"));
    name_col->addWidget(name_edit_);
    auto* tf_col = new QVBoxLayout;
    tf_col->addWidget(caption(tr("BARS"), content));
    timeframe_combo_ = new QComboBox(content);
    for (const QString& tf : algo_timeframes())
        timeframe_combo_->addItem(tf, tf);
    timeframe_combo_->setToolTip(tr("The bar the rules are read on (1d = one bar per trading day)"));
    tf_col->addWidget(timeframe_combo_);
    grid->addLayout(name_col, 3);
    grid->addLayout(tf_col, 1);
    left->addLayout(grid);
    left->addWidget(caption(tr("NOTE"), content));
    desc_edit_ = new QLineEdit(content);
    desc_edit_->setPlaceholderText(tr("What the idea is"));
    left->addWidget(desc_edit_);

    left->addSpacing(8);
    entry_ = new RuleListEditor(tr("BUY WHEN"), rsi("<", 30), content);
    left->addWidget(entry_);
    left->addSpacing(8);
    exit_ = new RuleListEditor(tr("SELL WHEN"), rsi(">", 70), content);
    left->addWidget(exit_);

    left->addSpacing(8);
    auto* risk_title = new QLabel(tr("STOPS"), content);
    risk_title->setStyleSheet(algo_style::section());
    left->addWidget(risk_title);
    auto* risk = new QHBoxLayout;
    risk->setSpacing(8);
    stop_spin_ = percent_spin(content, 95, tr("Sell when the price falls this far below the entry price"));
    take_spin_ = percent_spin(content, 1000, tr("Sell when the price rises this far above the entry price"));
    trail_spin_ = percent_spin(content, 95, tr("Sell when the price falls this far below its highest close since the entry"));
    for (auto [label, spin] : {std::pair{tr("STOP-LOSS"), stop_spin_}, std::pair{tr("TAKE-PROFIT"), take_spin_},
                               std::pair{tr("TRAILING"), trail_spin_}}) {
        auto* col = new QVBoxLayout;
        col->addWidget(caption(label, content));
        col->addWidget(spin);
        risk->addLayout(col);
    }
    risk->addStretch(1);
    left->addLayout(risk);
    left->addStretch(1);
    cols->addLayout(left, 3);

    // ── right: what it does, test, save ─────────────────────────────────────
    auto* right = new QVBoxLayout;
    right->setSpacing(6);
    auto* how_title = new QLabel(tr("HOW IT TRADES"), content);
    how_title->setStyleSheet(algo_style::section());
    right->addWidget(how_title);
    summary_ = new QLabel(content);
    summary_->setWordWrap(true);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary_->setStyleSheet(algo_style::text());
    right->addWidget(summary_);

    right->addSpacing(12);
    auto* test_title = new QLabel(tr("NEXT STEP"), content);
    test_title->setStyleSheet(algo_style::section());
    right->addWidget(test_title);
    right->addWidget(caption(tr("SYMBOL"), content));
    auto* next = new QWidget(content);
    auto* test_row = new ui::FlowLayout(next, 8, 6); // a narrow pane wraps the buttons
    symbol_edit_ = new QLineEdit(QStringLiteral("SPY"), content);
    symbol_edit_->setFixedWidth(110);
    backtest_btn_ = new QPushButton(tr("BACKTEST"), content);
    backtest_btn_->setStyleSheet(algo_style::primary_button(ui::colors::AMBER()));
    backtest_btn_->setCursor(Qt::PointingHandCursor);
    backtest_btn_->setToolTip(tr("Run it on this symbol's past prices: period, capital, costs and engine are set there"));
    scan_btn_ = new QPushButton(tr("SCAN"), content);
    scan_btn_->setToolTip(tr("Find the symbols that meet its BUY WHEN rules on their latest bar"));
    paper_btn_ = new QPushButton(tr("PAPER TRADE"), content);
    paper_btn_->setToolTip(tr("Follow a copy of it on this symbol from today with 10,000 of fake money; no broker"));
    for (QPushButton* b : {scan_btn_, paper_btn_}) {
        b->setStyleSheet(algo_style::ghost_button());
        b->setCursor(Qt::PointingHandCursor);
    }
    test_row->addWidget(symbol_edit_);
    test_row->addWidget(backtest_btn_);
    test_row->addWidget(scan_btn_);
    test_row->addWidget(paper_btn_);
    right->addWidget(next);

    right->addSpacing(12);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(8);
    save_btn_ = new QPushButton(tr("SAVE"), content);
    save_btn_->setStyleSheet(algo_style::primary_button(ui::colors::POSITIVE()));
    save_btn_->setCursor(Qt::PointingHandCursor);
    save_btn_->setToolTip(tr("Save to MY STRATEGIES"));
    auto* new_btn = new QPushButton(tr("NEW"), content);
    new_btn->setStyleSheet(algo_style::ghost_button());
    new_btn->setCursor(Qt::PointingHandCursor);
    new_btn->setToolTip(tr("Start a new strategy (unsaved changes are dropped)"));
    actions->addWidget(save_btn_);
    actions->addWidget(new_btn);
    actions->addStretch(1);
    right->addLayout(actions);
    status_ = new QLabel(content);
    status_->setWordWrap(true);
    status_->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    right->addWidget(status_);
    right->addStretch(1);
    cols->addLayout(right, 2);

    scroll->setWidget(content);

    for (RuleListEditor* e : {entry_, exit_})
        connect(e, &RuleListEditor::changed, this, &StrategyBuilderPanel::update_summary);
    connect(name_edit_, &QLineEdit::textChanged, this, &StrategyBuilderPanel::changed);
    connect(desc_edit_, &QLineEdit::textChanged, this, &StrategyBuilderPanel::update_summary); // the idea leads it
    connect(template_combo_, &QComboBox::activated, this, [this](int i) {
        const QString id = template_combo_->itemData(i).toString();
        template_combo_->setCurrentIndex(0); // a picker, not a state: the strategy below is what is edited
        for (const AlgoTemplate& t : AlgoTradingService::library()) {
            if (t.id != id)
                continue;
            load_strategy(t.strategy); // no id: SAVE stores a copy of its own
            set_status(tr("Example \"%1\": press BACKTEST to see it trade; change it and SAVE to keep your own.")
                           .arg(t.strategy.name),
                       QStringLiteral("dim"));
        }
    });
    for (QDoubleSpinBox* s : {stop_spin_, take_spin_, trail_spin_})
        connect(s, &QDoubleSpinBox::valueChanged, this, &StrategyBuilderPanel::update_summary);
    connect(timeframe_combo_, &QComboBox::currentIndexChanged, this, &StrategyBuilderPanel::update_summary);

    connect(new_btn, &QPushButton::clicked, this, &StrategyBuilderPanel::start_new);
    connect(save_btn_, &QPushButton::clicked, this, [this]() {
        if (name_edit_->text().trimmed().isEmpty()) {
            set_status(tr("Give the strategy a name to save it."), QStringLiteral("neg"));
            name_edit_->setFocus();
            return;
        }
        if (const QString p = problem(); !p.isEmpty()) {
            set_status(p, QStringLiteral("neg"));
            return;
        }
        if (id_.isEmpty())
            id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        saving_id_ = id_;
        saving_name_ = name_edit_->text().trimmed();
        save_btn_->setEnabled(false);
        set_status(tr("Saving…"), QStringLiteral("dim"));
        AlgoTradingService::instance().save_strategy(current());
    });
    connect(backtest_btn_, &QPushButton::clicked, this, [this]() {
        const QString sym = next_symbol(tr("Enter a symbol to test on."));
        if (sym.isEmpty())
            return;
        if (const QString p = problem(); !p.isEmpty()) {
            set_status(p, QStringLiteral("neg"));
            return;
        }
        set_status(QString(), QString());
        if (const QString err = AlgoTradingService::send_to_backtest(current(), sym); !err.isEmpty())
            set_status(err, QStringLiteral("neg"));
    });
    connect(scan_btn_, &QPushButton::clicked, this, [this]() {
        const QString p = entry_problem();
        set_status(p, QStringLiteral("neg"));
        if (p.isEmpty())
            emit scan_requested(current());
    });
    connect(paper_btn_, &QPushButton::clicked, this, [this]() {
        const QString sym = next_symbol(tr("Enter a symbol to paper trade."));
        if (sym.isEmpty())
            return;
        AlgoStrategy s = current();
        QString p = problem();
        if (p.isEmpty() && s.timeframe != QLatin1String("1d"))
            p = tr("Paper trading follows daily bars: set BARS to 1d.");
        if (p.isEmpty() && s.name.isEmpty()) {
            p = tr("Give the strategy a name to paper trade it.");
            name_edit_->setFocus();
        }
        set_status(p, QStringLiteral("neg"));
        if (!p.isEmpty())
            return;
        if (s.id.isEmpty()) // never saved: the paper trade keeps a copy of its own
            s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        AlgoTradingService::instance().start_paper(s, sym, QStringLiteral("us_equity_retail"), kPaperStartCapital);
        emit open_paper();
    });
}

QString StrategyBuilderPanel::next_symbol(const QString& missing) {
    const QString sym = symbol_edit_->text().trimmed();
    if (sym.isEmpty()) {
        set_status(missing, QStringLiteral("neg"));
        symbol_edit_->setFocus();
    }
    return sym;
}

void StrategyBuilderPanel::start_new() {
    id_.clear();
    name_edit_->clear();
    desc_edit_->clear();
    timeframe_combo_->setCurrentIndex(0);
    // A working example to start from: in the market while the close is above its 50-day average.
    entry_->set_conditions(QJsonArray{cross_sma("crosses_above")}, QStringLiteral("AND"));
    exit_->set_conditions(QJsonArray{cross_sma("crosses_below")}, QStringLiteral("AND"));
    for (QDoubleSpinBox* s : {stop_spin_, take_spin_, trail_spin_})
        s->setValue(0);
    set_status(QString(), QString());
    update_summary();
}

void StrategyBuilderPanel::load_strategy(const AlgoStrategy& s) {
    id_ = s.id;
    name_edit_->setText(s.name);
    desc_edit_->setText(s.description);
    desc_edit_->setCursorPosition(0); // a long note reads from its start
    const int tf = timeframe_combo_->findData(s.timeframe);
    if (tf < 0 && !s.timeframe.isEmpty()) {
        timeframe_combo_->addItem(s.timeframe, s.timeframe); // an interval this build does not list: kept
        timeframe_combo_->setCurrentIndex(timeframe_combo_->count() - 1);
    } else {
        timeframe_combo_->setCurrentIndex(std::max(0, tf));
    }
    entry_->set_conditions(s.entry_conditions, s.entry_logic);
    exit_->set_conditions(s.exit_conditions, s.exit_logic);
    stop_spin_->setValue(s.stop_loss);
    take_spin_->setValue(s.take_profit);
    trail_spin_->setValue(s.trailing_stop);
    set_status(s.name.isEmpty() ? QString() : tr("Editing \"%1\".").arg(s.name), QStringLiteral("dim"));
    update_summary();
}

AlgoStrategy StrategyBuilderPanel::current() const {
    AlgoStrategy s;
    s.id = id_;
    s.name = name_edit_->text().trimmed();
    s.description = desc_edit_->text().trimmed();
    s.timeframe = timeframe_combo_->currentData().toString();
    s.entry_conditions = entry_->conditions();
    s.exit_conditions = exit_->conditions();
    s.entry_logic = entry_->logic();
    s.exit_logic = exit_->logic();
    s.stop_loss = stop_spin_->value();
    s.take_profit = take_spin_->value();
    s.trailing_stop = trail_spin_->value();
    return s;
}

QString StrategyBuilderPanel::entry_problem() const {
    if (const QString p = algo_timeframe_problem(timeframe_combo_->currentData().toString()); !p.isEmpty())
        return p;
    if (entry_->is_empty())
        return tr("Add at least one BUY WHEN condition.");
    return {};
}

QString StrategyBuilderPanel::problem() const {
    if (const QString p = entry_problem(); !p.isEmpty())
        return p;
    if (exit_->is_empty() && stop_spin_->value() <= 0 && take_spin_->value() <= 0 && trail_spin_->value() <= 0)
        return tr("Add a SELL WHEN condition or a stop: otherwise it buys once and holds to the end.");
    return {};
}

void StrategyBuilderPanel::update_summary() {
    emit changed();
    const AlgoStrategy s = current();
    QStringList lines;
    if (!s.description.isEmpty())
        lines << s.description << QString();
    if (s.entry_conditions.isEmpty()) {
        lines << tr("Add a BUY WHEN condition to see how the strategy trades.");
        summary_->setText(lines.join(QLatin1Char('\n')));
        return;
    }
    lines << tr("Buys when %1.").arg(algo_group_text(s.entry_conditions, s.entry_logic));
    QStringList sells;
    if (!s.exit_conditions.isEmpty())
        sells << algo_group_text(s.exit_conditions, s.exit_logic);
    if (s.stop_loss > 0)
        sells << tr("the price is %1% below the entry price").arg(s.stop_loss);
    if (s.take_profit > 0)
        sells << tr("the price is %1% above the entry price").arg(s.take_profit);
    if (s.trailing_stop > 0)
        sells << tr("the price is %1% below its highest close since the entry").arg(s.trailing_stop);
    lines << (sells.isEmpty() ? tr("Never sells: it holds to the end of the test.")
                              : tr("Sells when %1.").arg(sells.join(tr(", or when "))));
    lines << QString();
    lines << tr("Each rule is read on a %1 bar once it has closed; BACKTEST then trades at the next bar's open "
                "(its default fill). An indicator has no value until it has enough bars (a 50-bar average from "
                "the 50th bar): a rule on it is false until then.")
                 .arg(s.timeframe);
    lines << tr("Crosses means the bar before was on the other side; a cross fires once, \"above\" holds every bar.");
    summary_->setText(lines.join(QLatin1Char('\n')));
}

void StrategyBuilderPanel::set_status(const QString& text, const QString& tone) {
    status_->setText(text);
    status_->setStyleSheet(algo_style::text(tone));
}

} // namespace finterm::screens
