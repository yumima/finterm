// src/screens/algo_trading/PaperPanel.cpp
#include "screens/algo_trading/PaperPanel.h"

#include "screens/algo_trading/AlgoStyle.h"
#include "screens/algo_trading/LabView.h"
#include "screens/algo_trading/ReplayView.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "services/backtesting/BacktestRequest.h"
#include "services/backtesting/BacktestRunProtocol.h"
#include "services/backtesting/BacktestingService.h"
#include "ui/formatting/LocaleFormat.h"
#include "ui/theme/Theme.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace finterm::screens {

using namespace finterm::services::algo;
namespace bt = finterm::services::backtest;

namespace {

constexpr int kStaleSecs = 600; // shown again after this long: recompute
constexpr int kLeadDays = 14;     // a short run starts this long before the trade
constexpr int kLongLeadDays = 60; // and this long when even that one held too few bars
constexpr int kListMin = 140;     // the list's height without a replay
constexpr int kListMax = 260;
constexpr int kListRows = 3;      // the most rows it shows above a replay

enum Col { kStrategy, kSymbol, kSince, kAccount, kReturn, kHold, kTrades, kHolding, kNext, kCols };

QString signed_pct(double v) {
    return std::isfinite(v) ? QStringLiteral("%1%2%").arg(v >= 0 ? "+" : "").arg(v * 100.0, 0, 'f', 1)
                            : QStringLiteral("—");
}

double number(const QJsonObject& o, const char* key) {
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? v.toDouble() : std::numeric_limits<double>::quiet_NaN();
}

} // namespace

PaperPanel::PaperPanel(QWidget* parent) : QWidget(parent) {
    build_ui();
    auto& svc = AlgoTradingService::instance();
    connect(&svc, &AlgoTradingService::paper_loaded, this, &PaperPanel::on_loaded);
    connect(&svc, &AlgoTradingService::paper_started, this, [this](const QString&) { set_error(QString()); });
    connect(&svc, &AlgoTradingService::error_occurred, this, [this](const QString& context, const QString& msg) {
        if (context == QLatin1String("list_paper"))
            set_status(tr("Could not read the paper trades: %1").arg(msg), QStringLiteral("neg"));
        else if (context == QLatin1String("start_paper"))
            set_error(tr("Not started: %1").arg(msg));
        else if (context == QLatin1String("stop_paper"))
            set_error(tr("Not stopped: %1").arg(msg));
    });
    connect(&bt::BacktestingService::instance(), &bt::BacktestingService::run_finished, this, &PaperPanel::on_finished);
}

PaperPanel::~PaperPanel() {
    cancel_rehearsal();
    if (run_id_ != 0)
        bt::BacktestingService::instance().cancel(run_id_);
}

