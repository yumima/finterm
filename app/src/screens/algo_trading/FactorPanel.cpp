// src/screens/algo_trading/FactorPanel.cpp
#include "screens/algo_trading/FactorPanel.h"

#include "core/logging/Logger.h"
#include "screens/algo_trading/AlgoStyle.h"
#include "screens/algo_trading/FactorWords.h"
#include "screens/algo_trading/RuleEditor.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/LocaleFormat.h"
#include "ui/theme/Theme.h"

#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSpinBox>
#include <QTextEdit>
#include <QTimeZone>
#include <QVBoxLayout>

#include <cmath>
#include <utility>

namespace finterm::screens {

using namespace finterm::services::algo;

namespace {

QLabel* caption(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setStyleSheet(algo_style::label());
    return l;
}

QString pct(double v, int decimals = 1) {
    return std::isfinite(v) ? QStringLiteral("%1%2%").arg(v >= 0 ? "+" : "").arg(v * 100.0, 0, 'f', decimals)
                            : QStringLiteral("—");
}

/// Chart x of a row's "date": UTC midnight in epoch ms.
double day_x(const QJsonObject& row) {
    const QDateTime d(QDate::fromString(row.value("date").toString(), Qt::ISODate), QTime(0, 0), QTimeZone::UTC);
    return double(d.toMSecsSinceEpoch());
}

} // namespace

FactorPanel::FactorPanel(QWidget* parent) : QWidget(parent) {
    build_ui();
    auto& svc = AlgoTradingService::instance();
    connect(&svc, &AlgoTradingService::factor_result, this, &FactorPanel::on_result);
    connect(&svc, &AlgoTradingService::error_occurred, this, [this](const QString& context, const QString& msg) {
        if (context != QLatin1String("factor") || !running_)
            return;
        running_ = false;
        run_btn_->setEnabled(true);
        set_status(tr("Not measured: %1").arg(msg), QStringLiteral("neg"));
    });
}

void FactorPanel::build_ui() {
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
    preset_combo_->addItem(tr("— a known factor —"));
    for (const FactorPreset& p : factor_presets())
        preset_combo_->addItem(p.name);
    preset_row->addWidget(preset_combo_);
    preset_row->addStretch(1);
    left->addLayout(preset_row);
    left->addWidget(caption(tr("RANK THE STOCKS BY"), content));
    factor_ = new RuleSeriesEditor(content);
    factor_->setToolTip(tr("A reading that means the same on any stock: RSI, rate of change, %B, band width…"));
    left->addWidget(factor_);
    auto* dir_row = new QHBoxLayout;
    direction_combo_ = new QComboBox(content);
    direction_combo_->addItem(tr("highest first"), QStringLiteral("high"));
    direction_combo_->addItem(tr("lowest first"), QStringLiteral("low"));
    direction_combo_->setToolTip(tr("Which end of the ranking the factor says should do best"));
    dir_row->addWidget(direction_combo_);
    dir_row->addStretch(1);
    left->addLayout(dir_row);
    idea_ = new QLabel(content);
    idea_->setWordWrap(true);
    idea_->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    left->addWidget(idea_);
    auto* how = new QLabel(
        tr("Every period the stocks are ranked by the factor on that day's close and cut into equal groups; "
           "each group's return over the next period is recorded. A factor that works steps up from the "
           "bottom group to the top. The IC is the rank correlation of factor and next return, one per "
           "period: its t-statistic under 2 means the ranking is indistinguishable from chance. The stocks are "
           "the most traded of your list in the year before the test starts, chosen from prices before its "
           "first day."),
        content);
    how->setWordWrap(true);
    how->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    left->addWidget(how);
    left->addStretch(1);
    cols->addLayout(left, 3);

    auto* right = new QVBoxLayout;
    right->setSpacing(6);
    right->addWidget(caption(tr("UNIVERSE"), content));
    symbols_edit_ = new QTextEdit(content);
    symbols_edit_->setAcceptRichText(false);
    symbols_edit_->setFixedHeight(90);
    symbols_edit_->setPlaceholderText(tr("At least 10 symbols (comma or one per line)"));
    QList<std::pair<QString, QStringList>> lists{{tr("LARGE CAPS 100"), largecap_symbols()},
                                                 {tr("MEGA CAPS"), megacap_symbols()}};
    QFile universes(QStringLiteral(":/algo/qlib_universes.json"));
    const QByteArray json = universes.open(QIODevice::ReadOnly) ? universes.readAll() : QByteArray();
    const QStringList us_large = factor_universe(json, QStringLiteral("us_large"));
    if (us_large.isEmpty())
        LOG_WARN("AlgoTrading", "us_large list missing from qlib_universes.json: FACTORS starts with the large caps");
    else
        lists.prepend({tr("US LARGE %1").arg(us_large.size()), us_large});
    symbols_edit_->setPlainText(lists.first().second.join(QStringLiteral(", ")));
    right->addWidget(symbols_edit_);
    auto* quick = new QHBoxLayout;
    quick->setSpacing(6);
    for (const auto& [label, list] : std::as_const(lists)) {
        auto* b = new QPushButton(label, content);
        b->setStyleSheet(algo_style::ghost_button());
        b->setCursor(Qt::PointingHandCursor);
        const QStringList syms = list;
        connect(b, &QPushButton::clicked, this,
                [this, syms]() { symbols_edit_->setPlainText(syms.join(QStringLiteral(", "))); });
        quick->addWidget(b);
    }
    quick->addStretch(1);
    right->addLayout(quick);
    auto* opts = new QHBoxLayout;
    opts->setSpacing(12);
    auto* hcol = new QVBoxLayout;
    hcol->addWidget(caption(tr("PERIOD"), content));
    horizon_combo_ = new QComboBox(content);
    horizon_combo_->addItem(tr("week (5 bars)"), 5);
    horizon_combo_->addItem(tr("month (21 bars)"), 21);
    horizon_combo_->addItem(tr("quarter (63 bars)"), 63);
    horizon_combo_->setCurrentIndex(1);
    horizon_combo_->setToolTip(tr("How long each ranking is held before the next"));
    hcol->addWidget(horizon_combo_);
    auto* ycol = new QVBoxLayout;
    ycol->addWidget(caption(tr("YEARS"), content));
    years_spin_ = new QSpinBox(content);
    years_spin_->setRange(2, 25);
    years_spin_->setValue(10);
    ycol->addWidget(years_spin_);
    auto* gcol = new QVBoxLayout;
    gcol->addWidget(caption(tr("GROUPS"), content));
    groups_spin_ = new QSpinBox(content);
    groups_spin_->setRange(2, 10);
    groups_spin_->setValue(5);
    gcol->addWidget(groups_spin_);
    auto* ccol = new QVBoxLayout;
    ccol->addWidget(caption(tr("STOCKS CHOSEN"), content));
    choose_spin_ = new QSpinBox(content);
    choose_spin_->setRange(10, 500);
    choose_spin_->setValue(50);
    choose_spin_->setToolTip(tr("The most traded stocks of the list in the year before the test starts"));
    ccol->addWidget(choose_spin_);
    opts->addLayout(hcol);
    opts->addLayout(ycol);
    opts->addLayout(gcol);
    opts->addLayout(ccol);
    opts->addStretch(1);
    right->addLayout(opts);
    right->addStretch(1);
    cols->addLayout(right, 2);
    v->addLayout(cols);

    auto* run_row = new QHBoxLayout;
    run_btn_ = new QPushButton(tr("MEASURE"), content);
    run_btn_->setStyleSheet(algo_style::primary_button(ui::colors::AMBER()));
    run_btn_->setCursor(Qt::PointingHandCursor);
    run_row->addWidget(run_btn_);
    status_ = new QLabel(content);
    status_->setWordWrap(true);
    status_->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    run_row->addWidget(status_, 1);
    v->addLayout(run_row);

    verdict_ = new QLabel(content);
    verdict_->setWordWrap(true);
    v->addWidget(verdict_);
    stats_ = new QLabel(content);
    stats_->setWordWrap(true);
    stats_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    stats_->setStyleSheet(algo_style::text());
    v->addWidget(stats_);

    auto* charts = new QHBoxLayout;
    charts->setSpacing(16);
    auto* gbox = new QVBoxLayout;
    gbox->addWidget(caption(tr("NEXT-PERIOD RETURN BY GROUP, A YEAR (1 = BOTTOM OF THE RANKING)"), content));
    groups_chart_ = new ui::BarChart(content);
    groups_chart_->set_signed_colors(true);
    groups_chart_->set_show_values(true);
    groups_chart_->set_value_formatter([](double x) { return pct(x); });
    groups_chart_->setMinimumHeight(240);
    gbox->addWidget(groups_chart_);
    auto* sbox = new QVBoxLayout;
    sbox->addWidget(caption(tr("TOP GROUP MINUS BOTTOM GROUP, COMPOUNDED"), content));
    spread_chart_ = new ui::TimeSeriesChart(content);
    spread_chart_->set_utc(true);
    spread_chart_->set_crosshair_enabled(true);
    spread_chart_->set_transparent_background(true);
    spread_chart_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double x) { return pct(x, 0); });
    spread_chart_->setMinimumHeight(240);
    sbox->addWidget(spread_chart_);
    charts->addLayout(gbox, 1);
    charts->addLayout(sbox, 1);
    v->addLayout(charts);
    v->addWidget(caption(tr("10,000 INVESTED IN THE TOP OF THE RANKING, AFTER COSTS: STOCKS KNOWN AT THE START, "
                            "TODAY'S LIST, SPY"),
                         content));
    invest_chosen_ = new QLabel(content);
    invest_beside_ = new QLabel(content);
    invest_missing_ = new QLabel(content);
    for (QLabel* l : {invest_chosen_, invest_beside_, invest_missing_}) {
        l->setWordWrap(true);
        l->setStyleSheet(algo_style::text(l == invest_missing_ ? QStringLiteral("dim") : QString()));
        v->addWidget(l);
    }
    invest_ = new QLabel(content);
    invest_->setWordWrap(true);
    invest_->setStyleSheet(algo_style::text());
    v->addWidget(invest_);
    invest_chart_ = new ui::TimeSeriesChart(content);
    invest_chart_->set_utc(true);
    invest_chart_->set_crosshair_enabled(true);
    invest_chart_->set_transparent_background(true);
    invest_chart_->set_show_legend(true);
    invest_chart_->set_value_formatter(ui::TimeSeriesChart::Axis::Left,
                                       [](double x) { return ui::formatting::number(x, 0); });
    invest_chart_->setMinimumHeight(240);
    v->addWidget(invest_chart_);
    notes_ = new QLabel(content);
    notes_->setWordWrap(true);
    notes_->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    v->addWidget(notes_);
    v->addStretch(1);
    scroll->setWidget(content);

    connect(preset_combo_, &QComboBox::activated, this, [this](int i) {
        const auto presets = factor_presets();
        if (i < 1 || i - 1 >= presets.size())
            return;
        const FactorPreset& p = presets.at(i - 1);
        factor_->set_series(p.indicator, p.params, p.field);
        direction_combo_->setCurrentIndex(p.higher_first ? 0 : 1);
        idea_->setText(p.note);
    });
    connect(factor_, &RuleSeriesEditor::changed, this, [this]() { idea_->clear(); });
    run_btn_->setObjectName(QStringLiteral("quantRunButton")); // QUANT LAB's Ctrl+Enter presses it
    connect(run_btn_, &QPushButton::clicked, this, &FactorPanel::on_run);
    const FactorPreset first = factor_presets().first();
    factor_->set_series(first.indicator, first.params, first.field);
    idea_->setText(first.note);
}

