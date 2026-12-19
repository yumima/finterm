// src/screens/algo_trading/LabView.cpp
#include "screens/algo_trading/LabView.h"

#include "screens/algo_trading/AlgoStyle.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "services/backtesting/BacktestRunProtocol.h"
#include "services/backtesting/BacktestingService.h"
#include "services/backtesting/BacktestingTypes.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InputMemory.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QComboBox>
#include <QDate>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <cmath>

namespace finterm::screens {

using namespace finterm::services::algo;
namespace bt = finterm::services::backtest;
using ui::TimeSeriesChart;

namespace {

const QString kOtherMarkets = QStringLiteral("SPY QQQ IWM DIA EFA");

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

/// A lab value {label, value, decimals, unit} as text: numbers to their decimals, "%" glued on, other units
/// after a space; strings as given; null as a dash.
QString value_text(const QJsonObject& v) {
    const QJsonValue x = v.value(QStringLiteral("value"));
    const QString unit = v.value(QStringLiteral("unit")).toString();
    if (x.isString())
        return x.toString();
    if (!x.isDouble() || !std::isfinite(x.toDouble()))
        return QStringLiteral("—");
    const double d = x.toDouble();
    const int dec = v.value(QStringLiteral("decimals")).toInt(2);
    QString s = QString::number(d, 'f', dec);
    if (unit == QLatin1String("points") && d > 0)
        s.prepend(QLatin1Char('+'));
    if (unit.isEmpty() && dec == 0 && std::fabs(d) >= 1000)
        s = QLocale(QLocale::English).toString(d, 'f', 0);
    if (unit.startsWith(QLatin1Char('%'))) // "12.5%", "98% of random"
        return s + unit;
    return unit.isEmpty() ? s : s + QLatin1Char(' ') + unit;
}

/// "2019-03-26" / "2019-03-26 14:30" as epoch ms, the bar's wall time read as UTC (as the replay does).
double date_ms(const QString& s) {
    const QDate d = QDate::fromString(s.left(10), Qt::ISODate);
    if (!d.isValid())
        return std::numeric_limits<double>::quiet_NaN();
    const QTime t = s.size() > 10 ? QTime::fromString(s.mid(11, 5), QStringLiteral("HH:mm")) : QTime(0, 0);
    return double(QDateTime(d, t.isValid() ? t : QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch());
}

} // namespace

bt::BtSetup learn_setup(const AlgoStrategy& s, const QString& symbol, int years, const QString& cost_preset) {
    bt::BtSetup setup;
    setup.engine = QStringLiteral("vectorbt");
    setup.symbols = {symbol};
    setup.end = QDate::currentDate();
    setup.start = setup.end.addYears(-years);
    setup.interval = s.timeframe.isEmpty() ? QStringLiteral("1d") : s.timeframe;
    setup.cost_preset = cost_preset;
    setup.stop_loss_pct = s.stop_loss;
    setup.take_profit_pct = s.take_profit;
    setup.trailing_stop_pct = s.trailing_stop;
    setup.strategy_id = QLatin1String(bt::kRulesStrategyId);
    setup.strategy_name = s.name;
    setup.strategy_params = QJsonObject{{QStringLiteral("rules"), algo_rule_set(s)}};
    setup.warmup_history = true; // the rules can act from the first day shown
    return setup;
}

LabView::LabView(QWidget* parent) : QWidget(parent) {
    build_ui();
    connect(&bt::BacktestingService::instance(), &bt::BacktestingService::run_finished, this, &LabView::on_finished);
    connect(&bt::BacktestingService::instance(), &bt::BacktestingService::run_progress, this,
            [this](quint64 id, const bt::BtProgress& p) {
                if (id == run_id_ && !p.message.isEmpty())
                    set_status(p.message, QStringLiteral("dim"));
            });
    connect(&AlgoTradingService::instance(), &AlgoTradingService::strategies_loaded, this,
            [this](const QVector<AlgoStrategy>& list) {
                saved_ = list;
                fill_strategies();
            });
    AlgoTradingService::instance().list_strategies();
}

LabView::~LabView() {
    cancel_run();
}

void LabView::build_ui() {
    setStyleSheet(algo_style::inputs());
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(16, 12, 16, 12);
    v->setSpacing(8);

    title_ = new QLabel(this);
    title_->setStyleSheet(algo_style::section());
    v->addWidget(title_);
    goal_ = para(this);
    v->addWidget(goal_);

    question_ = para(this);
    question_->setStyleSheet(algo_style::text() + QStringLiteral("font-weight:bold;"));
    v->addWidget(question_);
    choices_host_ = new QWidget(this);
    choices_layout_ = new QVBoxLayout(choices_host_);
    choices_layout_->setContentsMargins(8, 0, 0, 0);
    choices_layout_->setSpacing(2);
    choices_ = new QButtonGroup(this);
    connect(choices_, &QButtonGroup::buttonClicked, this, [this]() { update_check_button(); });
    v->addWidget(choices_host_);

    auto* inputs = new QHBoxLayout;
    inputs->setSpacing(8);
    strategy_row_ = new QWidget(this);
    auto* sr = new QHBoxLayout(strategy_row_);
    sr->setContentsMargins(0, 0, 0, 0);
    sr->setSpacing(8);
    sr->addWidget(caption(tr("STRATEGY"), strategy_row_));
    strategy_ = new QComboBox(strategy_row_);
    strategy_->setMinimumWidth(220);
    strategy_->setToolTip(tr("The lessons, then your own strategies from MY STRATEGIES"));
    sr->addWidget(strategy_);
    inputs->addWidget(strategy_row_);
    // One box per input (caption + field), so a lab shows only the inputs it reads.
    auto boxed = [this, inputs](const QString& name, QWidget* field) {
        auto* box = new QWidget(this);
        auto* h = new QHBoxLayout(box);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(8);
        h->addWidget(caption(name, box));
        field->setParent(box);
        h->addWidget(field);
        inputs->addWidget(box);
        return box;
    };
    symbol_ = new QLineEdit(QStringLiteral("SPY"));
    symbol_->setFixedWidth(110);
    symbol_->setToolTip(tr("Any symbol with daily prices (SPY, AAPL, BTC-USD…)"));
    symbol_box_ = boxed(tr("SYMBOL"), symbol_);
    years_ = new QSpinBox;
    years_->setRange(2, 25);
    years_->setValue(5);
    years_->setToolTip(tr("Years of history up to today"));
    years_box_ = boxed(tr("YEARS"), years_);
    costs_ = new QComboBox;
    costs_->addItem(tr("Retail broker"), QStringLiteral("us_equity_retail"));
    costs_->addItem(tr("Per-share broker"), QStringLiteral("us_equity_ibkr_fixed"));
    costs_->addItem(tr("None"), QStringLiteral("none"));
    costs_->setToolTip(tr("What each fill pays"));
    costs_box_ = boxed(tr("COSTS"), costs_);
    check_btn_ = new QPushButton(tr("CHECK"), this);
    check_btn_->setStyleSheet(algo_style::primary_button(ui::colors::AMBER()));
    check_btn_->setCursor(Qt::PointingHandCursor);
    connect(check_btn_, &QPushButton::clicked, this, &LabView::run_check);
    connect(symbol_, &QLineEdit::returnPressed, this, [this]() {
        if (check_btn_->isEnabled())
            run_check();
    });
    inputs->addWidget(check_btn_);
    inputs->addStretch(1);
    v->addLayout(inputs);

    others_row_ = new QWidget(this);
    auto* orow = new QHBoxLayout(others_row_);
    orow->setContentsMargins(0, 0, 0, 0);
    orow->setSpacing(8);
    orow->addWidget(caption(tr("OTHER MARKETS"), others_row_));
    others_ = new QLineEdit(kOtherMarkets, others_row_);
    others_->setMinimumWidth(260);
    others_->setToolTip(tr("Symbols the strategy must also make money on, separated by spaces (up to 6)"));
    orow->addWidget(others_);
    orow->addStretch(1);
    v->addWidget(others_row_);

    status_ = para(this, QStringLiteral("dim"));
    v->addWidget(status_);
    verdict_ = new QLabel(this);
    verdict_->setWordWrap(true);
    verdict_->setTextFormat(Qt::RichText);
    v->addWidget(verdict_);
    values_ = new QLabel(this);
    values_->setTextFormat(Qt::RichText);
    values_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    values_->setStyleSheet(algo_style::text());
    v->addWidget(values_);
    checklist_ = new QLabel(this);
    checklist_->setWordWrap(true);
    checklist_->setTextFormat(Qt::RichText);
    checklist_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    checklist_->setStyleSheet(algo_style::text());
    v->addWidget(checklist_);
    explain_ = para(this);
    v->addWidget(explain_);

    chart_ = new TimeSeriesChart(this);
    chart_->set_show_mode_buttons(false);
    chart_->set_zoom_enabled(false);
    chart_->setMinimumHeight(340);
    v->addWidget(chart_, 1);
    table_title_ = caption(QString(), this);
    v->addWidget(table_title_);
    table_ = new QTableWidget(this);
    table_->setStyleSheet(algo_style::table());
    table_->verticalHeader()->setVisible(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    table_->setWordWrap(false);
    table_->verticalHeader()->setDefaultSectionSize(table_->fontMetrics().height() + 10);
    v->addWidget(table_);
    v->addStretch(0);

    memory_ = new ui::InputMemory(QStringLiteral("algo"), QStringLiteral("lab"), this);
    memory_->track(QStringLiteral("symbol"), symbol_);
    memory_->track(QStringLiteral("years"), years_);
    memory_->track(QStringLiteral("costs"), costs_);
    memory_->track(QStringLiteral("others"), others_);
    memory_->restore();
    clear_result();
}

void LabView::set_lessons(const QVector<AlgoTemplate>& lessons) {
    lessons_ = lessons;
    fill_strategies();
}

void LabView::fill_strategies() {
    const QString keep = strategy_->currentData().toString();
    QSignalBlocker block(strategy_);
    strategy_->clear();
    for (const AlgoTemplate& t : lessons_)
        strategy_->addItem(t.strategy.name, QStringLiteral("lesson:%1").arg(t.id));
    if (!saved_.isEmpty())
        strategy_->insertSeparator(strategy_->count());
    for (const AlgoStrategy& s : saved_)
        strategy_->addItem(s.name, QStringLiteral("mine:%1").arg(s.id));
    int at = strategy_->findData(keep);
    if (at < 0)
        at = strategy_->findData(QStringLiteral("lesson:%1").arg(lab_.value(QStringLiteral("strategy")).toString()));
    strategy_->setCurrentIndex(std::max(0, at));
}

const AlgoStrategy* LabView::chosen_strategy() const {
    if (strategy_row_->isHidden()) // the lab reads no rules (hold-out builds its own): any lesson carries the run
        return lessons_.isEmpty() ? nullptr : &lessons_.first().strategy;
    const QString key = strategy_->currentData().toString();
    if (key.startsWith(QLatin1String("lesson:"))) {
        for (const AlgoTemplate& t : lessons_)
            if (key.mid(7) == t.id)
                return &t.strategy;
    } else if (key.startsWith(QLatin1String("mine:"))) {
        for (const AlgoStrategy& s : saved_)
            if (key.mid(5) == s.id)
                return &s;
    }
    return lessons_.isEmpty() ? nullptr : &lessons_.first().strategy;
}

void LabView::set_lab(const QJsonObject& lab) {
    cancel_run();
    lab_ = lab;
    title_->setText(lab.value(QStringLiteral("title")).toString().toUpper());
    goal_->setText(lab.value(QStringLiteral("goal")).toString());
    const QString q = lab.value(QStringLiteral("question")).toString();
    question_->setText(q.isEmpty() ? QString() : tr("Predict first: %1").arg(q));
    question_->setVisible(!q.isEmpty());

    for (QAbstractButton* b : choices_->buttons()) {
        choices_->removeButton(b);
        b->deleteLater();
    }
    for (const QJsonValue& cv : lab.value(QStringLiteral("choices")).toArray()) {
        const QJsonObject c = cv.toObject();
        auto* rb = new QRadioButton(c.value(QStringLiteral("text")).toString(), choices_host_);
        rb->setProperty("choice", c.value(QStringLiteral("id")).toString());
        rb->setStyleSheet(algo_style::text());
        rb->setCursor(Qt::PointingHandCursor);
        choices_->addButton(rb);
        choices_layout_->addWidget(rb);
    }
    choices_host_->setVisible(!choices_->buttons().isEmpty());

    QStringList inputs;
    for (const QJsonValue& iv : lab.value(QStringLiteral("inputs")).toArray())
        inputs << iv.toString();
    strategy_row_->setVisible(inputs.contains(QLatin1String("strategy")));
    symbol_box_->setVisible(inputs.contains(QLatin1String("symbol")));
    years_box_->setVisible(inputs.contains(QLatin1String("years")));
    costs_box_->setVisible(inputs.contains(QLatin1String("costs")));
    others_row_->setVisible(inputs.contains(QLatin1String("others")));
    if (!strategy_row_->isHidden()) {
        const int at =
            strategy_->findData(QStringLiteral("lesson:%1").arg(lab.value(QStringLiteral("strategy")).toString()));
        if (at >= 0)
            strategy_->setCurrentIndex(at);
    }
    check_btn_->setText(choices_->buttons().isEmpty() ? tr("RUN CHECKS") : tr("CHECK"));
    clear_result();
    update_check_button();
}

void LabView::update_check_button() {
    const bool needs_choice = !choices_->buttons().isEmpty();
    const bool ready = run_id_ == 0 && (!needs_choice || choices_->checkedButton() != nullptr);
    check_btn_->setEnabled(ready);
    if (run_id_ == 0)
        set_status(needs_choice && !choices_->checkedButton() ? tr("Pick an answer, then CHECK runs the experiment.")
                                                              : QString(),
                   QStringLiteral("dim"));
}

void LabView::clear_result() {
    verdict_->clear();
    values_->clear();
    explain_->clear();
    checklist_->clear();
    checklist_->hide();
    chart_->clear();
    chart_->hide();
    table_->clear();
    table_->setRowCount(0);
    table_->hide();
    table_title_->hide();
}

void LabView::cancel_run() {
    if (run_id_ != 0) {
        bt::BacktestingService::instance().cancel(run_id_);
        run_id_ = 0;
    }
    if (check_btn_)
        update_check_button();
}

void LabView::run_check() {
    if (lab_.isEmpty() || run_id_ != 0)
        return;
    const AlgoStrategy* s = chosen_strategy();
    // A lab that does not read the symbol (the factor lab ranks its own stocks) still sends a valid request.
    const QString symbol = symbol_box_->isHidden() ? QStringLiteral("SPY") : symbol_->text().trimmed().toUpper();
    if (!s || symbol.isEmpty()) {
        set_status(s ? tr("Type a symbol first.") : tr("No strategy to run."), QStringLiteral("neg"));
        return;
    }
    if (const QString p = algo_timeframe_problem(s->timeframe); !p.isEmpty()) {
        set_status(p, QStringLiteral("neg"));
        return;
    }
    QJsonObject req = bt::build_backtest_request(learn_setup(*s, symbol, years_->value(), costs_->currentData().toString()));
    const QString id = lab_.value(QStringLiteral("id")).toString();
    req.insert(QStringLiteral("lab"), id);
    if (!others_row_->isHidden()) {
        QJsonArray others;
        for (const QString& o : others_->text().split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts))
            others.append(o.toUpper());
        if (!others.isEmpty()) // blank: the engine's default markets
            req.insert(QStringLiteral("otherSymbols"), others);
    }
    asked_choice_ = choices_->checkedButton() ? choices_->checkedButton()->property("choice").toString() : QString();
    clear_result();
    run_id_ = bt::BacktestingService::instance().execute(QStringLiteral("vectorbt"), QStringLiteral("lab"), req);
    check_btn_->setEnabled(false);
    set_status(symbol_box_->isHidden() ? tr("Running the experiment…") : tr("Running the experiment on %1…").arg(symbol),
               QStringLiteral("dim"));
}

void LabView::on_finished(quint64 run_id, const bt::BtOutcome& outcome) {
    if (run_id == 0 || run_id != run_id_)
        return;
    run_id_ = 0;
    update_check_button();
    if (!outcome.ok()) {
        set_status(outcome.message.isEmpty() ? tr("The lab did not run.") : outcome.message, QStringLiteral("neg"));
        return;
    }
    show_result(outcome.data);
}

void LabView::show_result(const QJsonObject& d) {
    set_status(tr("%1 · %2").arg(d.value(QStringLiteral("symbol")).toString(), d.value(QStringLiteral("period")).toString()),
               QStringLiteral("dim"));
    const QString answer = d.value(QStringLiteral("answer")).toString();
    if (!answer.isEmpty() && !asked_choice_.isEmpty()) {
        const bool right = answer == asked_choice_;
        verdict_->setText(QStringLiteral("<span style=\"color:%1;font-weight:bold\">%2</span> %3")
                              .arg(right ? ui::colors::POSITIVE() : ui::colors::NEGATIVE(),
                                   right ? tr("✓ Right.") : tr("✗ Not this time."),
                                   tr("The answer: %1.").arg(d.value(QStringLiteral("answerText")).toString().toHtmlEscaped())));
    }

    QString rows;
    for (const QJsonValue& vv : d.value(QStringLiteral("values")).toArray()) {
        const QJsonObject v = vv.toObject();
        rows += QStringLiteral("<tr><td style=\"color:%1;padding-right:18px\">%2</td><td align=\"right\">%3</td></tr>")
                    .arg(ui::colors::TEXT_SECONDARY(), v.value(QStringLiteral("label")).toString().toHtmlEscaped(),
                         value_text(v).toHtmlEscaped());
    }
    values_->setText(rows.isEmpty() ? QString() : QStringLiteral("<table cellspacing=\"2\">%1</table>").arg(rows));

    const QJsonArray checks = d.value(QStringLiteral("checklist")).toArray();
    if (!checks.isEmpty()) {
        QString html;
        for (const QJsonValue& cv : checks) {
            const QJsonObject c = cv.toObject();
            const bool ok = c.value(QStringLiteral("passed")).toBool();
            html += QStringLiteral("<p style=\"margin:2px 0\"><span style=\"color:%1\">%2</span> <b>%3</b><br>"
                                   "<span style=\"color:%4\">&nbsp;&nbsp;&nbsp;%5</span></p>")
                        .arg(ok ? ui::colors::POSITIVE() : ui::colors::NEGATIVE(), ok ? QStringLiteral("✓") : QStringLiteral("✗"),
                             c.value(QStringLiteral("item")).toString().toHtmlEscaped(), ui::colors::TEXT_SECONDARY(),
                             c.value(QStringLiteral("detail")).toString().toHtmlEscaped());
        }
        checklist_->setText(html);
        checklist_->show();
    }
    explain_->setText(d.value(QStringLiteral("explain")).toString());

    const QJsonObject c = d.value(QStringLiteral("chart")).toObject();
    if (!c.isEmpty()) {
        const bool dates = c.value(QStringLiteral("x")).toString() == QLatin1String("date");
        chart_->clear();
        chart_->set_x_is_time(dates);
        chart_->set_utc(true);
        chart_->set_title(c.value(QStringLiteral("title")).toString());
        chart_->set_export_name(c.value(QStringLiteral("title")).toString());
        const bool percent = c.value(QStringLiteral("yUnit")).toString() == QLatin1String("%");
        chart_->set_value_formatter(TimeSeriesChart::Axis::Left, [percent](double y) {
            return percent ? QStringLiteral("%1%").arg(y, 0, 'f', 1)
                           : QLocale(QLocale::English).toString(y, 'f', std::fabs(y) >= 100 ? 0 : 2);
        });
        if (dates) { // the chart keeps formatters across clear(): drop the number axis's from an earlier lab
            chart_->set_time_formatter({});
            chart_->set_tick_time_formatter({});
        } else {
            const QString x_label = c.value(QStringLiteral("xLabel")).toString();
            chart_->set_time_formatter([x_label](double x) { return QStringLiteral("%1 %2").arg(x_label).arg(x, 0, 'f', 1); });
            chart_->set_tick_time_formatter([](double x) { return QString::number(x, 'f', 0); });
        }
        int shown = 0;
        for (const QJsonValue& sv : c.value(QStringLiteral("series")).toArray()) {
            const QJsonObject s = sv.toObject();
            const QJsonArray xs = s.value(QStringLiteral("x")).toArray(), ys = s.value(QStringLiteral("y")).toArray();
            TimeSeriesChart::SeriesSpec spec;
            spec.name = s.value(QStringLiteral("name")).toString();
            spec.dashed = s.value(QStringLiteral("dashed")).toBool();
            spec.rebase = false;
            for (qsizetype i = 0; i < std::min(xs.size(), ys.size()); ++i) {
                const double x = dates ? date_ms(xs.at(i).toString()) : xs.at(i).toDouble();
                if (!std::isfinite(x))
                    continue;
                spec.xs.append(x);
                spec.ys.append(ys.at(i).isDouble() ? ys.at(i).toDouble() : std::nan(""));
            }
            if (spec.xs.size() > 1) {
                chart_->add_series(spec);
                ++shown;
            }
        }
        for (const QJsonValue& hv : c.value(QStringLiteral("hlines")).toArray()) {
            const QJsonObject h = hv.toObject();
            chart_->add_hline(h.value(QStringLiteral("y")).toDouble(), h.value(QStringLiteral("label")).toString(),
                              TimeSeriesChart::ColorRole::Info);
        }
        chart_->set_show_legend(shown > 1);
        chart_->setVisible(shown > 0);
    }

    const QJsonObject t = d.value(QStringLiteral("table")).toObject();
    if (!t.isEmpty()) {
        QStringList cols;
        for (const QJsonValue& cv : t.value(QStringLiteral("columns")).toArray())
            cols << cv.toString();
        const QJsonArray rows_arr = t.value(QStringLiteral("rows")).toArray();
        table_->setColumnCount(int(cols.size()));
        table_->setHorizontalHeaderLabels(cols);
        table_->setRowCount(int(rows_arr.size()));
        for (int r = 0; r < rows_arr.size(); ++r) {
            const QJsonArray row = rows_arr.at(r).toArray();
            for (int k = 0; k < row.size() && k < cols.size(); ++k) {
                const QJsonValue x = row.at(k);
                auto* item = new QTableWidgetItem(x.isDouble() ? QString::number(x.toDouble(), 'g', 6) : x.toString());
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                table_->setItem(r, k, item);
            }
        }
        int h = table_->horizontalHeader()->sizeHint().height();
        for (int r = 0; r < table_->rowCount(); ++r)
            h += table_->rowHeight(r);
        table_->setFixedHeight(h + 2 * table_->frameWidth() + 2);
        table_title_->setText(t.value(QStringLiteral("title")).toString().toUpper());
        table_title_->show();
        table_->show();
    }
}

void LabView::set_status(const QString& text, const QString& tone) {
    status_->setText(text);
    status_->setStyleSheet(algo_style::text(tone));
    status_->setVisible(!text.isEmpty());
}

} // namespace finterm::screens
