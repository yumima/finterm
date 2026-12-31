// src/screens/algo_trading/ReplayView.cpp
#include "screens/algo_trading/ReplayView.h"

#include "screens/algo_trading/AlgoStyle.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/LocaleFormat.h"
#include "ui/theme/Theme.h"

#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QTimeZone>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace finterm::screens {

using ui::TimeSeriesChart;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr int kLowChart = 240; // the least chart height on a page that shows more than the replay

QVector<double> doubles(const QJsonValue& v) {
    QVector<double> out;
    const QJsonArray a = v.toArray();
    out.reserve(a.size());
    for (const QJsonValue& x : a)
        out.append(x.isDouble() ? x.toDouble() : kNaN);
    return out;
}

QVector<bool> flags(const QJsonValue& v) {
    QVector<bool> out;
    const QJsonArray a = v.toArray();
    out.reserve(a.size());
    for (const QJsonValue& x : a)
        out.append(x.toInt() != 0 || x.toBool());
    return out;
}

/// "2019-03-26" / "2019-03-26 14:30" as epoch ms, the bar's own wall time read as UTC (the chart is
/// told so): a daily bar stays on its date wherever the computer is.
double bar_ms(const QString& s) {
    const QDate d = QDate::fromString(s.left(10), Qt::ISODate);
    const QTime t = s.size() > 10 ? QTime::fromString(s.mid(11, 5), QStringLiteral("HH:mm")) : QTime(0, 0);
    return double(QDateTime(d, t.isValid() ? t : QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch());
}

QString num(double v) {
    if (!std::isfinite(v))
        return QStringLiteral("—");
    const double a = std::fabs(v);
    return ui::formatting::number(v, a >= 1000 ? 2 : (a >= 1 ? 2 : 4));
}

QString money(double v) {
    return std::isfinite(v) ? ui::formatting::number(v, 2) : QStringLiteral("—");
}

QString esc(const QString& s) {
    return s.toHtmlEscaped();
}

QString tone(const QString& text, const QString& color, bool bold = false) {
    return QStringLiteral("<span style=\"color:%1;%3\">%2</span>")
        .arg(color, text, bold ? QStringLiteral("font-weight:700;") : QString());
}

QString reason_words(const QString& reason) {
    if (reason == QLatin1String("stop_loss"))
        return QObject::tr("the stop-loss");
    if (reason == QLatin1String("take_profit"))
        return QObject::tr("the take-profit");
    if (reason == QLatin1String("trailing_stop"))
        return QObject::tr("the trailing stop");
    if (reason == QLatin1String("end_of_data"))
        return QObject::tr("the end of the data");
    return QObject::tr("the rules");
}

QPushButton* transport_button(const QString& text, const QString& tip, QWidget* parent) {
    auto* b = new QPushButton(text, parent);
    b->setToolTip(tip);
    b->setCursor(Qt::PointingHandCursor);
    b->setStyleSheet(algo_style::ghost_button());
    b->setFocusPolicy(Qt::NoFocus); // the arrows and Space belong to the view
    return b;
}

} // namespace

ReplayView::ReplayView(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, [this]() {
        if (cur_ >= n_ - 1) {
            set_playing(false);
            return;
        }
        go_to(cur_ + 1);
    });
    build_ui();
}