void FactorPanel::on_run() {
    QStringList symbols;
    for (const QString& t :
         symbols_edit_->toPlainText().split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts)) {
        const QString s = t.trimmed().toUpper();
        if (!s.isEmpty() && !symbols.contains(s))
            symbols << s;
    }
    if (symbols.size() < 10) {
        set_status(tr("Enter at least 10 symbols: a ranking of fewer says little."), QStringLiteral("neg"));
        return;
    }
    const QString refusal = factor_choice_refusal(choose_spin_->value(), groups_spin_->value());
    if (!refusal.isEmpty()) {
        set_status(refusal, QStringLiteral("neg"));
        return;
    }
    QJsonObject params;
    params["factor"] = QJsonObject{{"indicator", factor_->indicator()}, {"params", factor_->params()},
                                   {"field", factor_->field()}};
    params["direction"] = direction_combo_->currentData().toString();
    params["symbols"] = QJsonArray::fromStringList(symbols);
    params["horizon"] = horizon_combo_->currentData().toInt();
    params["years"] = years_spin_->value();
    params["quantiles"] = groups_spin_->value();
    params["choose"] = choose_spin_->value();
    running_ = true;
    run_btn_->setEnabled(false);
    set_status(tr("Measuring over %n stock(s)… (the first run downloads their history)", nullptr,
                  static_cast<int>(symbols.size())),
               QStringLiteral("warn"));
    AlgoTradingService::instance().run_factor(params);
}