void PaperPanel::build_ui() {
    setStyleSheet(algo_style::inputs());
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(algo_style::scroll_area());
    auto* content = new QWidget;
    auto* v = new QVBoxLayout(content);
    v->setContentsMargins(16, 12, 16, 12);
    v->setSpacing(8);

    auto* bar = new QHBoxLayout;
    auto* title = new QLabel(tr("PAPER TRADING"), content);
    title->setStyleSheet(algo_style::section());
    bar->addWidget(title);
    bar->addStretch(1);
    rehearse_btn_ = new QPushButton(tr("REPLAY LAST YEAR"), content);
    rehearse_btn_->setToolTip(
        tr("Play this strategy over the past year with the same money and costs. A backtest, not paper results"));
    refresh_btn_ = new QPushButton(tr("REFRESH"), content);
    refresh_btn_->setToolTip(tr("Recompute every paper trade to the last close"));
    stop_btn_ = new QPushButton(tr("STOP"), content);
    stop_btn_->setToolTip(tr("Stop paper trading the selected one (its record is removed)"));
    for (QPushButton* b : {rehearse_btn_, refresh_btn_, stop_btn_}) {
        b->setStyleSheet(algo_style::ghost_button());
        b->setCursor(Qt::PointingHandCursor);
        bar->addWidget(b);
    }
    connect(rehearse_btn_, &QPushButton::clicked, this, &PaperPanel::rehearse_selected);
    connect(refresh_btn_, &QPushButton::clicked, this, &PaperPanel::refresh);
    connect(stop_btn_, &QPushButton::clicked, this, &PaperPanel::stop_selected);
    v->addLayout(bar);

    auto* how = new QLabel(tr("A paper trade follows a frozen copy of a strategy on one symbol from the day it "
                              "started: the rules read each close and the order fills at the next open, with the "
                              "costs chosen — the BACKTEST engine, recomputed from prices whenever it is shown. "
                              "No order goes to a broker. Start one from BUILD, MY STRATEGIES or LEARN."),
                           content);
    how->setWordWrap(true);
    how->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    v->addWidget(how);

    table_ = new QTableWidget(0, kCols, content);
    table_->setHorizontalHeaderLabels({tr("Strategy"), tr("Symbol"), tr("Since"), tr("Account value"), tr("Return"),
                                       tr("Buy and hold"), tr("Trades"), tr("Holding"), tr("At the next open")});
    table_->setStyleSheet(algo_style::table());
    table_->verticalHeader()->setVisible(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setWordWrap(false);
    table_->verticalHeader()->setDefaultSectionSize(table_->fontMetrics().height() + 10);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table_->setMinimumHeight(kListMin);
    table_->setMaximumHeight(kListMax);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &PaperPanel::show_selected);
    table_->viewport()->installEventFilter(this);
    v->addWidget(table_);

    error_ = new QLabel(content);
    error_->setWordWrap(true);
    error_->setStyleSheet(algo_style::text(QStringLiteral("neg")));
    error_->hide();
    v->addWidget(error_);
    status_ = new QLabel(content);
    status_->setWordWrap(true);
    v->addWidget(status_);
    summary_ = new QLabel(content);
    summary_->setWordWrap(true);
    summary_->setTextFormat(Qt::RichText);
    summary_->setStyleSheet(algo_style::text());
    v->addWidget(summary_);
    replay_ = new ReplayView(content);
    replay_->keep_account_in_view();
    v->addWidget(replay_, 1);
    v->addStretch(0); // with the replay hidden, the rest stays at the top
    scroll->setWidget(content);
    outer->addWidget(scroll);
    set_status(QString(), QStringLiteral("dim"));
    update_rehearse_button();
}

void PaperPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (replay_->has_data())
        fit_list(); // a replay that came while the page was hidden: the list has its new height only now
    if (!loaded_once_ || !refreshed_at_.isValid() || refreshed_at_.secsTo(QDateTime::currentDateTime()) > kStaleSecs) {
        loaded_once_ = true;
        AlgoTradingService::instance().list_paper();
    }
}

void PaperPanel::refresh() {
    show_selected(); // a rehearsal gives way at once, also when the list then cannot be read
    AlgoTradingService::instance().list_paper();
}

void PaperPanel::on_loaded(const QVector<AlgoPaperTrade>& trades) {
    cancel_rehearsal();
    if (run_id_ != 0) {
        bt::BacktestingService::instance().cancel(run_id_);
        run_id_ = 0;
    }
    const QString keep = selected_row() >= 0 ? trades_.value(selected_row()).id : QString();
    trades_ = trades;
    results_.clear();
    queue_.clear();
    enough_bars_.clear();
    lead_days_.clear();
    no_bar_.clear();
    only_bar_.clear();
    last_bars_.clear();
    {
        QSignalBlocker block(table_);
        table_->setRowCount(int(trades_.size()));
        for (int r = 0; r < trades_.size(); ++r) {
            render_row(r);
            queue_.append(r);
        }
    }
    fit_list(); // the number of rows can change while a replay is shown
    refreshed_at_ = QDateTime::currentDateTime();
    if (trades_.isEmpty()) {
        set_status(tr("Nothing is being paper traded. Pick a strategy in BUILD, MY STRATEGIES or LEARN and press PAPER TRADE."),
                   QStringLiteral("dim"));
        replay_->clear();
        show_replay(false);
        summary_->clear();
        update_rehearse_button();
        return;
    }
    int select = 0;
    for (int r = 0; r < trades_.size(); ++r)
        if (trades_[r].id == keep)
            select = r;
    table_->selectRow(select);
    run_next();
    update_rehearse_button();
}

