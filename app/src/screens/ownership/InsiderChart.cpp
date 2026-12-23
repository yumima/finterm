#include "screens/ownership/InsiderChart.h"

#include "ui/components/TooltipText.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QHelpEvent>
#include <QMap>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace finterm::screens {

namespace fmt = finterm::ui::formatting;
using namespace finterm::ownership;

namespace {
constexpr int kPadX = 8;
constexpr int kPadY = 6;
constexpr int kAxisW = 62;  // the price scale on the right
constexpr int kLabelH = 18; // the date row
constexpr int kLegendH = 18;
constexpr int kGap = 8; // between the price plot and the bars
constexpr int kFontPx = 12;

QString money(double v) {
    return QStringLiteral("$") + fmt::format_compact(v);
}
} // namespace

InsiderChart::InsiderChart(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void InsiderChart::set_data(const QVector<InsiderTransaction>& tx, const QVector<BuyCluster>& clusters,
                            const QVector<DailyClose>& closes, const QDate& from, const QDate& to) {
    marks_.clear();
    clusters_.clear();
    closes_.clear();
    from_ = from;
    to_ = to;
    lo_ = hi_ = biggest_mark_ = biggest_month_ = 0.0;

    for (const auto& c : clusters)
        if (c.end >= from && c.start <= to)
            clusters_.push_back(c);

    for (const auto& c : closes) {
        if (c.date < from || c.date > to)
            continue;
        closes_.push_back(c);
        lo_ = closes_.size() == 1 ? c.close : std::min(lo_, c.close);
        hi_ = std::max(hi_, c.close);
    }

    // One marker per day and direction. Keyed (date, direction) in a sorted
    // map so the marks come out oldest first, which is the paint order.
    QMap<QPair<QDate, bool>, Mark> by_day;
    for (const auto& t : tx) {
        if (!is_decision(t) || !in_period(t, from, to))
            continue;
        const QPair<QDate, bool> key{t.date, t.acquired};
        const bool fresh = !by_day.contains(key);
        Mark& m = by_day[key];
        if (fresh) {
            m.date = t.date;
            m.buy = t.acquired;
            m.scored = false;
            m.plan = true;
        }
        m.value += t.value.value_or(0.0);
        m.shares += t.shares.value_or(0.0);
        ++m.lots;
        m.scored = m.scored || !t.acquired || t.scorable_buy();
        m.plan = m.plan && t.plan_10b5_1.value_or(false);
        if (!m.who.contains(t.insider))
            m.who << t.insider;
    }
    for (const auto& m : by_day) {
        marks_.push_back(m);
        biggest_mark_ = std::max(biggest_mark_, m.value);
    }

    months_ = monthly_activity(tx, from, to);
    for (const auto& m : months_)
        biggest_month_ = std::max({biggest_month_, m.buy_value + m.unscored_buy_value, m.sell_value});
    update();
}

void InsiderChart::set_empty_text(const QString& text) {
    empty_text_ = text;
    update();
}

InsiderChart::Geometry InsiderChart::geometry() const {
    const QRect all = rect().adjusted(kPadX, kPadY + kLegendH, -(kPadX + kAxisW), -(kPadY + kLabelH));
    const int bars_h = std::clamp(all.height() / 3, 34, 80);
    Geometry g;
    g.price = QRect(all.left(), all.top(), all.width(), std::max(20, all.height() - bars_h - kGap));
    g.bars = QRect(all.left(), g.price.bottom() + kGap, all.width(), bars_h);
    g.labels = QRect(all.left(), all.bottom() + 2, all.width(), kLabelH);
    return g;
}

int InsiderChart::x_for(const QDate& d, const QRect& r) const {
    const qint64 span = std::max<qint64>(1, from_.daysTo(to_));
    const double t = std::clamp(static_cast<double>(from_.daysTo(d)) / span, 0.0, 1.0);
    return r.left() + static_cast<int>(std::lround(t * (r.width() - 1)));
}

std::optional<double> InsiderChart::close_on(const QDate& d) const {
    // The last close on or before the day: a trade dated on a holiday, or one
    // newer than the newest close, sits on the price it was made against. A
    // trade from before the first close in view sits on that first close.
    if (const auto c = close_on_or_before(closes_, d))
        return c;
    return closes_.isEmpty() ? std::nullopt : std::optional<double>(closes_.first().close);
}

int InsiderChart::y_for(double price, const QRect& r) const {
    // A tenth of the range kept clear above and below, so a marker on the
    // high or the low still has room to sit off the line.
    // In pixels, not a share of the range: the largest marker is 23px tall
    // whatever the price did, and on a short chart a share of the range was
    // 13px — a big buy at the low ran out of the frame and over the bars.
    const double span = hi_ > lo_ ? hi_ - lo_ : std::max(1.0, hi_ * 0.1);
    const double mid = hi_ > lo_ ? lo_ : lo_ - span / 2.0;
    const int pad = std::min(24, r.height() / 4);
    const double t = std::clamp((price - mid) / span, 0.0, 1.0);
    return r.bottom() - pad - static_cast<int>(std::lround(t * (r.height() - 1 - 2 * pad)));
}

int InsiderChart::radius(const Mark& m) const {
    // Area, not radius, carries the value: a trade ten times the size should
    // not look a hundred times it.
    const double share = biggest_mark_ > 0.0 ? std::sqrt(std::max(0.0, m.value) / biggest_mark_) : 0.5;
    return 4 + static_cast<int>(std::lround(share * 6.0));
}

QPoint InsiderChart::anchor(const Mark& m, const Geometry& g) const {
    const auto px = close_on(m.date);
    const int y = px ? y_for(*px, g.price) : g.price.center().y();
    const int r = radius(m);
    // Buys under the line pointing up, sells over it pointing down.
    return {x_for(m.date, g.price), m.buy ? y + r + 3 : y - r - 3};
}

void InsiderChart::paintEvent(QPaintEvent*) {
    QPainter p(this);
    QFont f = font();
    f.setPixelSize(kFontPx);
    p.setFont(f);

    if (marks_.isEmpty() || !from_.isValid()) {
        p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
        p.drawText(rect().adjusted(kPadX, kPadY, -kPadX, -kPadY), Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap,
                   empty_text_);
        return;
    }
    const Geometry g = geometry();
    const QColor green(ui::colors::GREEN()), red(ui::colors::RED()), amber(ui::colors::AMBER());
    const QColor dim(ui::colors::TEXT_SECONDARY()), grid(ui::colors::BORDER_DIM());

    // ── Legend ──────────────────────────────────────────────────────────────
    {
        int x = kPadX;
        const int y = kPadY;
        // Only what fits is drawn, whole: a narrow pane cut the last entry
        // mid-word, and the last was the one that says what size means. So
        // the essentials come first and each has a shorter form.
        auto put = [&](const QString& text, const QString& brief, const QColor& c) {
            for (const QString& t : {text, brief}) {
                const int w = p.fontMetrics().horizontalAdvance(t);
                if (t.isEmpty() || x + w > width() - kPadX)
                    continue;
                p.setPen(c);
                p.drawText(QRect(x, y, w + 2, kLegendH), Qt::AlignLeft | Qt::AlignVCenter, t);
                x += w + 16;
                return;
            }
        };
        put(QStringLiteral("▲ bought"), {}, green);
        put(QStringLiteral("▼ sold"), {}, red);
        put(QStringLiteral("marker size and bars: dollar value"), QStringLiteral("size: value"), dim);
        put(QStringLiteral("△ 10% owner or plan buy"), QStringLiteral("△ not counted"), dim);
        QColor faint(red);
        faint.setAlpha(150);
        put(QStringLiteral("▼ sold under a 10b5-1 plan"), QStringLiteral("▼ plan sale"), faint);
        if (!clusters_.isEmpty())
            put(QStringLiteral("▮ cluster of buyers"), QStringLiteral("▮ cluster"), amber);
    }

    // ── Clusters, as a band under everything ────────────────────────────────
    for (const auto& c : clusters_) {
        const int x0 = x_for(std::max(c.start, from_), g.price) - 4;
        const int x1 = x_for(std::min(c.end, to_), g.price) + 4;
        QColor band(amber);
        band.setAlpha(38);
        p.fillRect(QRect(x0, g.price.top(), std::max(8, x1 - x0), g.bars.bottom() - g.price.top()), band);
    }

    // ── Price ───────────────────────────────────────────────────────────────
    p.setPen(grid);
    p.drawRect(g.price.adjusted(0, 0, -1, -1));
    if (closes_.size() >= 2) {
        p.setPen(dim);
        for (double v : {hi_, (hi_ + lo_) / 2.0, lo_}) {
            const int y = y_for(v, g.price);
            p.setPen(grid);
            p.drawLine(g.price.left(), y, g.price.right(), y);
            p.setPen(dim);
            p.drawText(QRect(g.price.right() + 6, y - 9, kAxisW - 6, 18), Qt::AlignLeft | Qt::AlignVCenter,
                       fmt::format_money(v));
        }
        QPainterPath line;
        for (int i = 0; i < closes_.size(); ++i) {
            const QPointF pt(x_for(closes_[i].date, g.price), y_for(closes_[i].close, g.price));
            i == 0 ? line.moveTo(pt) : line.lineTo(pt);
        }
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(ui::colors::TEXT_PRIMARY()), 1.3));
        p.drawPath(line);
    } else {
        p.setPen(dim);
        p.drawText(g.price.adjusted(6, 2, -6, 0), Qt::AlignTop | Qt::AlignRight,
                   price_failed_
                       ? QStringLiteral("price history unavailable — trades shown by date only; reload to try again")
                       : QStringLiteral("price history not in yet — trades shown by date only"));
    }

    p.setRenderHint(QPainter::Antialiasing, true);
    for (const auto& m : marks_) {
        const QPoint c = anchor(m, g);
        const int r = radius(m);
        QPolygon tri;
        if (m.buy)
            tri << QPoint(c.x(), c.y() - r) << QPoint(c.x() - r, c.y() + r) << QPoint(c.x() + r, c.y() + r);
        else
            tri << QPoint(c.x(), c.y() + r) << QPoint(c.x() - r, c.y() - r) << QPoint(c.x() + r, c.y() - r);
        QColor fill(m.buy ? green : red);
        if (m.scored) {
            fill.setAlpha(m.plan ? 150 : 225);
            p.setPen(QPen(QColor(ui::colors::BG_BASE()), 1));
            p.setBrush(fill);
        } else {
            // Shown, not scored: an outline, so it cannot be read as the
            // filled marker the evidence is about.
            p.setPen(QPen(dim, 1.2));
            p.setBrush(Qt::NoBrush);
        }
        p.drawPolygon(tri);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setBrush(Qt::NoBrush);

    // ── Monthly bars: bought above the axis, sold below ─────────────────────
    const int mid = g.bars.center().y();
    const int half = g.bars.height() / 2 - 1;
    p.setPen(grid);
    p.drawLine(g.bars.left(), mid, g.bars.right(), mid);
    for (const auto& m : months_) {
        const int x0 = x_for(std::max(m.month, from_), g.bars);
        const int x1 = x_for(std::min(m.month.addMonths(1).addDays(-1), to_), g.bars);
        const int w = std::max(2, x1 - x0 - 2);
        auto h_of = [&](double v) {
            return v > 0.0 && biggest_month_ > 0.0
                       ? std::max(2, static_cast<int>(std::lround(half * v / biggest_month_)))
                       : 0;
        };
        const int hb = h_of(m.buy_value), hu = h_of(m.unscored_buy_value), hs = h_of(m.sell_value);
        if (hb)
            p.fillRect(QRect(x0 + 1, mid - hb, w, hb), green);
        if (hu) {
            QColor c(green);
            c.setAlpha(70);
            p.fillRect(QRect(x0 + 1, mid - hb - hu, w, hu), c);
        }
        if (hs)
            p.fillRect(QRect(x0 + 1, mid + 1, w, hs), red);
    }
    p.setPen(dim);
    p.drawText(QRect(g.bars.right() + 6, g.bars.top() - 2, kAxisW - 6, 18), Qt::AlignLeft | Qt::AlignVCenter,
               biggest_month_ > 0.0 ? money(biggest_month_) : QString());
    p.drawText(QRect(g.bars.right() + 6, mid - 9, kAxisW - 6, 18), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("a month"));

    // ── Dates ───────────────────────────────────────────────────────────────
    // As many month labels as fit without touching, and always the two ends.
    const int label_w = p.fontMetrics().horizontalAdvance(QStringLiteral("MMM 'yy")) + 14;
    const int fit = std::max(1, g.labels.width() / label_w);
    const int step = std::max(1, static_cast<int>(std::ceil(static_cast<double>(months_.size()) / fit)));
    int clear_from = g.labels.left() - 1; // where the next label may start
    for (int i = 0; i < months_.size(); i += step) {
        // A period that opens mid-month has a first month only days wide; its
        // label would sit under the next one, so a label is drawn only where
        // the last one has ended.
        if (months_[i].month < from_ && i + 1 < months_.size() &&
            x_for(months_[i + 1].month, g.labels) - g.labels.left() < label_w)
            continue;
        const QDate d = std::max(months_[i].month, from_);
        const int x = x_for(d, g.labels);
        if (x < clear_from || x + label_w > g.labels.right() + kAxisW)
            continue;
        clear_from = x + label_w;
        p.setPen(grid);
        p.drawLine(x, g.bars.bottom(), x, g.bars.bottom() + 3);
        p.setPen(dim);
        p.drawText(QRect(x + 2, g.labels.top(), label_w, kLabelH), Qt::AlignLeft | Qt::AlignVCenter,
                   months_[i].month.toString(QStringLiteral("MMM ''yy")));
    }
}