void FactorPanel::on_result(const QJsonObject& r) {
    if (!running_)
        return;
    running_ = false;
    run_btn_->setEnabled(true);
    const double ic = r.value("icMean").toDouble(NAN);
    const QJsonValue tv = r.value("icT");
    const double t = tv.isDouble() ? tv.toDouble() : NAN;
    const int periods = r.value("periods").toInt();
    set_status(tr("%1 stocks, %2 periods, %3 → %4.")
                   .arg(r.value("names").toInt())
                   .arg(periods)
                   .arg(r.value("from").toString(), r.value("to").toString()),
               QStringLiteral("dim"));
    QString verdict, tone;
    if (!std::isfinite(t) || std::fabs(t) < 2.0) {
        verdict = tr("No reliable edge: the ranking is indistinguishable from chance (t %1).").arg(t, 0, 'f', 2);
        tone = QStringLiteral("warn");
    } else if (t > 0) {
        verdict = tr("The ranking carried information: the stocks it put first did better (t %1).").arg(t, 0, 'f', 2);
        tone = QStringLiteral("pos");
    } else {
        verdict = tr("It worked backwards: the stocks it put first did worse (t %1). Try the other direction — and "
                     "ask why.")
                      .arg(t, 0, 'f', 2);
        tone = QStringLiteral("neg");
    }
    verdict_->setText(verdict);
    verdict_->setStyleSheet(algo_style::text(tone));

    const QJsonArray groups = r.value("quantiles").toArray();
    QStringList cats;
    QVector<double> vals;
    for (const QJsonValue& g : groups) {
        cats << QString::number(g.toObject().value("quantile").toInt());
        vals << g.toObject().value("annual").toDouble(NAN);
    }
    const QJsonObject uni = r.value("universe").toObject();
    cats << tr("all");
    vals << uni.value("annual").toDouble(NAN);
    groups_chart_->set_data(cats, vals, tr("a year"));

    const QJsonValue turn = r.value("turnover");
    stats_->setText(tr("IC %1 a period, positive in %2 of %3 periods · top minus bottom %4 a year · top group "
                       "renewed %5 each period")
                        .arg(ic, 0, 'f', 3)
                        .arg(pct(r.value("icPositive").toDouble(NAN), 0).remove(QLatin1Char('+')))
                        .arg(periods)
                        .arg(groups.isEmpty() ? QStringLiteral("—")
                                              : pct(vals.at(groups.size() - 1) - vals.at(0)))
                        .arg(turn.isDouble() ? pct(turn.toDouble(), 0).remove(QLatin1Char('+')) : QStringLiteral("—")));

    spread_chart_->clear();
    ui::TimeSeriesChart::SeriesSpec spec;
    spec.name = tr("top − bottom");
    spec.style = ui::TimeSeriesChart::Style::Line;
    spec.rebase = false;
    for (const QJsonValue& p : r.value("spread").toArray()) {
        const QJsonObject o = p.toObject();
        spec.points.append(QPointF(day_x(o), o.value("cumulative").toDouble()));
    }
    spread_chart_->add_series(spec);

    const FactorWords words = factor_words(r);
    invest_chosen_->setText(words.signal.isEmpty() ? words.chosen : words.chosen + QLatin1Char(' ') + words.signal);
    invest_chosen_->setStyleSheet(algo_style::text(words.signal.isEmpty() ? QString() : QStringLiteral("warn")));
    invest_beside_->setText(words.whole.isEmpty() ? QString() : words.whole + QLatin1Char('\n') + words.spy);
    invest_missing_->setText(words.missing);

    invest_chart_->clear();
    if (r.value("portfolio").isObject()) {
        const QJsonObject p = r.value("portfolio").toObject();
        const int topk = p.value("topk").toInt();
        ui::TimeSeriesChart::SeriesSpec top;
        top.name = tr("Top %1, chosen at the start").arg(topk);
        top.rebase = false;
        ui::TimeSeriesChart::SeriesSpec all;
        all.name = tr("Chosen stocks, equal weight");
        all.rebase = false;
        all.dashed = true;
        for (const QJsonValue& c : p.value("curve").toArray()) {
            const QJsonObject o = c.toObject();
            const double x = day_x(o);
            top.points.append(QPointF(x, o.value("value").toDouble(NAN)));
            all.points.append(QPointF(x, o.value("benchmark").toDouble(NAN)));
        }
        invest_chart_->add_series(top);
        invest_chart_->add_series(all);
        const auto add_curve = [this](const QString& name, const QJsonObject& from, bool dashed) {
            ui::TimeSeriesChart::SeriesSpec s;
            s.name = name;
            s.rebase = false;
            s.dashed = dashed;
            for (const QJsonValue& c : from.value("curve").toArray()) {
                const QJsonObject o = c.toObject();
                s.points.append(QPointF(day_x(o), o.value("value").toDouble(NAN)));
            }
            invest_chart_->add_series(s);
        };
        const QJsonValue whole = r.value("wholeList").toObject().value("portfolio");
        if (whole.isObject())
            add_curve(tr("Top %1, today's whole list (hindsight)").arg(whole.toObject().value("topk").toInt()),
                      whole.toObject(), true);
        if (r.value("spy").isObject())
            add_curve(tr("SPY held"), r.value("spy").toObject(), false);

        QStringList held;
        for (const QJsonValue& h : p.value("holdings").toArray())
            held << h.toObject().value("symbol").toString();
        const auto amount = [](const QJsonValue& x) { return ui::formatting::number(x.toDouble(NAN), 0); };
        invest_->setText(tr("%1 became %2 · the chosen stocks equally %3 · a year %4 · worst fall %5 · costs %6 · "
                            "%7 stocks held, at most %8 replaced every %9 bars")
                             .arg(amount(p.value("capital")), amount(p.value("endValue")),
                                  amount(p.value("benchmarkEndValue")), pct(p.value("cagr").toDouble(NAN)),
                                  pct(p.value("maxDrawdown").toDouble(NAN)).remove(QLatin1Char('+')),
                                  amount(p.value("costs")), QString::number(held.size()),
                                  QString::number(p.value("nDrop").toInt()),
                                  QString::number(p.value("every").toInt())) +
                         QLatin1Char('\n') + tr("Holding at the end: ") + held.join(QStringLiteral(", ")));
    } else {
        invest_->setText(tr("No portfolio: see the notes."));
    }

    QStringList notes;
    for (const QJsonValue& n : r.value("notes").toArray())
        notes << n.toString();
    for (const QJsonValue& n : r.value("portfolioNotes").toArray())
        notes << n.toString();
    const QJsonArray skipped = r.value("skipped").toArray();
    if (!skipped.isEmpty()) {
        QStringList s;
        for (const QJsonValue& k : skipped)
            s << k.toObject().value("symbol").toString();
        notes << tr("Not used: %1.").arg(s.join(QStringLiteral(", ")));
    }
    notes_->setText(notes.join(QLatin1Char('\n')));
}

void FactorPanel::set_status(const QString& text, const QString& tone) {
    status_->setText(text);
    status_->setStyleSheet(algo_style::text(tone));
}

} // namespace finterm::screens