void PaperPanel::run_next() {
    // The clock only limits which day is asked for (today's unfinished bar is no close); how far the prices really
    // reach is read from the bars received.
    const QDate expected = paper_last_closed_session(QDateTime::currentDateTime());
    while (!queue_.isEmpty()) {
        const int r = queue_.takeFirst();
        if (r < 0 || r >= trades_.size())
            continue;
        const AlgoPaperTrade& t = trades_[r];
        Result res;
        if (!t.problem.isEmpty()) {
            res.message = tr("Cannot be read: %1").arg(t.problem);
        } else {
            bt::BtSetup setup = learn_setup(t.strategy, t.symbol, 1, t.cost_preset);
            // A recent trade may have no bar yet since its start, or one, which no backtest runs. A short run from
            // before its start tells by its dates; with one bar it also gives the decision at that close, which
            // depends only on prices (the rules are warmed). With more, the trade is run again from its start. An
            // older trade gets a short run only once its own was refused for too few bars.
            const bool recent = t.started > expected.addDays(-kLeadDays);
            running_probe_ = (recent || lead_days_.contains(t.id)) && !enough_bars_.contains(t.id);
            setup.start = running_probe_ ? t.started.addDays(-lead_days_.value(t.id, kLeadDays)) : t.started;
            if (only_bar_.contains(t.id)) { // the last session alone: its refusal tells the day of the only bar
                setup.start = expected;
                setup.warmup_history = false;
            }
            setup.end = running_end_ = expected;
            setup.capital = t.capital;
            running_id_ = t.id;
            QJsonObject req = bt::build_backtest_request(setup);
            req.insert(QStringLiteral("refreshPrices"), true); // not a bar cached before today's close
            run_id_ = bt::BacktestingService::instance().execute(QStringLiteral("vectorbt"), QStringLiteral("replay"), req);
            set_status(tr("Computing %1 on %2…").arg(t.strategy.name, t.symbol), QStringLiteral("dim"));
            update_rehearse_button();
            return;
        }
        results_.insert(t.id, res);
        render_row(r);
        if (r == selected_row())
            show_selected();
    }
    set_status(paper_status(last_bars_, expected) + QLatin1Char(' ') +
                   tr("Recomputed whenever this tab is shown (after 10 minutes) or on REFRESH."),
               QStringLiteral("dim"));
    update_rehearse_button();
}