void ReplayView::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(6);

    auto* bar = new QHBoxLayout;
    bar->setSpacing(4);
    first_btn_ = transport_button(QStringLiteral("|◀"), tr("First bar (Home)"), this);
    back_btn_ = transport_button(QStringLiteral("◀"), tr("One bar back (←)"), this);
    play_btn_ = transport_button(tr("PLAY"), tr("Play / pause (Space)"), this);
    play_btn_->setStyleSheet(algo_style::primary_button(ui::colors::AMBER()));
    fwd_btn_ = transport_button(QStringLiteral("▶"), tr("One bar on (→)"), this);
    last_btn_ = transport_button(QStringLiteral("▶|"), tr("Last bar (End)"), this);
    prev_trade_btn_ = transport_button(tr("◀ FILL"), tr("Back to the previous fill"), this);
    next_trade_btn_ = transport_button(tr("FILL ▶"), tr("On to the next fill"), this);
    for (QPushButton* b : {first_btn_, back_btn_, play_btn_, fwd_btn_, last_btn_, prev_trade_btn_, next_trade_btn_})
        bar->addWidget(b);
    connect(first_btn_, &QPushButton::clicked, this, [this]() { go_to(0); });
    connect(back_btn_, &QPushButton::clicked, this, [this]() { step(-1); });
    connect(play_btn_, &QPushButton::clicked, this, [this]() { set_playing(!timer_->isActive()); });
    connect(fwd_btn_, &QPushButton::clicked, this, [this]() { step(1); });
    connect(last_btn_, &QPushButton::clicked, this, [this]() { go_to(n_ - 1); });
    connect(prev_trade_btn_, &QPushButton::clicked, this, [this]() { jump_trade(-1); });
    connect(next_trade_btn_, &QPushButton::clicked, this, [this]() { jump_trade(1); });

    speed_ = new QComboBox(this);
    speed_->addItem(tr("Slow"), 400);
    speed_->addItem(tr("Normal"), 120);
    speed_->addItem(tr("Fast"), 30);
    speed_->setCurrentIndex(1);
    speed_->setToolTip(tr("Playing speed"));
    speed_->setFocusPolicy(Qt::NoFocus);
    connect(speed_, &QComboBox::currentIndexChanged, this, [this]() { timer_->setInterval(speed_->currentData().toInt()); });
    timer_->setInterval(120);
    window_ = new QComboBox(this);
    window_->addItem(tr("3 months"), 63);
    window_->addItem(tr("1 year"), 252);
    window_->addItem(tr("All"), 0);
    window_->setCurrentIndex(1);
    window_->setToolTip(tr("How many bars the chart shows, up to the current one"));
    window_->setFocusPolicy(Qt::NoFocus);
    connect(window_, &QComboBox::currentIndexChanged, this, [this]() { render_chart(); });
    bar->addSpacing(8);
    bar->addWidget(speed_);
    bar->addWidget(window_);
    slider_ = new QSlider(Qt::Horizontal, this);
    slider_->setFocusPolicy(Qt::NoFocus);
    connect(slider_, &QSlider::valueChanged, this, [this](int v) {
        if (v != cur_)
            go_to(v);
    });
    bar->addWidget(slider_, 1);
    where_ = new QLabel(this);
    where_->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    where_->setMinimumWidth(190);
    where_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    bar->addWidget(where_);
    root->addLayout(bar);

    account_ = new QLabel(this);
    account_->setObjectName(QStringLiteral("replayAccount"));
    account_->setTextFormat(Qt::RichText);
    account_->setStyleSheet(algo_style::text());
    account_->hide();
    root->addWidget(account_);

    split_ = new QSplitter(Qt::Horizontal, this);
    split_->setHandleWidth(1);
    split_->setChildrenCollapsible(false);
    chart_ = new TimeSeriesChart(split_);
    chart_->set_utc(true);
    chart_->set_show_mode_buttons(false);
    chart_->set_zoom_enabled(false);
    chart_->set_show_legend(true);
    chart_->setMinimumHeight(420);
    auto* side = new QScrollArea(split_);
    side->setWidgetResizable(true);
    side->setFrameShape(QFrame::NoFrame);
    side->setStyleSheet(algo_style::scroll_area());
    bar_ = new QLabel(side);
    bar_->setWordWrap(true);
    bar_->setTextFormat(Qt::RichText);
    bar_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    bar_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bar_->setMargin(10);
    bar_->setStyleSheet(algo_style::text());
    side->setWidget(bar_);
    split_->addWidget(chart_);
    split_->addWidget(side);
    split_->setStretchFactor(0, 3);
    split_->setStretchFactor(1, 2);
    split_->setSizes({700, 440});
    root->addWidget(split_, 1);
    clear();
}