bool InsiderChart::event(QEvent* e) {
    if (e->type() != QEvent::ToolTip)
        return QWidget::event(e);
    auto* he = static_cast<QHelpEvent*>(e);
    if (marks_.isEmpty() || !from_.isValid()) {
        QToolTip::hideText();
        return true;
    }
    const Geometry g = geometry();
    const QPoint at = he->pos();

    // A marker under the pointer wins over everything behind it.
    int best = -1, best_d = 1 << 30;
    for (int i = 0; i < marks_.size(); ++i) {
        const QPoint c = anchor(marks_[i], g);
        const int d = (c - at).manhattanLength();
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    if (best >= 0 && best_d <= radius(marks_[best]) + 8) {
        const Mark& m = marks_[best];
        QString who = m.who.mid(0, 3).join(QStringLiteral(", "));
        if (m.who.size() > 3)
            who += QStringLiteral(" and %1 more").arg(m.who.size() - 3);
        QString text =
            QStringLiteral("%1 — %2\n%3\n%4 shares, %5%6")
                .arg(m.date.toString(QStringLiteral("d MMM yyyy")),
                     m.buy ? QStringLiteral("bought") : QStringLiteral("sold"), who, fmt::format_compact(m.shares),
                     money(m.value), m.lots > 1 ? QStringLiteral(" in %1 lots").arg(m.lots) : QString());
        // Only a close from that day or the last one before it is "that
        // day's": a trade before the first close in view (an IPO allocation,
        // dated ahead of the first day of trading) sits on a later price,
        // often far from what was paid, and is told so.
        if (const auto px = close_on_or_before(closes_, m.date))
            text += QStringLiteral("\nClose that day %1").arg(fmt::format_money(*px));
        else if (!closes_.isEmpty())
            text += QStringLiteral("\nNo close yet that day — drawn on the first, %1 on %2")
                        .arg(fmt::format_money(closes_.first().close),
                             closes_.first().date.toString(QStringLiteral("d MMM yyyy")));
        if (m.buy && !m.scored)
            text += QStringLiteral("\n10% owner or 10b5-1 plan — shown, not counted");
        else if (m.plan)
            text += QStringLiteral("\nUnder a 10b5-1 plan — scheduled in advance");
        QToolTip::showText(he->globalPos(), ui::tooltip_wrap(text), this);
        return true;
    }

    if (g.bars.adjusted(0, -2, 0, kLabelH).contains(at)) {
        for (const auto& m : months_) {
            const int x0 = x_for(std::max(m.month, from_), g.bars);
            const int x1 = x_for(std::min(m.month.addMonths(1).addDays(-1), to_), g.bars);
            if (at.x() < x0 || at.x() > x1)
                continue;
            QString text = m.month.toString(QStringLiteral("MMMM yyyy"));
            if (m.buys + m.sells == 0 && m.unscored_buy_value <= 0.0)
                text += QStringLiteral("\nNo open-market trades");
            else {
                text += QStringLiteral("\nBought %1 in %2 trade%3")
                            .arg(money(m.buy_value))
                            .arg(m.buys)
                            .arg(m.buys == 1 ? QString() : QStringLiteral("s"));
                if (m.unscored_buy_value > 0.0)
                    text += QStringLiteral("\n  plus %1 by 10% owners or under plans, not counted")
                                .arg(money(m.unscored_buy_value));
                text += QStringLiteral("\nSold %1 in %2 trade%3")
                            .arg(money(m.sell_value))
                            .arg(m.sells)
                            .arg(m.sells == 1 ? QString() : QStringLiteral("s"));
            }
            QToolTip::showText(he->globalPos(), ui::tooltip_wrap(text), this);
            return true;
        }
    }
    QToolTip::hideText();
    return true;
}

} // namespace finterm::screens