void PaperPanel::on_finished(quint64 run_id, const bt::BtOutcome& outcome) {
    if (rehearsal_run_id_ != 0 && run_id == rehearsal_run_id_) {
        on_rehearsed(outcome);
        return;
    }
    if (run_id == 0 || run_id != run_id_)
        return;
    run_id_ = 0;
    int row = 0;
    while (row < trades_.size() && trades_[row].id != running_id_)
        ++row;
    if (row == trades_.size()) {
        run_next();
        return;
    }
    const AlgoPaperTrade& t = trades_[row];
    Result res;
    if (outcome.ok()) {
        const QJsonObject rp = outcome.data.value(QStringLiteral("replay")).toObject();
        if (const QDate bar = paper_last_bar(rp); bar.isValid())
            last_bars_.insert(t.symbol, bar);
        const PaperStage stage = running_probe_ ? paper_stage(rp, t.started) : PaperStage::Running;
        if (running_probe_ && stage == PaperStage::Running) {
            enough_bars_.insert(t.id);
            queue_.prepend(row);
            run_next();
            return;
        }
        if (stage == PaperStage::Waiting) {
            res.waiting = true;
            res.message = tr("Waiting for its first close");
        } else {
            res.first_day = stage == PaperStage::FirstDay;
            res.data = outcome.data;
        }
    } else if (only_bar_.contains(t.id)) {
        const QDate bar = paper_only_bar(outcome.envelope, running_end_);
        if (bar.isValid())
            last_bars_.insert(t.symbol, bar);
        res.waiting = no_bar_.contains(t.id) || (bar.isValid() && bar < t.started);
        res.short_history = !res.waiting;
        if (res.waiting)
            res.message = tr("Waiting for its first close");
        else if (bar.isValid())
            res.message = tr("No decision at the close of %1: too little price history yet").arg(bar.toString(Qt::ISODate));
        else
            res.message = tr("No decision: too little price history yet");
    } else {
        const PaperRefusal refusal = paper_refusal(outcome.envelope);
        if (refusal.none_since(t.started))
            no_bar_.insert(t.id);
        if (refusal.bar.isValid())
            last_bars_.insert(t.symbol, refusal.bar);
        else if (refusal.bars == 0 && !last_bars_.contains(t.symbol))
            last_bars_.insert(t.symbol, QDate()); // the status line names it as not available
        res.waiting = no_bar_.contains(t.id);
        // Too few bars: a short run from further back gives the decision at the one bar, or the day the prices end.
        const int lead = lead_days_.value(t.id, running_probe_ ? kLeadDays : 0);
        const bool answered = res.waiting && last_bars_.value(t.symbol).isValid();
        if (refusal.too_few() && !answered && lead < kLongLeadDays) {
            lead_days_.insert(t.id, lead < kLeadDays ? kLeadDays : kLongLeadDays);
            enough_bars_.remove(t.id);
            queue_.prepend(row);
            run_next();
            return;
        }
        if (refusal.bars == 1 && !refusal.bar.isValid()) { // from this far back too: the symbol has no other bar
            only_bar_.insert(t.id);
            queue_.prepend(row);
            run_next();
            return;
        }
        if (res.waiting)
            res.message = tr("Waiting for its first close");
        else
            res.message = outcome.message.isEmpty() ? tr("The run failed.") : outcome.message;
    }
    results_.insert(t.id, res);
    render_row(row);
    if (row == selected_row())
        show_selected();
    run_next();
}