void ReplayView::keep_account_in_view() {
    chart_->setMinimumHeight(kLowChart);
    split_->setMinimumHeight(kLowChart);
    // Ignored: the chart takes the height that is left; its preferred one would make the page scroll.
    split_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    account_->show();
}

void ReplayView::go_to_last() {
    if (n_ > 0)
        go_to(n_ - 1);
}

void ReplayView::clear() {
    set_playing(false);
    n_ = 0;
    cur_ = 0;
    operands_.clear();
    conditions_.clear();
    fills_.clear();
    drawn_.clear();
    hlines_.clear();
    chart_->clear();
    chart_->set_linked_crosshair(std::numeric_limits<double>::quiet_NaN()); // no bar: no cursor
    for (int p = chart_->pane_count() - 1; p >= 1; --p) // indexes stay handed out: walk them all
        if (chart_->has_pane(p))
            chart_->remove_pane(p);
    slider_->setRange(0, 0);
    where_->clear();
    account_->clear();
    bar_->setText(tr("Run the demo to step through it bar by bar."));
    for (QPushButton* b : {first_btn_, back_btn_, play_btn_, fwd_btn_, last_btn_, prev_trade_btn_, next_trade_btn_})
        b->setEnabled(false);
}

// ── Loading ──────────────────────────────────────────────────────────────────

void ReplayView::set_replay(const QJsonObject& r) {
    clear();
    symbol_ = r.value(QStringLiteral("symbol")).toString();
    fill_mode_ = r.value(QStringLiteral("fill")).toString(QStringLiteral("next_open"));
    entry_logic_ = r.value(QStringLiteral("entryLogic")).toString(QStringLiteral("AND"));
    exit_logic_ = r.value(QStringLiteral("exitLogic")).toString(QStringLiteral("AND"));
    dates_.clear();
    for (const QJsonValue& d : r.value(QStringLiteral("dates")).toArray())
        dates_ << d.toString();
    n_ = int(dates_.size());
    xs_.resize(n_);
    for (int i = 0; i < n_; ++i)
        xs_[i] = bar_ms(dates_[i]);
    open_ = doubles(r.value(QStringLiteral("open")));
    high_ = doubles(r.value(QStringLiteral("high")));
    low_ = doubles(r.value(QStringLiteral("low")));
    close_ = doubles(r.value(QStringLiteral("close")));
    position_ = doubles(r.value(QStringLiteral("position")));
    cash_ = doubles(r.value(QStringLiteral("cash")));
    equity_ = doubles(r.value(QStringLiteral("equity")));
    entry_ = flags(r.value(QStringLiteral("entry")));
    exit_ = flags(r.value(QStringLiteral("exit")));
    // Every array is one per bar; a short one would read past its end.
    for (const auto* a : {&open_, &high_, &low_, &close_, &position_, &cash_, &equity_})
        if (a->size() != n_)
            n_ = 0;
    if (entry_.size() != n_ || exit_.size() != n_)
        n_ = 0;
    if (n_ == 0) {
        bar_->setText(tr("The engine sent no bars to replay."));
        return;
    }

    QHash<QString, int> by_label;
    auto operand = [&](const QJsonValue& v) -> int {
        const QJsonObject o = v.toObject();
        if (o.isEmpty())
            return -1;
        const QString label = o.value(QStringLiteral("label")).toString();
        if (by_label.contains(label))
            return by_label.value(label);
        Operand op;
        op.label = label;
        op.indicator = o.value(QStringLiteral("indicator")).toString();
        op.price = o.value(QStringLiteral("price")).toBool();
        op.v = doubles(o.value(QStringLiteral("values")));
        if (op.v.size() != n_)
            op.v = QVector<double>(n_, kNaN);
        operands_.append(op);
        by_label.insert(label, int(operands_.size()) - 1);
        return int(operands_.size()) - 1;
    };
    for (const QJsonValue& cv : r.value(QStringLiteral("conditions")).toArray()) {
        const QJsonObject c = cv.toObject();
        Condition k;
        k.side = c.value(QStringLiteral("side")).toString();
        k.text = c.value(QStringLiteral("text")).toString();
        k.op = c.value(QStringLiteral("operator")).toString();
        k.lookback = c.value(QStringLiteral("lookback")).toInt();
        k.a = operand(c.value(QStringLiteral("a")));
        k.b = operand(c.value(QStringLiteral("b")));
        k.levels = doubles(c.value(QStringLiteral("levels")));
        k.met = flags(c.value(QStringLiteral("met")));
        if (k.met.size() != n_)
            k.met = QVector<bool>(n_, false);
        conditions_.append(k);
    }
    for (const QJsonValue& fv : r.value(QStringLiteral("fills")).toArray()) {
        const QJsonObject f = fv.toObject();
        Fill x;
        x.bar = f.value(QStringLiteral("bar")).toInt();
        if (x.bar < 0 || x.bar >= n_)
            continue;
        x.buy = f.value(QStringLiteral("side")).toString() == QLatin1String("buy");
        x.qty = f.value(QStringLiteral("quantity")).toDouble();
        x.price = f.value(QStringLiteral("price")).toDouble();
        x.ref = f.value(QStringLiteral("refPrice")).toDouble();
        x.commission = f.value(QStringLiteral("commission")).toDouble();
        x.reason = f.value(QStringLiteral("reason")).toString();
        fills_.append(x);
    }
    std::stable_sort(fills_.begin(), fills_.end(), [](const Fill& a, const Fill& b) { return a.bar < b.bar; });

    build_chart();
    {
        QSignalBlocker block(slider_);
        slider_->setRange(0, n_ - 1);
    }
    for (QPushButton* b : {first_btn_, back_btn_, play_btn_, fwd_btn_, last_btn_, prev_trade_btn_, next_trade_btn_})
        b->setEnabled(true);
    cur_ = -1;
    go_to(0);
}

