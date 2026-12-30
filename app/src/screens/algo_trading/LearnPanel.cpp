// src/screens/algo_trading/LearnPanel.cpp
#include "screens/algo_trading/LearnPanel.h"

#include "core/logging/Logger.h"
#include "screens/algo_trading/AlgoStyle.h"
#include "screens/algo_trading/LabView.h"
#include "screens/algo_trading/PaperRules.h"
#include "screens/algo_trading/ReplayView.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "services/backtesting/BacktestRequest.h"
#include "services/backtesting/BacktestRunProtocol.h"
#include "services/backtesting/BacktestingService.h"
#include "services/backtesting/BacktestingTypes.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InputMemory.h"

#include <QComboBox>
#include <QDate>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace finterm::screens {

using namespace finterm::services::algo;
namespace bt = finterm::services::backtest;

namespace {

// The lesson or lab shown last. Not the old key `lesson`: it held the golden cross for everyone who
// had opened LEARN once, because the panel stores the lesson it opens by itself.
constexpr auto kLessonKey = "lesson_shown";

QLabel* caption(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setStyleSheet(algo_style::label());
    return l;
}

QLabel* para(QWidget* parent, const QString& tone = QString()) {
    auto* l = new QLabel(parent);
    l->setWordWrap(true);
    l->setStyleSheet(algo_style::text(tone));
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

QString signed_pct(double v) {
    return std::isfinite(v) ? QStringLiteral("%1%2%").arg(v >= 0 ? "+" : "").arg(v * 100.0, 0, 'f', 1)
                            : QStringLiteral("—");
}

double number(const QJsonObject& o, const char* key) {
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? v.toDouble() : std::numeric_limits<double>::quiet_NaN();
}

} // namespace

LearnPanel::LearnPanel(QWidget* parent) : QWidget(parent) {
    for (const AlgoTemplate& t : AlgoTradingService::library())
        if (t.learn_order > 0)
            lessons_.append(t);
    std::stable_sort(lessons_.begin(), lessons_.end(),
                     [](const AlgoTemplate& a, const AlgoTemplate& b) { return a.learn_order < b.learn_order; });
    build_ui();
    connect(&bt::BacktestingService::instance(), &bt::BacktestingService::run_finished, this, &LearnPanel::on_finished);
    connect(&bt::BacktestingService::instance(), &bt::BacktestingService::run_progress, this,
            [this](quint64 id, const bt::BtProgress& p) {
                if (id == run_id_ && !p.message.isEmpty())
                    set_status(p.message, QStringLiteral("dim"));
            });
}

LearnPanel::~LearnPanel() {
    cancel_run();
}

void LearnPanel::build_ui() {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* side = new QWidget(this);
    side->setFixedWidth(300);
    side->setStyleSheet(QStringLiteral("background:%1; border-right:1px solid %2;")
                            .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
    auto* sl = new QVBoxLayout(side);
    sl->setContentsMargins(10, 12, 10, 12);
    sl->setSpacing(6);
    sl->addWidget(caption(tr("STRATEGIES"), side));
    list_ = new QListWidget(side);
    list_->setStyleSheet(algo_style::table());
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setTextElideMode(Qt::ElideRight);
    for (const AlgoTemplate& t : lessons_) {
        auto* item = new QListWidgetItem(QStringLiteral("%1  %2").arg(t.learn_order).arg(t.strategy.name), list_);
        item->setToolTip(t.category);
    }
    list_->setFixedHeight(list_->sizeHintForRow(0) * std::max<qsizetype>(1, lessons_.size()) + 6);
    sl->addWidget(list_);
    auto* how = para(side, QStringLiteral("dim"));
    how->setText(tr("Each one is a rule set from the ALGO library. Read the idea, run the demo, then step "
                    "through it: the rules on every bar, the orders they give, the fills and what they cost."));
    sl->addWidget(how);
    sl->addSpacing(10);
    sl->addWidget(caption(tr("LABS"), side));
    labs_list_ = new QListWidget(side);
    labs_list_->setStyleSheet(algo_style::table());
    labs_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    labs_list_->setTextElideMode(Qt::ElideRight);
    sl->addWidget(labs_list_, 1);
    auto* labs_how = para(side, QStringLiteral("dim"));
    labs_how->setText(tr("Experiments on the engine: predict the result, then run it. The last one checks a "
                         "strategy of your own before you trust it."));
    sl->addWidget(labs_how);
    root->addWidget(side);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(algo_style::scroll_area());
    auto* content = new QWidget;
    content->setStyleSheet(algo_style::inputs());
    auto* v = new QVBoxLayout(content);
    v->setContentsMargins(16, 12, 16, 12);
    v->setSpacing(8);

    title_ = new QLabel(content);
    title_->setStyleSheet(algo_style::section());
    v->addWidget(title_);
    meta_ = para(content, QStringLiteral("dim"));
    v->addWidget(meta_);

    auto* cols = new QHBoxLayout;
    cols->setSpacing(24);
    auto* left = new QVBoxLayout;
    left->setSpacing(4);
    left->addWidget(caption(tr("THE IDEA"), content));
    idea_ = para(content);
    left->addWidget(idea_);
    left->addSpacing(4);
    left->addWidget(caption(tr("THE RULES"), content));
    rules_ = para(content);
    left->addWidget(rules_);
    left->addStretch(1);
    auto* right = new QVBoxLayout;
    right->setSpacing(4);
    right->addWidget(caption(tr("WINS WHEN"), content));
    wins_ = para(content);
    right->addWidget(wins_);
    right->addSpacing(4);
    right->addWidget(caption(tr("LOSES WHEN"), content));
    loses_ = para(content);
    right->addWidget(loses_);
    right->addSpacing(4);
    right->addWidget(caption(tr("WATCH FOR"), content));
    watch_ = para(content);
    right->addWidget(watch_);
    right->addStretch(1);
    cols->addLayout(left, 1);
    cols->addLayout(right, 1);
    v->addLayout(cols);

    auto* inputs = new QHBoxLayout;
    inputs->setSpacing(8);
    inputs->addWidget(caption(tr("SYMBOL"), content));
    symbol_ = new QLineEdit(QStringLiteral("SPY"), content);
    symbol_->setFixedWidth(110);
    symbol_->setToolTip(tr("Any symbol with daily prices (SPY, AAPL, BTC-USD…)"));
    connect(symbol_, &QLineEdit::returnPressed, this, &LearnPanel::run_demo);
    inputs->addWidget(symbol_);
    inputs->addWidget(caption(tr("YEARS"), content));
    years_ = new QSpinBox(content);
    years_->setRange(2, 25);
    years_->setValue(5);
    years_->setToolTip(tr("Years of history up to today"));
    inputs->addWidget(years_);
    inputs->addWidget(caption(tr("COSTS"), content));
    costs_ = new QComboBox(content);
    costs_->addItem(tr("Retail broker"), QStringLiteral("us_equity_retail"));
    costs_->addItem(tr("Per-share broker"), QStringLiteral("us_equity_ibkr_fixed"));
    costs_->addItem(tr("None"), QStringLiteral("none"));
    costs_->setToolTip(tr("What each fill pays. Turn costs off and on to see how much of the result they take."));
    inputs->addWidget(costs_);
    run_btn_ = new QPushButton(tr("RUN DEMO"), content);
    run_btn_->setStyleSheet(algo_style::primary_button(ui::colors::AMBER()));
    run_btn_->setCursor(Qt::PointingHandCursor);
    run_btn_->setToolTip(tr("Backtest it on this symbol and open the replay"));
    connect(run_btn_, &QPushButton::clicked, this, &LearnPanel::run_demo);
    inputs->addWidget(run_btn_);
    inputs->addSpacing(12);
    builder_btn_ = new QPushButton(tr("CHANGE IT"), content);
    builder_btn_->setStyleSheet(algo_style::ghost_button());
    builder_btn_->setCursor(Qt::PointingHandCursor);
    builder_btn_->setToolTip(tr("Open it in the builder as a new strategy of your own"));
    connect(builder_btn_, &QPushButton::clicked, this, [this]() {
        if (current_ >= 0)
            emit open_in_builder(lessons_[current_].strategy);
    });
    inputs->addWidget(builder_btn_);
    backtest_btn_ = new QPushButton(tr("FULL BACKTEST"), content);
    backtest_btn_->setStyleSheet(algo_style::ghost_button());
    backtest_btn_->setCursor(Qt::PointingHandCursor);
    backtest_btn_->setToolTip(tr("Run it in BACKTEST: every report, optimisation, walk-forward, Monte Carlo"));
    connect(backtest_btn_, &QPushButton::clicked, this, [this]() {
        if (current_ < 0)
            return;
        const QString problem = AlgoTradingService::instance().send_to_backtest(
            lessons_[current_].strategy, symbol_->text().trimmed().isEmpty() ? QStringLiteral("SPY") : symbol_->text());
        if (!problem.isEmpty())
            set_status(problem, QStringLiteral("neg"));
    });
    inputs->addWidget(backtest_btn_);
    paper_btn_ = new QPushButton(tr("PAPER TRADE"), content);
    paper_btn_->setStyleSheet(algo_style::ghost_button());
    paper_btn_->setCursor(Qt::PointingHandCursor);
    paper_btn_->setToolTip(tr("Follow it from today on this symbol with these costs and 10,000 of fake money "
                              "(ALGO › PAPER); no broker"));
    connect(paper_btn_, &QPushButton::clicked, this, [this]() {
        if (current_ < 0)
            return;
        const QString symbol = symbol_->text().trimmed().toUpper();
        if (symbol.isEmpty()) {
            set_status(tr("Type a symbol first."), QStringLiteral("neg"));
            return;
        }
        if (lessons_[current_].strategy.timeframe != QLatin1String("1d")) {
            set_status(tr("Paper trading follows daily bars; this lesson is on %1.")
                           .arg(lessons_[current_].strategy.timeframe),
                       QStringLiteral("neg"));
            return;
        }
        AlgoTradingService::instance().start_paper(lessons_[current_].strategy, symbol,
                                                   costs_->currentData().toString(), kPaperStartCapital);
        emit open_paper();
    });
    inputs->addWidget(paper_btn_);
    inputs->addStretch(1);
    v->addLayout(inputs);

    status_ = para(content, QStringLiteral("dim"));
    v->addWidget(status_);
    summary_ = new QLabel(content);
    summary_->setWordWrap(true);
    summary_->setTextFormat(Qt::RichText);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary_->setStyleSheet(algo_style::text());
    v->addWidget(summary_);
    replay_ = new ReplayView(content);
    replay_->setMinimumHeight(560);
    v->addWidget(replay_, 1);
    scroll->setWidget(content);
    pages_ = new QStackedWidget(this);
    pages_->addWidget(scroll);
    auto* lab_scroll = new QScrollArea(this);
    lab_scroll->setWidgetResizable(true);
    lab_scroll->setFrameShape(QFrame::NoFrame);
    lab_scroll->setStyleSheet(algo_style::scroll_area());
    lab_view_ = new LabView;
    lab_view_->set_lessons(lessons_);
    lab_scroll->setWidget(lab_view_);
    pages_->addWidget(lab_scroll);
    root->addWidget(pages_, 1);

    memory_ = new ui::InputMemory(QStringLiteral("algo"), QStringLiteral("learn"), this);
    memory_->track(QStringLiteral("symbol"), symbol_);
    memory_->track(QStringLiteral("years"), years_);
    memory_->track(QStringLiteral("costs"), costs_);
    memory_->restore();

    connect(list_, &QListWidget::currentRowChanged, this, &LearnPanel::show_lesson);
    connect(labs_list_, &QListWidget::currentRowChanged, this, &LearnPanel::show_lab);
    int start = 0;
    const QString remembered = memory_->value(QString::fromLatin1(kLessonKey)).toString();
    for (int i = 0; i < lessons_.size(); ++i)
        if (lessons_[i].id == remembered)
            start = i;
    if (!lessons_.isEmpty() && !remembered.startsWith(QLatin1String("lab:")))
        list_->setCurrentRow(start);
    load_labs();
}

void LearnPanel::load_labs() {
    labs_list_->clear();
    labs_list_->addItem(tr("Loading…"));
    labs_list_->item(0)->setFlags(Qt::NoItemFlags);
    catalog_run_ = bt::BacktestingService::instance().execute(QStringLiteral("vectorbt"), QStringLiteral("lab_catalog"),
                                                              QJsonObject{});
}

void LearnPanel::show_lab(int row) {
    if (row < 0 || row >= labs_.size())
        return;
    cancel_run();
    if (current_ >= 0) {
        QSignalBlocker block(list_);
        list_->setCurrentRow(-1);
        list_->clearSelection();
        current_ = -1;
    }
    const QJsonObject lab = labs_.at(row).toObject();
    memory_->set_value(QString::fromLatin1(kLessonKey),
                       QStringLiteral("lab:%1").arg(lab.value(QStringLiteral("id")).toString()));
    lab_view_->set_lab(lab);
    pages_->setCurrentIndex(1);
}

void LearnPanel::show_lesson(int row) {
    if (row < 0 || row >= lessons_.size() || row == current_)
        return;
    cancel_run();
    lab_view_->cancel_run();
    {
        QSignalBlocker block(labs_list_);
        labs_list_->setCurrentRow(-1);
        labs_list_->clearSelection();
    }
    pages_->setCurrentIndex(0);
    current_ = row;
    const AlgoTemplate& t = lessons_[row];
    memory_->set_value(QString::fromLatin1(kLessonKey), t.id);
    title_->setText(t.strategy.name.toUpper());
    meta_->setText(tr("%1 · %2 bars").arg(t.category, t.strategy.timeframe == QLatin1String("1d")
                                                         ? tr("daily")
                                                         : t.strategy.timeframe));
    idea_->setText(t.learn_idea);
    QString rules = tr("Buy when %1.").arg(algo_group_text(t.strategy.entry_conditions, t.strategy.entry_logic));
    if (!t.strategy.exit_conditions.isEmpty())
        rules += QStringLiteral("\n") +
                 tr("Sell when %1.").arg(algo_group_text(t.strategy.exit_conditions, t.strategy.exit_logic));
    rules += QStringLiteral("\n") + tr("Signals are read at the close; the order fills at the next open.");
    rules_->setText(rules);
    wins_->setText(t.learn_wins);
    loses_->setText(t.learn_loses);
    watch_->setText(t.learn_watch);
    summary_->clear();
    replay_->clear();
    set_status(tr("RUN DEMO backtests it on the symbol above and opens the replay."), QStringLiteral("dim"));
}

void LearnPanel::cancel_run() {
    if (run_id_ != 0) {
        bt::BacktestingService::instance().cancel(run_id_);
        run_id_ = 0;
    }
    if (run_btn_)
        run_btn_->setEnabled(true);
}

void LearnPanel::run_demo() {
    if (current_ < 0)
        return;
    cancel_run();
    const AlgoStrategy& s = lessons_[current_].strategy;
    const QString symbol = symbol_->text().trimmed().toUpper();
    if (symbol.isEmpty()) {
        set_status(tr("Type a symbol first."), QStringLiteral("neg"));
        return;
    }
    if (const QString p = algo_timeframe_problem(s.timeframe); !p.isEmpty()) {
        set_status(p, QStringLiteral("neg"));
        return;
    }
    const bt::BtSetup setup = learn_setup(s, symbol, years_->value(), costs_->currentData().toString());
    replay_->clear();
    summary_->clear();
    run_btn_->setEnabled(false);
    set_status(tr("Running %1 on %2…").arg(s.name, symbol), QStringLiteral("dim"));
    run_id_ = bt::BacktestingService::instance().execute(QStringLiteral("vectorbt"), QStringLiteral("replay"),
                                                         bt::build_backtest_request(setup));
}

void LearnPanel::on_finished(quint64 run_id, const bt::BtOutcome& outcome) {
    if (run_id != 0 && run_id == catalog_run_) {
        catalog_run_ = 0;
        labs_list_->clear();
        labs_ = outcome.ok() ? outcome.data.value(QStringLiteral("labs")).toArray() : QJsonArray{};
        if (labs_.isEmpty()) {
            auto* item = new QListWidgetItem(tr("Labs unavailable — %1").arg(outcome.ok() ? tr("none listed") : outcome.message),
                                             labs_list_);
            item->setFlags(Qt::NoItemFlags);
            item->setToolTip(outcome.message);
            if (current_ < 0 && !lessons_.isEmpty())
                list_->setCurrentRow(0);
            return;
        }
        const QString remembered = memory_->value(QString::fromLatin1(kLessonKey)).toString();
        int pick = -1;
        for (int i = 0; i < labs_.size(); ++i) {
            const QJsonObject lab = labs_.at(i).toObject();
            new QListWidgetItem(QStringLiteral("%1  %2").arg(QChar('A' + i)).arg(lab.value(QStringLiteral("title")).toString()),
                                labs_list_);
            if (remembered == QStringLiteral("lab:%1").arg(lab.value(QStringLiteral("id")).toString()))
                pick = i;
        }
        if (pick >= 0 && current_ < 0)
            labs_list_->setCurrentRow(pick);
        else if (current_ < 0 && !lessons_.isEmpty())
            list_->setCurrentRow(0);
        return;
    }
    if (run_id == 0 || run_id != run_id_)
        return;
    run_id_ = 0;
    run_btn_->setEnabled(true);
    if (!outcome.ok()) {
        set_status(outcome.message.isEmpty() ? tr("The demo did not run.") : outcome.message, QStringLiteral("neg"));
        return;
    }
    const QJsonObject d = outcome.data;
    const QJsonObject perf = d.value(QStringLiteral("performance")).toObject();
    const QJsonObject trades = d.value(QStringLiteral("tradeStats")).toObject();
    const QJsonObject costs = d.value(QStringLiteral("costs")).toObject();
    const double ret = number(perf, "totalReturn");
    const double hold = number(d.value(QStringLiteral("extendedStats")).toObject(), "buyAndHoldReturn");
    const double dd = number(perf, "maxDrawdown");
    const double in_market = number(perf, "exposureTime");
    const int closed = trades.value(QStringLiteral("closedTrades")).toInt();
    const int won = trades.value(QStringLiteral("winningTrades")).toInt();
    const double cost = number(costs, "totalCosts");
    const bool beat = std::isfinite(ret) && std::isfinite(hold) && ret > hold;
    QStringList parts;
    parts << tr("Strategy <b>%1</b>").arg(signed_pct(ret));
    parts << tr("buy and hold %1").arg(signed_pct(hold));
    parts << tr("worst fall %1").arg(std::isfinite(dd) ? QStringLiteral("−%1%").arg(std::fabs(dd) * 100, 0, 'f', 1)
                                                        : QStringLiteral("—"));
    parts << tr("%n closed trade(s)", nullptr, closed) + (closed ? tr(", %1 won").arg(won) : QString());
    if (std::isfinite(in_market))
        parts << tr("in the market %1% of the time").arg(in_market * 100, 0, 'f', 0);
    if (std::isfinite(cost))
        parts << tr("costs %1").arg(QString::number(cost, 'f', 0));
    QString html = parts.join(QStringLiteral(" · "));
    html += QStringLiteral("<br><span style=\"color:%1\">%2</span>")
                .arg(beat ? ui::colors::POSITIVE() : ui::colors::TEXT_SECONDARY(),
                     beat ? tr("It beat holding the symbol over this period — one period, one symbol: test others "
                               "before trusting it.")
                          : tr("It did not beat simply holding the symbol over this period."));
    QStringList notes;
    for (const QJsonValue& w : d.value(QStringLiteral("warnings")).toArray()) {
        const QString m = w.toObject().value(QStringLiteral("message")).toString();
        if (!m.isEmpty())
            notes << m.toHtmlEscaped();
    }
    if (!notes.isEmpty())
        html += QStringLiteral("<br><span style=\"color:%1\">%2</span>")
                    .arg(ui::colors::TEXT_TERTIARY(), notes.join(QStringLiteral("<br>")));
    summary_->setText(html);
    const QJsonObject replay = d.value(QStringLiteral("replay")).toObject();
    replay_->set_replay(replay);
    set_status(tr("Step with ← → or press PLAY. Jump between fills with ◀ FILL / FILL ▶."), QStringLiteral("dim"));
    replay_->setFocus();
}

void LearnPanel::set_status(const QString& text, const QString& tone) {
    status_->setText(text);
    status_->setStyleSheet(algo_style::text(tone));
}

} // namespace finterm::screens