void PaperPanel::render_row(int r) {
    const AlgoPaperTrade& t = trades_[r];
    auto set = [&](int c, const QString& text, const QString& color = QString(), bool right = false) {
        auto* item = new QTableWidgetItem(text);
        if (!color.isEmpty())
            item->setForeground(QColor(color));
        if (right)
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table_->setItem(r, c, item);
    };
    set(kStrategy, t.strategy.name.isEmpty() ? tr("(unreadable)") : t.strategy.name);
    set(kSymbol, t.symbol);
    set(kSince, t.started.toString(Qt::ISODate));
    const auto it = results_.constFind(t.id);
    if (it == results_.constEnd()) {
        for (int c = kAccount; c < kCols; ++c)
            set(c, QStringLiteral("…"), ui::colors::TEXT_TERTIARY());
        return;
    }
    if (it->data.isEmpty()) {
        const bool untouched = it->waiting || it->short_history; // no error, and nothing can have filled yet
        if (untouched)
            set(kAccount, ui::formatting::number(t.capital, 2), QString(), true);
        else
            set(kAccount, QStringLiteral("—"), ui::colors::TEXT_TERTIARY());
        for (int c = kReturn; c < kNext; ++c)
            set(c, QStringLiteral("—"), ui::colors::TEXT_TERTIARY());
        set(kNext, it->message, untouched ? ui::colors::TEXT_SECONDARY() : ui::colors::NEGATIVE());
        table_->item(r, kNext)->setToolTip(it->message);
        return;
    }
    const QJsonObject& d = it->data;
    if (it->first_day) {
        // the decision at the last close, as if flat (it starts flat)
        QJsonObject rp = d.value(QStringLiteral("replay")).toObject();
        const auto last_only = [&rp](const QString& key) {
            const QJsonArray a = rp.value(key).toArray();
            rp.insert(key, a.isEmpty() ? QJsonArray{} : QJsonArray{a.last()});
        };
        last_only(QStringLiteral("entry"));
        last_only(QStringLiteral("exit"));
        rp.insert(QStringLiteral("position"), QJsonArray{0.0});
        set(kAccount, ui::formatting::number(t.capital, 2), QString(), true); // nothing has filled yet
        for (int c = kReturn; c < kNext; ++c)
            set(c, QStringLiteral("—"), ui::colors::TEXT_TERTIARY());
        set(kTrades, QStringLiteral("0"), QString(), true);
        const bool buy = paper_next_action(rp) == PaperNext::Buy;
        set(kNext, buy ? tr("BUY at the next open") : tr("Wait for the buy rules"), buy ? ui::colors::AMBER() : QString());
        table_->item(r, kNext)->setToolTip(tr("What the rules say at the close of %1, its first day.")
                                               .arg(paper_last_bar(rp).toString(Qt::ISODate)));
        return;
    }
    const double ret = number(d.value(QStringLiteral("performance")).toObject(), "totalReturn");
    const double hold = number(d.value(QStringLiteral("extendedStats")).toObject(), "buyAndHoldReturn");
    const auto sign_color = [](double v) {
        return !std::isfinite(v) || v == 0 ? QString() : (v > 0 ? ui::colors::POSITIVE() : ui::colors::NEGATIVE());
    };
    const QJsonObject rp = d.value(QStringLiteral("replay")).toObject();
    const PaperAccount account = paper_account(rp, t.capital);
    set(kAccount, ui::formatting::number(account.value, 2), sign_color(account.profit), true); // "—" when not known
    set(kReturn, signed_pct(ret), sign_color(ret), true);
    set(kHold, signed_pct(hold), sign_color(hold), true);
    set(kTrades, QString::number(d.value(QStringLiteral("tradeStats")).toObject().value(QStringLiteral("closedTrades")).toInt()),
        QString(), true);
    const double pos = account.shares;
    QString holding = QStringLiteral("—");
    if (std::isfinite(pos) && pos > 0) {
        const QJsonArray fills = rp.value(QStringLiteral("fills")).toArray();
        const QJsonArray dates = rp.value(QStringLiteral("dates")).toArray();
        QString since;
        for (const QJsonValue& f : fills)
            if (f.toObject().value(QStringLiteral("side")).toString() == QLatin1String("buy"))
                since = dates.at(f.toObject().value(QStringLiteral("bar")).toInt()).toString();
        holding = since.isEmpty() ? tr("%1 shares").arg(pos, 0, 'f', 2) : tr("%1 shares since %2").arg(pos, 0, 'f', 2).arg(since);
    }
    set(kHolding, holding);
    const PaperNext n = paper_next_action(rp);
    const QString next = n == PaperNext::Buy    ? tr("BUY at the next open")
                         : n == PaperNext::Sell ? tr("SELL at the next open")
                         : n == PaperNext::Hold ? tr("Hold")
                         : n == PaperNext::Wait ? tr("Wait for the buy rules")
                                                : QStringLiteral("—");
    set(kNext, next, n == PaperNext::Buy || n == PaperNext::Sell ? ui::colors::AMBER() : QString());
    table_->item(r, kNext)->setToolTip(tr("What the rules say at the close of %1. Stops act during the day and are not "
                                          "known in advance.")
                                           .arg(paper_last_bar(rp).toString(Qt::ISODate)));
}