void ReplayView::add_drawn(const QString& name, const QVector<double>& values, int pane, bool dashed, int palette) {
    Drawn d;
    for (int i = 0; i < n_ && i < values.size(); ++i) {
        if (!std::isfinite(values[i]))
            continue;
        d.xs.append(xs_[i]);
        d.ys.append(values[i]);
        d.bars.append(i);
    }
    TimeSeriesChart::SeriesSpec spec;
    spec.name = name;
    spec.pane = pane;
    spec.dashed = dashed;
    spec.rebase = false;
    if (palette >= 0) {
        spec.color = TimeSeriesChart::ColorRole::Palette;
        spec.palette_index = palette;
    }
    d.handle = chart_->add_series(spec);
    drawn_.append(d);
}

void ReplayView::build_chart() {
    chart_->set_title(symbol_);
    if (!xs_.isEmpty()) // the whole run's dates: the window keeps its width from bar 0 on
        chart_->set_x_domain(xs_.first(), xs_.last());
    chart_->set_export_name(QStringLiteral("replay-%1").arg(symbol_));
    add_drawn(QStringLiteral("Close"), close_, 0, false, 0);
    close_series_ = drawn_.last().handle;

    // An indicator on the price's own scale is drawn over it; each other one gets a pane of its
    // own (one per indicator: MACD's line and signal share theirs).
    QHash<QString, int> panes;
    int palette = 1;
    for (Operand& op : operands_) {
        if (op.price || op.label == QLatin1String("Close")) {
            op.pane = 0;
        } else {
            if (!panes.contains(op.indicator)) {
                const int p = chart_->add_pane(0.3);
                chart_->set_pane_title(p, op.indicator);
                panes.insert(op.indicator, p);
            }
            op.pane = panes.value(op.indicator);
        }
        if (op.label != QLatin1String("Close"))
            add_drawn(op.label, op.v, op.pane, false, palette++);
    }
    for (const Condition& c : conditions_) {
        if (c.a < 0)
            continue;
        for (double lv : c.levels) {
            const QPair<double, int> key{lv, operands_[c.a].pane};
            if (std::isfinite(lv) && !hlines_.contains(key))
                hlines_.append(key);
        }
    }
    const int eq_pane = chart_->add_pane(account_->isHidden() ? 0.45 : 0.8);
    chart_->set_pane_title(eq_pane, tr("ACCOUNT"));
    add_drawn(tr("Equity"), equity_, eq_pane, false, palette++);
    // Buy and hold with the same money from the first bar, no costs: the bar to clear.
    QVector<double> hold(n_, kNaN);
    int first = 0;
    while (first < n_ && !std::isfinite(close_[first]))
        ++first;
    if (first < n_ && std::isfinite(equity_[0]) && close_[first] > 0)
        for (int i = first; i < n_; ++i)
            hold[i] = equity_[0] * close_[i] / close_[first];
    add_drawn(tr("Buy and hold"), hold, eq_pane, true, palette++);
}