void PaperPanel::show_selected() {
    cancel_rehearsal();
    const int r = selected_row();
    if (r < 0 || r >= trades_.size()) {
        replay_->clear();
        show_replay(false);
        summary_->clear();
        update_rehearse_button();
        return;
    }
    const AlgoPaperTrade& t = trades_[r];
    const auto it = results_.constFind(t.id);
    if (it == results_.constEnd() || it->data.isEmpty()) {
        replay_->clear();
        show_replay(false);
        if (it == results_.constEnd())
            summary_->setText(tr("Computing…"));
        else if (it->waiting)
            summary_->setText(tr("<b>%1</b> on %2: waiting for its first close. Its account holds the %3 it started with.")
                                  .arg(t.strategy.name.toHtmlEscaped(), t.symbol.toHtmlEscaped(),
                                       ui::formatting::number(t.capital, 2)));
        else if (it->short_history)
            summary_->setText(tr("<b>%1</b> on %2: %3 (one price bar; a run needs two). Its account holds the %4 it "
                                 "started with.")
                                  .arg(t.strategy.name.toHtmlEscaped(), t.symbol.toHtmlEscaped(),
                                       it->message.toHtmlEscaped(), ui::formatting::number(t.capital, 2)));
        else
            summary_->setText(it->message.toHtmlEscaped());
        update_rehearse_button();
        return;
    }
    const QJsonObject& d = it->data;
    if (it->first_day) {
        replay_->clear();
        show_replay(false);
        summary_->setText(tr("<b>%1</b> on %2: its first close is %3's. Nothing has filled yet: an order fills at the "
                             "next open, and the replay starts with the next session.")
                              .arg(t.strategy.name.toHtmlEscaped(), t.symbol.toHtmlEscaped(),
                                   paper_last_bar(d.value(QStringLiteral("replay")).toObject()).toString(Qt::ISODate)));
        update_rehearse_button();
        return;
    }
    const QJsonObject perf = d.value(QStringLiteral("performance")).toObject();
    const QJsonObject costs = d.value(QStringLiteral("costs")).toObject();
    QStringList parts;
    parts << tr("<b>%1</b> on %2 since %3").arg(t.strategy.name.toHtmlEscaped(), t.symbol.toHtmlEscaped(),
                                                 t.started.toString(Qt::ISODate));
    const PaperAccount account = paper_account(d.value(QStringLiteral("replay")).toObject(), t.capital);
    parts << tr("account %1 (started with %2, %3)")
                 .arg(ui::formatting::number(account.value, 2), ui::formatting::number(account.start, 2),
                      ui::formatting::signed_number(account.profit, 2));
    if (std::isfinite(account.cash))
        parts << tr("cash %1").arg(ui::formatting::number(account.cash, 2));
    if (std::isfinite(account.shares))
        parts << tr("%1 shares").arg(ui::formatting::number(account.shares, 2));
    parts << tr("return %1").arg(signed_pct(number(perf, "totalReturn")));
    parts << tr("buy and hold %1").arg(signed_pct(number(d.value(QStringLiteral("extendedStats")).toObject(), "buyAndHoldReturn")));
    const double dd = number(perf, "maxDrawdown");
    if (std::isfinite(dd))
        parts << tr("worst fall −%1%").arg(std::fabs(dd) * 100, 0, 'f', 1);
    const double cost = number(costs, "totalCosts");
    if (std::isfinite(cost))
        parts << tr("costs %1").arg(cost, 0, 'f', 0);
    summary_->setText(parts.join(QStringLiteral(" · ")));
    replay_->set_replay(d.value(QStringLiteral("replay")).toObject());
    replay_->go_to_last();
    show_replay(true);
    update_rehearse_button();
}

void PaperPanel::show_replay(bool on) {
    replay_->setVisible(on);
    fit_list();
}

bool PaperPanel::eventFilter(QObject* watched, QEvent* e) {
    if (watched == table_->viewport()) {
        if (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick) {
            list_held_ = true;
        } else if (list_held_ && (e->type() == QEvent::MouseButtonRelease || e->type() == QEvent::Hide)) {
            list_held_ = false;
            QTimer::singleShot(0, this, &PaperPanel::fit_list); // once the list has handled the release itself
        }
    }
    return QWidget::eventFilter(watched, e);
}

void PaperPanel::fit_list() {
    if (list_held_) { // rows moving under the pressed pointer would select another one: as it is until the release
        table_->setFixedHeight(table_->height());
        return;
    }
    if (replay_->isHidden()) {
        table_->setMinimumHeight(kListMin);
        table_->setMaximumHeight(kListMax);
        return;
    }
    const int rows = std::clamp(table_->rowCount(), 1, kListRows);
    table_->setFixedHeight(table_->horizontalHeader()->sizeHint().height() +
                           rows * table_->verticalHeader()->defaultSectionSize() + 2 * table_->frameWidth());
    if (const int r = selected_row(); r >= 0)
        if (const QTableWidgetItem* item = table_->item(r, kStrategy))
            table_->scrollToItem(item);
}