// ── Moving ───────────────────────────────────────────────────────────────────

void ReplayView::go_to(int bar) {
    if (n_ == 0)
        return;
    bar = std::clamp(bar, 0, n_ - 1);
    if (bar == cur_)
        return;
    cur_ = bar;
    {
        QSignalBlocker block(slider_);
        slider_->setValue(cur_);
    }
    where_->setText(tr("bar %1 of %2 · %3").arg(cur_ + 1).arg(n_).arg(dates_[cur_]));
    render_chart();
    render_bar();
}

void ReplayView::step(int delta) {
    set_playing(false);
    go_to(cur_ + delta);
}

void ReplayView::set_playing(bool on) {
    if (on && n_ > 0) {
        if (cur_ >= n_ - 1)
            go_to(0);
        timer_->start(speed_->currentData().toInt());
    } else {
        timer_->stop();
    }
    play_btn_->setText(timer_->isActive() ? tr("PAUSE") : tr("PLAY"));
}

void ReplayView::jump_trade(int direction) {
    set_playing(false);
    if (direction > 0) {
        for (const Fill& f : fills_)
            if (f.bar > cur_) {
                go_to(f.bar);
                return;
            }
    } else {
        for (auto it = fills_.crbegin(); it != fills_.crend(); ++it)
            if (it->bar < cur_) {
                go_to(it->bar);
                return;
            }
    }
}

void ReplayView::keyPressEvent(QKeyEvent* e) {
    switch (e->key()) {
    case Qt::Key_Left:
        step(-1);
        return;
    case Qt::Key_Right:
        step(1);
        return;
    case Qt::Key_Home:
        set_playing(false);
        go_to(0);
        return;
    case Qt::Key_End:
        set_playing(false);
        go_to(n_ - 1);
        return;
    case Qt::Key_Space:
        set_playing(!timer_->isActive());
        return;
    default:
        QWidget::keyPressEvent(e);
    }
}

void ReplayView::hideEvent(QHideEvent* e) {
    set_playing(false);
    QWidget::hideEvent(e);
}

// ── Drawing ──────────────────────────────────────────────────────────────────

void ReplayView::render_chart() {
    if (n_ == 0)
        return;
    // Only what was known at the current bar: nothing after it is drawn.
    for (const Drawn& d : drawn_) {
        const auto end = std::upper_bound(d.bars.cbegin(), d.bars.cend(), cur_);
        const int k = int(end - d.bars.cbegin());
        chart_->set_series_data(d.handle, d.xs.mid(0, k), d.ys.mid(0, k));
    }
    chart_->clear_annotations();
    for (const auto& [level, pane] : hlines_)
        chart_->add_hline(level, num(level), TimeSeriesChart::ColorRole::Muted, pane);
    double held_from = kNaN;
    double pos = 0;
    for (const Fill& f : fills_) {
        if (f.bar > cur_)
            break;
        TimeSeriesChart::MarkerSpec m;
        m.x = xs_[f.bar];
        m.series = close_series_;
        m.price = f.price;
        m.kind = f.buy ? TimeSeriesChart::MarkerKind::Buy : TimeSeriesChart::MarkerKind::Sell;
        m.tooltip = tr("%1 %2 at %3").arg(f.buy ? tr("Buy") : tr("Sell"), num(f.qty), num(f.price));
        chart_->add_marker(m);
        const double before = pos;
        pos += f.buy ? f.qty : -f.qty;
        if (std::fabs(before) < 1e-9 && std::fabs(pos) > 1e-9)
            held_from = xs_[f.bar];
        else if (std::fabs(before) > 1e-9 && std::fabs(pos) < 1e-9 && std::isfinite(held_from)) {
            chart_->add_band(held_from, xs_[f.bar], TimeSeriesChart::ColorRole::Positive);
            held_from = kNaN;
        }
    }
    if (std::isfinite(held_from) && xs_[cur_] > held_from)
        chart_->add_band(held_from, xs_[cur_], TimeSeriesChart::ColorRole::Positive);
    const int window = window_->currentData().toInt();
    if (window > 0 && n_ > 1) // the window's full width from the first bar on (bar 0 alone has no width)
        chart_->set_x_range(xs_[std::max(0, cur_ - window)], xs_[std::min(n_ - 1, std::max(cur_, window))]);
    else
        chart_->reset_x_range();
    chart_->set_linked_crosshair(xs_[cur_]);
}

QString ReplayView::condition_html(const Condition& c) const {
    const int i = cur_;
    const bool ok = c.met.value(i);
    const QString mark = ok ? tone(QStringLiteral("✓"), ui::colors::POSITIVE(), true)
                            : tone(QStringLiteral("✗"), ui::colors::TEXT_TERTIARY(), true);
    QString line = QStringLiteral("%1 %2").arg(mark, ok ? tone(esc(c.text), ui::colors::TEXT_PRIMARY())
                                                        : tone(esc(c.text), ui::colors::TEXT_SECONDARY()));
    if (c.a < 0)
        return line;
    const Operand& a = operands_[c.a];
    const double av = a.v.value(i, kNaN);
    if (!std::isfinite(av))
        return line + QStringLiteral("<br>&nbsp;&nbsp;&nbsp;") +
               tone(tr("%1 is not ready yet: it needs more bars").arg(esc(a.label)), ui::colors::WARNING());
    const bool cross = c.op.startsWith(QLatin1String("crosses"));
    auto with_prev = [&](const Operand& o) {
        QString s = QStringLiteral("%1 %2").arg(esc(o.label), num(o.v.value(i, kNaN)));
        if (cross && i > 0)
            s += tone(tr(" (was %1)").arg(num(o.v.value(i - 1, kNaN))), ui::colors::TEXT_TERTIARY());
        return s;
    };
    QString detail;
    if (c.b >= 0) {
        const Operand& b = operands_[c.b];
        if (!std::isfinite(b.v.value(i, kNaN)))
            detail = tone(tr("%1 is not ready yet: it needs more bars").arg(esc(b.label)), ui::colors::WARNING());
        else
            detail = with_prev(a) + QStringLiteral(" · ") + with_prev(b);
    } else if (c.op == QLatin1String("rising") || c.op == QLatin1String("falling")) {
        const int back = std::max(1, c.lookback - 1);
        detail = tr("%1 %2, %3 bars ago %4").arg(esc(a.label), num(av)).arg(back).arg(num(a.v.value(i - back, kNaN)));
    } else if (!c.levels.isEmpty()) {
        QStringList lv;
        for (double l : c.levels)
            lv << num(l);
        detail = with_prev(a) + QStringLiteral(" · ") + tr("level %1").arg(lv.join(QStringLiteral("–")));
    } else {
        detail = with_prev(a);
    }
    return line + QStringLiteral("<br>&nbsp;&nbsp;&nbsp;") + tone(detail, ui::colors::TEXT_SECONDARY());
}