void PaperPanel::rehearse_selected() {
    update_rehearse_button();
    if (!rehearse_btn_->isEnabled())
        return;
    const AlgoPaperTrade& t = trades_[selected_row()];
    const PaperRehearsal year = paper_rehearsal(QDateTime::currentDateTime());
    bt::BtSetup setup = learn_setup(t.strategy, t.symbol, 1, t.cost_preset);
    setup.start = year.start;
    setup.end = year.end;
    setup.capital = t.capital;
    QJsonObject req = bt::build_backtest_request(setup);
    req.insert(QStringLiteral("refreshPrices"), true); // not a bar cached before today's close
    rehearsal_id_ = t.id;
    rehearsal_run_id_ =
        bt::BacktestingService::instance().execute(QStringLiteral("vectorbt"), QStringLiteral("replay"), req);
    update_rehearse_button();
    set_status(tr("Replaying the past year of %1 on %2…").arg(t.strategy.name, t.symbol), QStringLiteral("dim"));
}

void PaperPanel::on_rehearsed(const bt::BtOutcome& outcome) {
    rehearsal_run_id_ = 0;
    const int r = selected_row();
    if (r < 0 || r >= trades_.size() || trades_[r].id != rehearsal_id_) {
        update_rehearse_button();
        return;
    }
    if (!outcome.ok()) {
        set_status(outcome.message.isEmpty() ? tr("The replay did not run.") : outcome.message, QStringLiteral("neg"));
        update_rehearse_button();
        return;
    }
    const AlgoPaperTrade& t = trades_[r];
    const QJsonObject rp = outcome.data.value(QStringLiteral("replay")).toObject();
    const PaperAccount account = paper_account(rp, t.capital);
    const double hold = number(outcome.data.value(QStringLiteral("extendedStats")).toObject(), "buyAndHoldReturn");
    set_status(QString(), QStringLiteral("dim"));
    QString text = tr("<b>REHEARSAL, not paper results</b>: %1 on %2 over the past year. %3 would have become %4 "
                      "(buy and hold %5). Past prices say nothing certain about the next year.")
                       .arg(t.strategy.name.toHtmlEscaped(), t.symbol.toHtmlEscaped(),
                            ui::formatting::number(account.start, 2), ui::formatting::number(account.value, 2),
                            signed_pct(hold));
    if (const QString why = paper_no_fills(rp); !why.isEmpty())
        text += QStringLiteral("<br><b>%1</b>").arg(why.toHtmlEscaped());
    summary_->setText(text);
    replay_->set_replay(rp);
    show_replay(true);
    if (isVisible())
        replay_->play_from_start();
    update_rehearse_button();
}

/// Ends a rehearsal, running or shown, and takes its status line away.
void PaperPanel::cancel_rehearsal() {
    if (rehearsal_run_id_ != 0) {
        bt::BacktestingService::instance().cancel(rehearsal_run_id_);
        rehearsal_run_id_ = 0;
    }
    if (!rehearsal_id_.isEmpty()) {
        rehearsal_id_.clear();
        set_status(QString(), QStringLiteral("dim"));
    }
}

void PaperPanel::update_rehearse_button() {
    const int r = selected_row();
    rehearse_btn_->setEnabled(r >= 0 && r < trades_.size() && trades_[r].problem.isEmpty() && run_id_ == 0 &&
                              rehearsal_run_id_ == 0);
}

void PaperPanel::stop_selected() {
    const int r = selected_row();
    if (r < 0 || r >= trades_.size())
        return;
    const AlgoPaperTrade& t = trades_[r];
    const auto answer = QMessageBox::question(
        this, tr("Stop paper trading"),
        tr("Stop paper trading %1 on %2 (since %3)? Its record is removed; the saved strategy stays.")
            .arg(t.strategy.name, t.symbol, t.started.toString(Qt::ISODate)));
    if (answer == QMessageBox::Yes)
        AlgoTradingService::instance().stop_paper(t.id);
}

int PaperPanel::selected_row() const {
    const auto rows = table_->selectionModel() ? table_->selectionModel()->selectedRows() : QModelIndexList{};
    return rows.isEmpty() ? -1 : rows.first().row();
}

void PaperPanel::set_error(const QString& text) {
    error_->setText(text);
    error_->setVisible(!text.isEmpty());
}

void PaperPanel::set_status(const QString& text, const QString& tone) {
    status_->setText(text);
    status_->setStyleSheet(algo_style::text(tone));
    status_->setVisible(!text.isEmpty());
}

} // namespace finterm::screens