QString ReplayView::decision_text() const {
    const int i = cur_;
    // What the account held when the close was read: after this bar's fills, unless the orders
    // fill at this same close (then before them).
    const bool same_close = fill_mode_ == QLatin1String("same_close");
    const double held = same_close ? (i > 0 ? position_.value(i - 1) : 0.0) : position_.value(i);
    const bool in = std::isfinite(held) && std::fabs(held) > 1e-9;
    const bool e = entry_.value(i), x = exit_.value(i);
    const QString when = same_close ? tr("at this close")
                                    : (fill_mode_ == QLatin1String("next_close") ? tr("at the next close")
                                                                                  : tr("at the next open"));
    if (!in && e && x)
        return tr("Buy and sell rules both hold: no buy (a bar that also says sell does not open a position).");
    if (!in && e)
        return tone(tr("Buy rules hold and nothing is held → BUY order, filled %1.").arg(when), ui::colors::POSITIVE(), true);
    if (in && x)
        return tone(tr("Sell rules hold while holding → SELL order, filled %1.").arg(when), ui::colors::NEGATIVE(), true);
    if (in && e)
        return tr("Buy rules hold, but the position is already open: nothing to do.");
    if (in)
        return tr("Holding: the sell rules do not hold.");
    return tr("Nothing held: waiting for the buy rules.");
}

QString ReplayView::fill_html(const Fill& f) const {
    // Rounded as printed, so that the reference plus or minus the slippage is exactly the price shown.
    const double price = std::round(f.price * 1e4) / 1e4, ref = std::round(f.ref * 1e4) / 1e4;
    const double slip = std::fabs(price - ref);
    const bool plus = price > ref || (price == ref && f.buy);
    const auto num4 = [](double v) { return ui::formatting::number(v, 4); };
    QString from = fill_mode_ == QLatin1String("next_open") ? tr("the open") : tr("the close");
    if (f.reason == QLatin1String("stop_loss") || f.reason == QLatin1String("take_profit") ||
        f.reason == QLatin1String("trailing_stop")) {
        // A price that gapped past the level fills at the open (sent with 10 digits, hence the
        // tolerance; relative, so that it holds for a coin far below a cent too).
        const bool gapped = std::fabs(f.ref - open_.value(f.bar)) <= 1e-6 * std::fabs(f.ref);
        from = gapped ? tr("the open") : tr("the trigger price");
    } else if (f.reason == QLatin1String("end_of_data")) {
        from = tr("the close");
    }
    QString decided;
    if (f.reason == QLatin1String("signal")) {
        const int d = fill_mode_ == QLatin1String("same_close") ? f.bar : f.bar - 1;
        decided = d >= 0 ? tr("decided at the close of %1").arg(dates_.value(d)) : QString();
    } else {
        decided = tr("set off by %1").arg(reason_words(f.reason));
    }
    const QString head = tone(QStringLiteral("%1 %2").arg(f.buy ? tr("BUY") : tr("SELL"), num(f.qty)),
                              f.buy ? ui::colors::POSITIVE() : ui::colors::NEGATIVE(), true);
    return tr("%1 at %2 = %3<br>&nbsp;&nbsp;&nbsp;%4 %5 %6 slippage %7 per share (%8), commission %9")
               .arg(head, num4(price), money(f.qty * f.price), from, num4(ref),
                    plus ? QStringLiteral("+") : QStringLiteral("−"), num4(slip),
                    money(std::fabs(f.price - f.ref) * f.qty), money(f.commission)) +
           QStringLiteral("<br>&nbsp;&nbsp;&nbsp;") + tone(decided, ui::colors::TEXT_TERTIARY());
}

/// The equity after the shown bar and its change since bar 0: "10,654.25 (+6.54%)".
QString ReplayView::account_text() const {
    const double eq = equity_.value(cur_), start = equity_.value(0);
    QString change;
    if (std::isfinite(eq) && std::isfinite(start) && start > 0)
        change = QStringLiteral(" (%1%2%)").arg(eq >= start ? "+" : "").arg((eq / start - 1.0) * 100.0, 0, 'f', 2);
    return money(eq) + change;
}

void ReplayView::render_bar() {
    const int i = cur_;
    QStringList html;
    html << tone(QStringLiteral("%1 · %2").arg(esc(symbol_), dates_.value(i)), ui::colors::TEXT_PRIMARY(), true);
    html << tone(tr("Open %1 · High %2 · Low %3 · Close %4")
                     .arg(num(open_.value(i)), num(high_.value(i)), num(low_.value(i)), num(close_.value(i))),
                 ui::colors::TEXT_SECONDARY());

    auto group = [&](const QString& side, const QString& logic, const QString& title) {
        QStringList rows;
        for (const Condition& c : conditions_)
            if (c.side == side)
                rows << condition_html(c);
        if (rows.isEmpty())
            return;
        const bool all = logic.compare(QLatin1String("OR"), Qt::CaseInsensitive) != 0;
        const bool holds = side == QLatin1String("entry") ? entry_.value(i) : exit_.value(i);
        html << QString();
        html << tone(QStringLiteral("%1 %2").arg(title, all ? tr("(all of)") : tr("(any of)")),
                     ui::colors::TEXT_SECONDARY(), true) +
                    QStringLiteral(" ") +
                    (holds ? tone(tr("HOLD"), ui::colors::POSITIVE(), true)
                           : tone(tr("do not hold"), ui::colors::TEXT_TERTIARY()));
        html << rows.join(QStringLiteral("<br>"));
    };
    group(QStringLiteral("entry"), entry_logic_, tr("BUY WHEN"));
    group(QStringLiteral("exit"), exit_logic_, tr("SELL WHEN"));

    html << QString();
    html << tone(tr("AT THIS CLOSE"), ui::colors::TEXT_SECONDARY(), true);
    html << decision_text();

    QStringList fills;
    for (const Fill& f : fills_)
        if (f.bar == i)
            fills << fill_html(f);
    if (!fills.isEmpty()) {
        html << QString();
        html << tone(tr("FILLED ON THIS BAR"), ui::colors::TEXT_SECONDARY(), true);
        html << fills.join(QStringLiteral("<br>"));
    }

    const double pos = position_.value(i), px = close_.value(i), eq = equity_.value(i), start = equity_.value(0);
    html << QString();
    html << tone(tr("ACCOUNT AFTER THIS BAR"), ui::colors::TEXT_SECONDARY(), true);
    const QString held = std::fabs(pos) > 1e-9 ? tr("%1 shares × %2 = %3").arg(num(pos), num(px), money(pos * px))
                                               : tr("no position");
    html << tr("Position: %1<br>Cash: %2<br>Equity: %3").arg(held, money(cash_.value(i)), account_text());
    html << QString();
    html << tone(tr("The chart stops at this bar: the strategy could not see what came after."),
                 ui::colors::TEXT_TERTIARY());
    bar_->setText(html.join(QStringLiteral("<br>")));

    const QString color = eq > start   ? ui::colors::POSITIVE()
                          : eq < start ? ui::colors::NEGATIVE()
                                       : ui::colors::TEXT_PRIMARY();
    account_->setText(tone(tr("ACCOUNT AT THIS BAR"), ui::colors::TEXT_SECONDARY(), true) +
                      QStringLiteral("&nbsp;&nbsp;<span style=\"font-size:%1px;\">%2</span>")
                          .arg(ui::fonts::font_px(4))
                          .arg(tone(account_text(), color, true)));
}

} // namespace finterm::screens
