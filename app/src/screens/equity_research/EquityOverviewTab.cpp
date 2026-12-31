// src/screens/equity_research/EquityOverviewTab.cpp
#include "screens/equity_research/EquityOverviewTab.h"

#include "core/errors/DataFailure.h"
#include "datahub/DataHub.h"
#include "screens/equity_research/PriceRangeStrip.h"
#include "screens/knowledge/HelpHint.h"
#include "services/equity/AnalystTargets.h"
#include "services/equity/EquityResearchService.h"
#include "services/equity/ReportService.h"
#include "services/markets/ExtendedHoursService.h"
#include "services/markets/MarketDataService.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QDateEdit>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollArea>
#include <QShowEvent>
#include <QSizePolicy>
#include <QTimeZone>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace finterm::screens {

namespace exthours = widgets::exthours;

namespace {
constexpr double kNoPrice = std::numeric_limits<double>::quiet_NaN();
} // namespace

// ── Accent colors without a theme token ──────────────────────────────────────
static constexpr const char* CYAN = "#22d3ee";
static constexpr const char* YELLOW = "#eab308";
static constexpr const char* BLUE = "#3b82f6";

static constexpr int FONT_KEY = 12;   // key labels
static constexpr int FONT_VAL = 13;   // value labels
static constexpr int FONT_TITLE = 12; // panel titles
static constexpr int FONT_DESC = 12;  // description text

// ── Panel helpers ─────────────────────────────────────────────────────────────

namespace {

QFrame* make_panel(const QString& title) {
    auto* f = new QFrame;
    f->setStyleSheet(QString("QFrame{background:%1;border:1px solid %2;border-radius:2px;}")
                         .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
    auto* vl = new QVBoxLayout(f);
    vl->setContentsMargins(10, 7, 10, 7);
    vl->setSpacing(4);

    if (!title.isEmpty()) {
        auto* lbl = new QLabel(title);
        lbl->setStyleSheet(QString("color:%1;font-size:%2px;font-weight:700;"
                                   "letter-spacing:1px;background:transparent;border:0;%3")
                               .arg(ui::colors::TEXT_PRIMARY())
                               .arg(FONT_TITLE)
                               .arg(ui::colors::HEADING_MARK));
        vl->addWidget(lbl);
        auto* sep = new QFrame;
        sep->setFrameShape(QFrame::HLine);
        sep->setFixedHeight(1);
        sep->setStyleSheet(QString("border:0;background:%1;").arg(ui::colors::BORDER_DIM()));
        vl->addWidget(sep);
    }
    return f;
}

// entry_id: if non-empty, appends a HelpHint "?" button after the key label.
// row_out: if given, the row is wrapped in its own widget (so it can be hidden).
QLabel* add_row(QFrame* panel, const QString& key, const char* val_color, const QString& entry_id = {},
                QWidget** row_out = nullptr) {
    auto* hl = new QHBoxLayout;
    hl->setSpacing(4);
    hl->setContentsMargins(0, 0, 0, 0);

    auto* k = new QLabel(key);
    k->setStyleSheet(QString("color:%1;font-size:%2px;background:transparent;border:0;")
                         .arg(ui::colors::TEXT_SECONDARY())
                         .arg(FONT_KEY));

    auto* v = new QLabel("\xe2\x80\x94");
    v->setStyleSheet(QString("color:%1;font-size:%2px;font-weight:600;background:transparent;border:0;")
                         .arg(val_color)
                         .arg(FONT_VAL));
    v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    hl->addWidget(k);
    if (!entry_id.isEmpty()) {
        auto* hint = new finterm::knowledge::HelpHint(entry_id, panel);
        hint->setFixedSize(14, 14);
        hl->addWidget(hint);
    }
    hl->addWidget(v, 1);
    if (row_out) {
        auto* row = new QWidget;
        row->setStyleSheet(QStringLiteral("background:transparent;border:0;"));
        row->setLayout(hl);
        static_cast<QVBoxLayout*>(panel->layout())->addWidget(row);
        *row_out = row;
    } else {
        static_cast<QVBoxLayout*>(panel->layout())->addLayout(hl);
    }
    return v;
}

} // anonymous namespace

// ══════════════════════════════════════════════════════════════════════════════
//  ResearchCandleCanvas — QPainter candlestick chart
// ══════════════════════════════════════════════════════════════════════════════

ResearchCandleCanvas::ResearchCandleCanvas(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(250);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true); // receive mouseMoveEvent without a button held
}

// 52-week band from the candle series, so it shares the chart's price basis.
//
// `info`'s fiftyTwoWeekHigh is Yahoo's own figure on its own (unadjusted)
// basis, while the chart and its crosshair are total-return adjusted. For a
// dividend payer the two disagree by the cumulative yield over the window,
// so "52w-hi −3.1%" was comparing two different definitions of price.
// Returns {high, low}; {0,0} when the series is too short to cover a year,
// in which case the caller falls back to the vendor figure.
static QPair<double, double> week52_from_candles(const QVector<services::equity::Candle>& candles) {
    if (candles.size() < 200) // ~1y of trading days; shorter can't span the window
        return {0.0, 0.0};
    const qint64 cutoff = candles.last().timestamp - 365LL * 24 * 3600;
    double hi = 0.0, lo = 0.0;
    for (const auto& c : candles) {
        if (c.timestamp < cutoff || c.high <= 0.0 || c.low <= 0.0)
            continue;
        hi = std::max(hi, c.high);
        lo = (lo == 0.0) ? c.low : std::min(lo, c.low);
    }
    return {hi, lo};
}

void ResearchCandleCanvas::set_candles(const QVector<services::equity::Candle>& candles, const QString& cs) {
    candles_ = candles;
    currency_sym_ = cs;
    dirty_ = true;
    hover_idx_ = -1; // candles changed; previous hover index is meaningless
    // A non-empty fetch result means the placeholder shouldn't show again
    // until a future clear() / explicit state change. An empty result keeps
    // whatever state the caller has set (NoData / Error).
    if (!candles.isEmpty())
        placeholder_state_ = PlaceholderState::Loading;
    update();
}

void ResearchCandleCanvas::clear() {
    candles_.clear();
    dirty_ = true;
    hover_idx_ = -1;
    placeholder_state_ = PlaceholderState::Loading;
    update();
}

void ResearchCandleCanvas::set_error_detail(const QString& raw) {
    if (error_detail_ == raw)
        return;
    error_detail_ = raw;
    if (placeholder_state_ == PlaceholderState::Error) {
        dirty_ = true;
        update();
    }
}

void ResearchCandleCanvas::set_placeholder_state(PlaceholderState state) {
    if (placeholder_state_ == state)
        return;
    placeholder_state_ = state;
    dirty_ = true;
    update();
}

void ResearchCandleCanvas::set_series_style(SeriesStyle style) {
    if (series_style_ == style)
        return;
    series_style_ = style;
    dirty_ = true;
    update();
}

void ResearchCandleCanvas::set_intraday(bool on) {
    if (intraday_ == on)
        return;
    intraday_ = on;
    dirty_ = true;
    update();
}

void ResearchCandleCanvas::set_log_scale(bool on) {
    if (log_scale_ == on)
        return;
    log_scale_ = on;
    dirty_ = true;
    update();
}

void ResearchCandleCanvas::set_show_volume(bool on) {
    if (show_volume_ == on)
        return;
    show_volume_ = on;
    dirty_ = true;
    update();
}

void ResearchCandleCanvas::set_show_sma(int period, bool on) {
    bool* target = nullptr;
    switch (period) {
        case 20:
            target = &show_sma20_;
            break;
        case 50:
            target = &show_sma50_;
            break;
        case 200:
            target = &show_sma200_;
            break;
        default:
            return;
    }
    if (*target == on)
        return;
    *target = on;
    dirty_ = true;
    update();
}

void ResearchCandleCanvas::set_comparisons(const QVector<Comparison>& list) {
    comparisons_ = list;
    dirty_ = true;
    update();
}

void ResearchCandleCanvas::set_earnings_events(const QVector<services::equity::EarningsEvent>& events) {
    earnings_events_ = events;
    dirty_ = true;
    update();
}

void ResearchCandleCanvas::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    dirty_ = true;
}

void ResearchCandleCanvas::paintEvent(QPaintEvent*) {
    if (dirty_) {
        rebuild_cache();
        dirty_ = false;
    }
    QPainter p(this);
    p.drawPixmap(0, 0, cache_);
    // Hover overlay is painted live (not into the cache) so a mouse
    // move only re-runs draw_hover_overlay's small overhead, not the
    // full candle re-render.
    if (hover_idx_ >= 0)
        draw_hover_overlay(p);
}

void ResearchCandleCanvas::rebuild_cache() {
    // Reset cached geometry up front; any early return below leaves
    // the hover overlay disabled rather than acting on stale numbers.
    last_plot_w_ = last_plot_h_ = last_start_ = last_count_ = 0;
    last_slot_w_ = 0.0;

    const int W = width();
    const int H = height();
    if (W <= 0 || H <= 0)
        return;

    cache_ = QPixmap(W, H);
    cache_.fill(QColor(ui::colors::BG_BASE()));

    QPainter p(&cache_);
    p.setRenderHint(QPainter::Antialiasing, false);

    const int total = candles_.size();
    if (total == 0) {
        // The LoadingOverlay sitting above the canvas already animates the
        // loading state, so the Loading placeholder draws nothing — anything
        // we drew would just sit dimly behind the overlay. NoData/Error are
        // shown directly because the overlay is hidden in those states.
        if (placeholder_state_ != PlaceholderState::Loading) {
            p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
            p.setFont(QFont("Consolas", 11));
            QString msg = QStringLiteral("No data available for this period");
            if (placeholder_state_ == PlaceholderState::Error) {
                if (error_detail_.isEmpty()) {
                    msg = QStringLiteral("Failed to load chart \u2014 try again");
                } else {
                    const auto f = data_failure::classify(error_detail_, QStringLiteral("Yahoo Finance"));
                    msg = data_failure::one_line(QStringLiteral("the chart"), f) + QStringLiteral("\n\nWhat to do: ") +
                          f.action;
                }
            }
            const int pad = qMin(60, cache_.width() / 8);
            p.drawText(cache_.rect().adjusted(pad, 0, -pad, 0), Qt::AlignCenter | Qt::TextWordWrap, msg);
        }
        return;
    }

    const int start = qMax(0, total - MAX_VISIBLE);
    const int count = total - start;

    // ── Plot-area geometry ───────────────────────────────────────────────────
    // Optional volume strip steals VOLUME_FRAC of the available plot height.
    // Layout (top to bottom): price plot | (gap) | volume strip | time axis.
    const int plot_w = W - PRICE_AXIS_W;
    const int total_plot_h = H - TIME_AXIS_H;
    if (plot_w <= 0 || total_plot_h <= 0)
        return;
    const int volume_gap = show_volume_ ? 4 : 0;
    const int volume_h = show_volume_ ? qMax(36, static_cast<int>(total_plot_h * VOLUME_FRAC)) : 0;
    const int plot_h = total_plot_h - volume_h - volume_gap;
    if (plot_h <= 0)
        return;
    const int volume_top = plot_h + volume_gap;

    // ── Price range (over visible window) ────────────────────────────────────
    double lo = 1e18, hi = 0.0;
    for (int i = start; i < total; ++i) {
        lo = std::min(lo, candles_[i].low);
        hi = std::max(hi, candles_[i].high);
    }
    if (lo >= hi)
        return;

    // Extend the range to include each comparison series' actual closes.
    // Comparison curves are rendered at the comp's own prices (so the user
    // can read e.g. GOOG ≈ $190 directly off the y-axis when GOOG is in
    // the chart), which means the y-axis has to span the union of all
    // tickers' visible ranges. For mixed price levels (AMZN ~$220, MSFT
    // ~$500), this compresses each ticker's vertical band — accepted as
    // the cost of showing real prices instead of relative performance.
    if (!comparisons_.isEmpty() && count > 0) {
        const qint64 anchor_ts = candles_[start].timestamp;
        for (const auto& comp : comparisons_) {
            if (comp.candles.isEmpty())
                continue;
            // Walk the same time window we'll render. Anchor index lets us
            // skip the comp's pre-window candles for the y-range too.
            int comp_anchor_idx = -1;
            for (int k = 0; k < comp.candles.size(); ++k) {
                if (comp.candles[k].timestamp >= anchor_ts) {
                    comp_anchor_idx = k;
                    break;
                }
            }
            if (comp_anchor_idx < 0)
                continue;
            int j = comp_anchor_idx;
            for (int i = 0; i < count; ++i) {
                const qint64 ts_i = candles_[start + i].timestamp;
                while (j + 1 < comp.candles.size() && comp.candles[j + 1].timestamp <= ts_i)
                    ++j;
                const double v = comp.candles[j].close;
                if (v > 0.0) {
                    lo = std::min(lo, v);
                    hi = std::max(hi, v);
                }
            }
        }
    }

    const double margin = (hi - lo) * 0.06;
    lo -= margin;
    hi += margin;

    // Log-scale projection — kept as a single lambda so SMA/candle/grid all
    // share the same mapping. lo_l/hi_l are precomputed; log(<=0) guarded.
    const double lo_l = log_scale_ ? std::log(qMax(1e-9, lo)) : lo;
    const double hi_l = log_scale_ ? std::log(qMax(1e-9, hi)) : hi;
    auto py = [&](double price) -> int {
        if (log_scale_) {
            const double v = std::log(qMax(1e-9, price));
            return static_cast<int>(plot_h - (v - lo_l) / (hi_l - lo_l) * plot_h);
        }
        return static_cast<int>(plot_h - (price - lo) / (hi - lo) * plot_h);
    };

    // ── Price-plot grid lines ────────────────────────────────────────────────
    p.setPen(QPen(QColor(ui::colors::BORDER_DIM()), 1, Qt::DotLine));
    for (int g = 1; g < 6; ++g) {
        int gy = plot_h * g / 6;
        p.drawLine(0, gy, plot_w, gy);
    }

    // Candle layout
    const double slot_w = static_cast<double>(plot_w) / count;
    const int body_w = qMax(1, static_cast<int>(slot_w * 0.65));
    const int half = body_w / 2;

    // Snapshot the visible-window geometry for mouseMoveEvent /
    // draw_hover_overlay — they map cursor x → candle without
    // re-deriving the layout.
    last_plot_w_ = plot_w;
    last_plot_h_ = plot_h;
    last_start_ = start;
    last_count_ = count;
    last_slot_w_ = slot_w;

    const QColor bull_color(ui::colors::POSITIVE.get());
    const QColor bear_color(ui::colors::NEGATIVE.get());
    const QColor wick_bull("#2a9d5c");
    const QColor wick_bear("#b83a3a");

    // ── Line / area: the close, one point per bar ───────────────────────────
    if (series_style_ != SeriesStyle::Candles && count > 0) {
        QPainterPath line;
        for (int i = 0; i < count; ++i) {
            const QPointF pt((i + 0.5) * slot_w, py(candles_[start + i].close));
            if (i == 0)
                line.moveTo(pt);
            else
                line.lineTo(pt);
        }
        // Coloured by the window's net direction, as every quote screen does.
        const bool up = candles_[start + count - 1].close >= candles_[start].close;
        const QColor col = up ? bull_color : bear_color;
        if (series_style_ == SeriesStyle::Area) {
            QPainterPath area = line;
            area.lineTo((count - 0.5) * slot_w, plot_h);
            area.lineTo(0.5 * slot_w, plot_h);
            area.closeSubpath();
            QLinearGradient g(0, 0, 0, plot_h);
            QColor top = col;
            top.setAlpha(90);
            QColor bot = col;
            bot.setAlpha(8);
            g.setColorAt(0, top);
            g.setColorAt(1, bot);
            p.fillPath(area, g);
        }
        p.setPen(QPen(col, 1.6));
        p.setBrush(Qt::NoBrush);
        p.drawPath(line);
    }

    // ── Candles ──────────────────────────────────────────────────────────────
    for (int i = 0; i < count && series_style_ == SeriesStyle::Candles; ++i) {
        const auto& c = candles_[start + i];
        const int cx = static_cast<int>((i + 0.5) * slot_w);
        const bool bull = c.close >= c.open;
        const QColor& col = bull ? bull_color : bear_color;
        const QColor& wcol = bull ? wick_bull : wick_bear;

        const int open_y = py(c.open);
        const int close_y = py(c.close);
        const int high_y = py(c.high);
        const int low_y = py(c.low);

        const int body_top = std::min(open_y, close_y);
        const int body_bot = std::max(open_y, close_y);
        const int body_h = qMax(1, body_bot - body_top);

        p.setPen(QPen(wcol, 1));
        p.drawLine(cx, high_y, cx, body_top);
        p.drawLine(cx, body_bot, cx, low_y);
        p.fillRect(cx - half, body_top, body_w, body_h, col);
    }

    // ── SMA overlays ─────────────────────────────────────────────────────────
    // Computed across the full candles_ array in one O(n) pass per period.
    // Skipped if the array is shorter than the SMA window (no value to draw).
    auto compute_sma = [&](int period) -> QVector<double> {
        QVector<double> out(candles_.size(), std::numeric_limits<double>::quiet_NaN());
        if (static_cast<int>(candles_.size()) < period)
            return out;
        double sum = 0.0;
        for (int i = 0; i < period; ++i)
            sum += candles_[i].close;
        out[period - 1] = sum / period;
        for (int i = period; i < candles_.size(); ++i) {
            sum += candles_[i].close - candles_[i - period].close;
            out[i] = sum / period;
        }
        return out;
    };
    auto draw_sma = [&](int period, const QColor& color) {
        if (static_cast<int>(candles_.size()) < period)
            return;
        const auto sma = compute_sma(period);
        p.setPen(QPen(color, 1, Qt::SolidLine));
        QPainterPath path;
        bool started = false;
        for (int i = 0; i < count; ++i) {
            const double v = sma[start + i];
            if (std::isnan(v))
                continue;
            const QPointF pt(static_cast<double>(i + 0.5) * slot_w, py(v));
            if (!started) {
                path.moveTo(pt);
                started = true;
            } else
                path.lineTo(pt);
        }
        if (started)
            p.drawPath(path);
    };
    p.setRenderHint(QPainter::Antialiasing, true);
    if (show_sma20_)
        draw_sma(20, QColor("#3b82f6")); // blue
    if (show_sma50_)
        draw_sma(50, QColor("#a855f7")); // purple
    if (show_sma200_)
        draw_sma(200, QColor("#eab308")); // amber

    // ── Comparison overlays ──────────────────────────────────────────────────
    // Comparison curves render at the comp's actual closing prices on the
    // same y-axis as the primary's candles. The y-range pass above already
    // extended lo/hi to include each comp's visible range, so the labels
    // span the union and every series is readable. Tradeoff vs normalized
    // overlay: relative performance is harder to eyeball, but the user can
    // read each ticker's actual price directly off the axis.
    if (!comparisons_.isEmpty() && count > 0) {
        for (const auto& comp : comparisons_) {
            if (comp.candles.isEmpty())
                continue;
            // Find comp's anchor: first candle at or after candles_[start]'s
            // timestamp. Linear scan — comparisons are date-sorted ascending.
            const qint64 anchor_ts = candles_[start].timestamp;
            int comp_anchor_idx = -1;
            for (int k = 0; k < comp.candles.size(); ++k) {
                if (comp.candles[k].timestamp >= anchor_ts) {
                    comp_anchor_idx = k;
                    break;
                }
            }
            if (comp_anchor_idx < 0)
                continue;

            p.setPen(QPen(comp.color, 1.5, Qt::SolidLine));
            QPainterPath path;
            bool started = false;
            int j = comp_anchor_idx;
            for (int i = 0; i < count; ++i) {
                const qint64 ts_i = candles_[start + i].timestamp;
                // Advance j until comp.candles[j].timestamp >= ts_i (sparse
                // matching — we paint the comp's latest known close at or
                // before each primary candle). j only moves forward.
                while (j + 1 < comp.candles.size() && comp.candles[j + 1].timestamp <= ts_i)
                    ++j;
                const double y_value = comp.candles[j].close;
                const QPointF pt(static_cast<double>(i + 0.5) * slot_w, py(y_value));
                if (!started) {
                    path.moveTo(pt);
                    started = true;
                } else
                    path.lineTo(pt);
            }
            if (started)
                p.drawPath(path);
        }
        // The comparison legend (color + symbol + return + price) used to
        // be painted on the canvas here. It's now an always-visible widget
        // row above the canvas owned by EquityOverviewTab — kept in sync
        // with crosshair position via the hover_changed signal.
    }
    p.setRenderHint(QPainter::Antialiasing, false);

    // ── Earnings markers ─────────────────────────────────────────────────────
    // For each event, find the first visible candle whose timestamp ≥ the
    // event time; draw a dashed vertical line + small "E" badge above the
    // chart. Events outside the visible window are skipped.
    if (!earnings_events_.isEmpty()) {
        const qint64 first_ts = candles_[start].timestamp;
        const qint64 last_ts = candles_.last().timestamp;
        QPen earn_pen(QColor(255, 200, 64, 140), 1, Qt::DashLine);
        QFont earn_font("Consolas", 8, QFont::Bold);
        QFontMetrics efm(earn_font);
        for (const auto& e : earnings_events_) {
            if (e.timestamp < first_ts || e.timestamp > last_ts)
                continue;
            // Binary-search the visible slice for the first candle ≥ event ts.
            int lo_i = 0, hi_i = count - 1, found = -1;
            while (lo_i <= hi_i) {
                const int mid = (lo_i + hi_i) / 2;
                if (candles_[start + mid].timestamp >= e.timestamp) {
                    found = mid;
                    hi_i = mid - 1;
                } else {
                    lo_i = mid + 1;
                }
            }
            if (found < 0)
                continue;
            const int ex = static_cast<int>((found + 0.5) * slot_w);
            p.setPen(earn_pen);
            p.drawLine(ex, 0, ex, plot_h + volume_h + volume_gap);
            p.setPen(QColor(255, 200, 64, 230));
            p.setFont(earn_font);
            // Pick color tinge by surprise sign (only if we have actual data).
            QString label = "E";
            if (e.has_actual && e.has_surprise) {
                label = e.surprise_pct >= 0 ? "E+" : "E-";
                p.setPen(QColor(e.surprise_pct >= 0 ? ui::colors::POSITIVE.get() : ui::colors::NEGATIVE.get()));
            }
            const int tw = efm.horizontalAdvance(label);
            p.drawText(ex - tw / 2, efm.ascent() + 2, label);
        }
    }

    // ── Volume strip ─────────────────────────────────────────────────────────
    if (show_volume_) {
        // Range over visible window only — different period selections have
        // very different volume scales (5Y dwarfs 1M).
        double vmax = 1.0;
        for (int i = start; i < total; ++i)
            vmax = std::max(vmax, static_cast<double>(candles_[i].volume));
        // Strip border
        p.setPen(QPen(QColor(ui::colors::BORDER_DIM()), 1));
        p.drawLine(0, volume_top, plot_w, volume_top);
        for (int i = 0; i < count; ++i) {
            const auto& c = candles_[start + i];
            if (c.volume <= 0)
                continue;
            const int cx = static_cast<int>((i + 0.5) * slot_w);
            const bool bull = c.close >= c.open;
            QColor col = bull ? bull_color : bear_color;
            col.setAlpha(180);
            const int bar_h = qMax(1, static_cast<int>(c.volume / vmax * (volume_h - 2)));
            const int by = volume_top + 1 + (volume_h - 2 - bar_h);
            p.fillRect(cx - half, by, body_w, bar_h, col);
        }
    }

    // ── Price axis (right) ───────────────────────────────────────────────────
    p.setPen(QPen(QColor(ui::colors::BORDER_DIM.get()), 1));
    p.drawLine(plot_w, 0, plot_w, plot_h);

    QFont lbl_font("Consolas", 9);
    p.setFont(lbl_font);
    QFontMetrics fm(lbl_font);
    p.setPen(QColor(ui::colors::TEXT_SECONDARY.get()));

    const bool is_large = hi > 1000;
    for (int g = 0; g <= 6; ++g) {
        // In log mode, distribute the tick prices in log space so the labels
        // match the visual position. In linear mode this is just lo+(hi-lo)*t.
        double price;
        if (log_scale_) {
            const double t = static_cast<double>(g) / 6.0;
            price = std::exp(lo_l + (hi_l - lo_l) * t);
        } else {
            price = lo + (hi - lo) * g / 6.0;
        }
        int gy = py(price);
        QString txt = currency_sym_ + (is_large ? QString::number(price, 'f', 0) : QString::number(price, 'f', 2));
        p.drawText(plot_w + 6, gy + fm.ascent() / 2, txt);
    }

    // ── Time axis (bottom — sits below volume strip if present) ──────────────
    const int time_axis_y = plot_h + volume_h + volume_gap;
    p.setPen(QPen(QColor(ui::colors::BORDER_DIM.get()), 1));
    p.drawLine(0, time_axis_y, plot_w, time_axis_y);

    p.setPen(QColor(ui::colors::TEXT_SECONDARY.get()));
    const qint64 span_sec = candles_.last().timestamp - candles_.first().timestamp;
    const int label_step = qMax(1, count / 8);

    for (int i = 0; i < count; i += label_step) {
        const auto& c = candles_[start + i];
        // Exchange-midnight stamp → calendar date (plain UTC was a day early
        // for exchanges east of Greenwich); see ui::formatting::bar_date.
        const QDate d = ui::formatting::bar_date(c.timestamp);
        QString label;
        if (intraday_) {
            // A real instant: read it in market time. Multi-day intraday
            // windows lead with the weekday so a session boundary is visible.
            // EVENT-STAMP: intraday bar — ET, the session it belongs to.
            const auto et = QDateTime::fromSecsSinceEpoch(c.timestamp).toTimeZone(QTimeZone("America/New_York"));
            label = span_sec > 86400 ? et.toString("ddd HH:mm") : et.toString("HH:mm");
        } else if (span_sec > 365LL * 86400)
            label = d.toString("MMM yy");
        else if (span_sec > 60LL * 86400)
            label = d.toString("dd MMM");
        else
            label = d.toString("dd MMM");

        int lx = static_cast<int>((i + 0.5) * slot_w);
        int tw = fm.horizontalAdvance(label);
        if (lx - tw / 2 > 0 && lx + tw / 2 < plot_w)
            p.drawText(lx - tw / 2, time_axis_y + TIME_AXIS_H - 4, label);
    }

    // Last candle close price line — drawn after volume so it doesn't get
    // hidden if the user toggles volume.
    if (!candles_.isEmpty()) {
        double last_close = candles_.last().close;
        int ly = py(last_close);
        p.setPen(QPen(QColor(ui::colors::AMBER.get()), 1, Qt::DashLine));
        p.drawLine(0, ly, plot_w, ly);
    }
}

void ResearchCandleCanvas::set_hover_idx(int idx) {
    if (idx == hover_idx_)
        return;
    hover_idx_ = idx;
    update(); // cached-pixmap blit + overlay, cheap
    emit hover_changed(idx);
}

void ResearchCandleCanvas::mouseMoveEvent(QMouseEvent* event) {
    QWidget::mouseMoveEvent(event);
    if (last_count_ <= 0 || last_slot_w_ <= 0.0) {
        set_hover_idx(-1);
        return;
    }
    const int x = event->position().toPoint().x();
    const int y = event->position().toPoint().y();
    // Outside the plot area? Drop hover.
    if (x < 0 || x >= last_plot_w_ || y < 0 || y >= last_plot_h_) {
        set_hover_idx(-1);
        return;
    }
    int visible_i = static_cast<int>(x / last_slot_w_);
    visible_i = std::clamp(visible_i, 0, last_count_ - 1);
    set_hover_idx(last_start_ + visible_i);
}

void ResearchCandleCanvas::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    set_hover_idx(-1);
}

void ResearchCandleCanvas::draw_hover_overlay(QPainter& p) {
    if (hover_idx_ < 0 || hover_idx_ >= candles_.size())
        return;
    if (last_count_ <= 0 || last_slot_w_ <= 0.0)
        return;

    const int visible_i = hover_idx_ - last_start_;
    if (visible_i < 0 || visible_i >= last_count_)
        return;

    // Only the dashed vertical crosshair lives on the canvas now. The
    // OHLC/Δ/vol/52w/SMA50 readout that used to render at the top-left of
    // the plot is now an always-visible widget row (primary stats strip)
    // owned by EquityOverviewTab, kept in sync via the hover_changed signal.
    const int cx = static_cast<int>((visible_i + 0.5) * last_slot_w_);
    p.setPen(QPen(QColor(ui::colors::TEXT_SECONDARY()), 1, Qt::DashLine));
    p.drawLine(cx, 0, cx, last_plot_h_);
}

// ══════════════════════════════════════════════════════════════════════════════
//  EquityOverviewTab
// ══════════════════════════════════════════════════════════════════════════════

EquityOverviewTab::EquityOverviewTab(QWidget* parent) : QWidget(parent) {
    build_ui();
    // No connects here — subscriptions are bound per-symbol in set_symbol()
    // via QueryStore. The legacy broadcast signals still fire on the service
    // for non-migrated tabs (Analysis, Technicals, …); we just don't listen
    // to them anymore. QueryStore::subscribe is responsible for routing the
    // State tuple only to subscribers of the matching key.
}

void EquityOverviewTab::set_symbol(const QString& symbol, bool force) {
    if (symbol.isEmpty())
        return;
    if (!force && symbol == current_symbol_)
        return;
    current_symbol_ = symbol;
    // Comparisons are picked per-primary (Apple → Msft/Goog; Boeing →
    // Lockheed/RTX). Switching primary invalidates that choice, so clear
    // the running comparison set, the canvas overlay, and the chip strip.
    comp_state_.clear();
    if (candle_canvas_)
        candle_canvas_->set_comparisons({});
    rebuild_comp_strip();
    emit comparisons_changed({});
    // Restore the previously-saved chart view for this ticker (period +
    // overlay toggles + custom range). load_chart_view sets current_period_
    // before we subscribe below so the historical fetch uses the restored
    // period in one shot — avoids a wasted fetch for the default period.
    load_chart_view(symbol);
    if (candle_canvas_) {
        candle_canvas_->clear();
        candle_canvas_->set_placeholder_state(ResearchCandleCanvas::PlaceholderState::Loading);
    }
    // The primary stats strip is always visible now, so the prior ticker's
    // OHLC/Δ/52w/SMA50 must be blanked the moment we switch symbol —
    // otherwise it lingers for the duration of the historical+info fetch.
    cached_candles_.clear();
    cached_info_ = {};
    // Same trap as cached_quote_ below: {} leaves valid at its default (true),
    // so the guard on refresh_target_rows() would pass with a blank profile
    // and the first quote — 60s TTL, almost always ahead of info's 1800s —
    // would overwrite the "—" clear_info_panels() just wrote with a confident
    // "N/A" analyst count for a symbol whose profile had not loaded.
    cached_info_.valid = false;
    // Provenance is cleared with the data it describes. Left set, data_as_of()
    // kept aging the PREVIOUS symbol's timestamps, so the freshness chip
    // reported an age for numbers that were no longer on screen — and kept
    // reporting one even after the new symbol's data landed, because the
    // oldest of the three was still the old ticker's.
    quote_as_of_ = QDateTime();
    info_as_of_ = QDateTime();
    hist_as_of_ = QDateTime();
    // Reset the quote too. Otherwise the prior symbol's OHLC/volume lingers in
    // the TODAY'S TRADING panel, and — worse — apply_info_state() re-applies the
    // stale cached_quote_ when the new symbol's info arrives before (or instead
    // of) its quote, so the panel keeps showing the old ticker's numbers.
    cached_quote_ = {};
    cached_quote_.valid = false; // {} leaves valid at its default (true); force-clear
                                 // so apply_info_state() genuinely skips re-applying
                                 // this empty quote over the new symbol's "--" labels.
    for (QLabel* l : {current_val_, open_val_})
        if (l)
            l->setText(QStringLiteral("--"));
    show_book(0, 0);
    live_price_ = 0;
    live_change_pct_ = 0;
    if (high_val_)
        high_val_->setText(QStringLiteral("--"));
    if (low_val_)
        low_val_->setText(QStringLiteral("--"));
    if (prev_close_val_)
        prev_close_val_->setText(QStringLiteral("--"));
    if (vol_val_)
        vol_val_->setText(QStringLiteral("--"));

    clear_info_panels();
    set_info_loading(true);
    update_primary_stats_row(-1);
    if (loading_overlay_)
        loading_overlay_->show_loading("LOADING OVERVIEW\xe2\x80\xa6");

    // How old the targets behind the consensus are. Asked for apart from the
    // info payload: it has its own, shorter life, and the card stands without it.
    firm_targets_.clear();
    targets_ref_close_ = std::numeric_limits<double>::quiet_NaN();
    render_target_age_detail();
    fetch_target_age();
    // Asked again every ten minutes while the symbol stays up: a target
    // published this morning must not leave "9 days ago" on the card all day,
    // and a lookup that failed gets another try.
    if (!targets_timer_) {
        targets_timer_ = new QTimer(this);
        targets_timer_->setInterval(10 * 60 * 1000);
        connect(targets_timer_, &QTimer::timeout, this, [this]() {
            if (isVisible() && !current_symbol_.isEmpty())
                fetch_target_age();
        });
    }
    targets_timer_->start();

    // The previous symbol's sessions go with it; the panel reads a dash until
    // this one's arrive. Asked again every minute while the tab is up — an
    // extended session moves, and the regular quote does not carry it.
    ext_sessions_ = {};
    ext_answered_ = false;
    watch_extended_hours();
    render_extended_sessions();
    fetch_extended_sessions();
    if (!ext_timer_) {
        ext_timer_ = new QTimer(this);
        ext_timer_->setInterval(60 * 1000);
        connect(ext_timer_, &QTimer::timeout, this, [this]() {
            if (isVisible() && !current_symbol_.isEmpty())
                fetch_extended_sessions();
        });
    }
    ext_timer_->start(60 * 1000); // not whatever pace the previous symbol left it at

    if (!book_timer_) {
        book_timer_ = new QTimer(this);
        book_timer_->setInterval(30 * 1000);
        connect(book_timer_, &QTimer::timeout, this, [this]() { fetch_book(); });
    }
    book_timer_->start();
    fetch_book();
    follow_live_quote();

    // Drop every prior subscription before rebinding. Without this, a late
    // resolve for the previous symbol (quote/info/historical) would still
    // call into apply_*_state with stale data — exactly the filter-on-
    // receive bug class QueryStore is meant to eliminate.
    auto& store = services::query::QueryStore::instance();
    store.unsubscribe_all(this);

    auto& svc = services::equity::EquityResearchService::instance();
    svc.subscribe_quote(this, symbol, [this](const services::query::QueryStore::State& s) { apply_quote_state(s); });
    svc.subscribe_info(this, symbol, [this](const services::query::QueryStore::State& s) { apply_info_state(s); });
    svc.subscribe_historical(this, symbol, current_period_,
                             [this](const services::query::QueryStore::State& s) { apply_historical_state(s); });
    current_historical_key_ = "equity:candles:" + symbol + ":" + current_period_;

    // Speculatively warm the most-likely-next periods. yfinance's
    // ticker.history is the heaviest call after .info, so pre-fetching while
    // the user examines the current period turns subsequent period clicks
    // into cache hits. Strategy: warm the longest non-active period (5Y) and
    // the most common alternative (1Y) — covers the typical drill-out
    // behavior. No-op for whichever one matches current_period_.
    for (const QString& period : {QStringLiteral("1y"), QStringLiteral("5y")}) {
        if (period != current_period_)
            svc.prefetch_historical(symbol, period);
    }

    // Earnings markers re-bind to the new symbol if the toggle is on.
    refresh_earnings_subscription();
}

// ── Build UI ──────────────────────────────────────────────────────────────────

void EquityOverviewTab::build_ui() {
    setStyleSheet(QString("background:%1;").arg(ui::colors::BG_BASE()));

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("background:transparent;border:0;");
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    auto* content = new QWidget(this);
    content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* vl = new QVBoxLayout(content);
    vl->setContentsMargins(8, 8, 8, 8);
    vl->setSpacing(6);

    auto* top = new QHBoxLayout;
    top->setSpacing(6);

    auto* col1 = build_col1();
    col1->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    col1->setFixedWidth(220);

    // build_chart_panel() creates candle_canvas_ as a member side effect.
    auto* chart = build_chart_panel();
    chart->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    auto* col4 = build_col4();
    col4->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    col4->setFixedWidth(220);

    top->addWidget(col1);
    top->addWidget(chart, 1);
    top->addWidget(col4);

    vl->addLayout(top, 1);
    auto* bottom = build_bottom_row();
    vl->addWidget(bottom, 0);

    scroll->setWidget(content);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);

    // Scope the loading overlay to the candle canvas only — not the whole
    // tab. Side panels (Today's Trading, Valuation, etc.) populate as their
    // own signals arrive and stay readable; period buttons remain clickable
    // so the user can switch periods to interrupt a slow 5Y fetch.
    loading_overlay_ = new ui::LoadingOverlay(candle_canvas_);
    add_info_overlay(col4);
    add_info_overlay(bottom);
}

void EquityOverviewTab::add_info_overlay(QWidget* over) {
    auto* o = new ui::LoadingOverlay(over);
    // Click-through: the panels' tooltips and links stay reachable while a
    // slow profile is in flight.
    o->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    info_overlays_.append(o);
}

// ── Column 1: Trading + Valuation + Share Stats ───────────────────────────────

QWidget* EquityOverviewTab::build_col1() {
    auto* w = new QWidget(this);
    auto* vl = new QVBoxLayout(w);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(6);
    vl->addWidget(build_trading_panel());
    // Today's Trading is quote-driven and Extended Hours has its own fetch;
    // these two are info-driven.
    for (QWidget* p : {build_valuation_panel(), build_share_stats_panel()}) {
        vl->addWidget(p);
        add_info_overlay(p);
    }
    auto* ext = build_extended_panel();
    // Last, at its content's height like the panels above it: the sessions it
    // has, no more; the column's spare room stays below it.
    ext->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    vl->addWidget(ext);
    // Its own overlay, not one of the info overlays: it loads on its own fetch.
    // Tall enough for the loading box while there is only a note in it.
    ext->setMinimumHeight(150);
    ext_loading_ = new ui::LoadingOverlay(ext);
    ext_loading_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    vl->addStretch(1);
    return w;
}

QWidget* EquityOverviewTab::build_trading_panel() {
    auto* p = make_panel("TODAY'S TRADING");
    current_val_ = add_row(p, "CURRENT", ui::colors::TEXT_PRIMARY);
    current_val_->setTextFormat(Qt::RichText);
    current_val_->setToolTip(QStringLiteral("The last price and today's move — the same quote the portfolio shows."));
    bid_val_ = add_row(p, "BID", ui::colors::POSITIVE, "bid-ask-spread");
    ask_val_ = add_row(p, "ASK", ui::colors::NEGATIVE, "bid-ask-spread");
    for (QLabel* l : {bid_val_, ask_val_})
        l->setToolTip(QStringLiteral("Best bid / ask from Nasdaq's real-time quote, refreshed every 30 s.\n"
                                     "US listings only; a dash when there is no book (other exchanges,\n"
                                     "futures, FX, crypto) or one side is empty."));
    open_val_ = add_row(p, "OPEN", CYAN);
    high_val_ = add_row(p, "HIGH", ui::colors::POSITIVE);
    low_val_ = add_row(p, "LOW", ui::colors::NEGATIVE);
    prev_close_val_ = add_row(p, "PREV CLOSE", ui::colors::TEXT_PRIMARY);
    vol_val_ = add_row(p, "VOLUME", YELLOW, "volume");
    // Its own height, tight rows, no stretch: the spare space goes to Extended Hours.
    static_cast<QVBoxLayout*>(p->layout())->setSpacing(2);
    p->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    return p;
}

QWidget* EquityOverviewTab::build_extended_panel() {
    auto* p = make_panel("EXTENDED HOURS");
    p->setToolTip(exthours::ext_definition());
    auto* pl = static_cast<QVBoxLayout*>(p->layout());
    // The portfolio's EXT% readings (fetch and live stream) move the headlines.
    connect(&services::ExtendedHoursService::instance(), &services::ExtendedHoursService::quotes_changed, this,
            [this](const QSet<QString>& syms) {
                if (isVisible() && syms.contains(current_symbol_))
                    render_extended_sessions();
            });

    ext_note_ = new QLabel(ui::formatting::placeholder());
    ext_note_->setWordWrap(true);
    ext_note_->setStyleSheet(QString("color:%1;font-size:%2px;background:transparent;border:0;")
                                 .arg(ui::colors::TEXT_SECONDARY())
                                 .arg(FONT_KEY));
    pl->addWidget(ext_note_);

    for (ExtBlock& b : ext_blocks_) {
        // The panel's stylesheet is a QFrame rule and would box this in too.
        b.box = new QFrame;
        b.box->setStyleSheet(QStringLiteral("QFrame{background:transparent;border:0;}"));
        auto* bl = new QVBoxLayout(b.box);
        bl->setContentsMargins(0, 2, 0, 2);
        bl->setSpacing(1);

        auto* head = new QHBoxLayout;
        head->setContentsMargins(0, 0, 0, 0);
        head->setSpacing(4);
        b.title = new QLabel;
        b.title->setTextFormat(Qt::RichText);
        b.title->setStyleSheet(
            QString("color:%1;font-size:11px;font-weight:700;letter-spacing:1px;background:transparent;border:0;")
                .arg(CYAN));
        // The session's ET window. No "ET": the 220px column cut it off.
        b.window = new QLabel;
        b.window->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        b.window->setStyleSheet(
            QString("color:%1;font-size:11px;background:transparent;border:0;").arg(ui::colors::TEXT_SECONDARY()));
        head->addWidget(b.title);
        head->addWidget(b.window, 1);
        bl->addLayout(head);

        b.price = add_row(b.box, "PRICE", ui::colors::TEXT_PRIMARY);
        b.price->setTextFormat(Qt::RichText);
        b.last = add_row(b.box, "LAST", ui::colors::TEXT_PRIMARY);
        b.last->setTextFormat(Qt::RichText);
        b.range = add_row(b.box, "RANGE", ui::colors::TEXT_PRIMARY, {}, &b.bar_rows[0]);
        b.volume = add_row(b.box, "VOLUME", YELLOW, {}, &b.bar_rows[1]);
        b.box->hide();
        pl->addWidget(b.box);
    }
    // Overnight prints reach finterm only as they happen (Yahoo's quote and
    // bars carry none): with none seen since the last close, say why the
    // block is missing rather than leave it to look like an omission.
    ext_on_note_ = new QLabel(QStringLiteral("OVERNIGHT — none received"));
    ext_on_note_->setToolTip(
        QStringLiteral("Overnight session 20:00–04:00 ET: no print received since the last close.\n"
                       "Yahoo's quote and minute bars carry no overnight trades; they arrive only live,\n"
                       "while a finterm screen showing this symbol is open."));
    ext_on_note_->setStyleSheet(
        QString("color:%1;font-size:11px;background:transparent;border:0;").arg(ui::colors::TEXT_SECONDARY()));
    ext_on_note_->hide();
    pl->addWidget(ext_on_note_);
    pl->addStretch();
    return p;
}

void EquityOverviewTab::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // The refresh tick is skipped while the tab is hidden; coming back to it
    // must not show an hour-old session as LIVE until the next tick.
    // Also when the first fetch never answered: its retry tick was skipped too.
    if (!current_symbol_.isEmpty() && !(ext_answered_ && ext_sessions_.unsupported))
        fetch_extended_sessions();
    watch_extended_hours();
    fetch_book(); // its tick is skipped while hidden: what is shown may be minutes old
    follow_live_quote();
}

void EquityOverviewTab::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    watch_extended_hours();
    follow_live_quote();
}

void EquityOverviewTab::watch_extended_hours() {
    // The headline prices are the portfolio's EXT% readings, overnight
    // included — watched (fetched + streamed) only while the tab is up, and
    // only for an instrument that has US extended sessions at all.
    QStringList syms;
    if (isVisible() && exthours::has_us_extended_session(current_symbol_))
        syms << current_symbol_;
    services::ExtendedHoursService::instance().watch(this, syms);
}

void EquityOverviewTab::fetch_extended_sessions() {
    const QString symbol = current_symbol_;
    if (symbol.isEmpty())
        return;
    services::equity::fetch_extended_sessions(symbol, this, [this, symbol](bool ok, QJsonObject r, QString) {
        if (symbol != current_symbol_)
            return;
        if (!ok) {
            // A failed refresh keeps what is shown; the next minute asks again.
            // With nothing shown yet, say so — a bare dash reads as "loading".
            if (!ext_answered_ && ext_note_) {
                if (ext_loading_)
                    ext_loading_->hide_loading(); // a failure is said, not animated
                ext_note_->setText(QStringLiteral("Extended-hours data did not arrive — trying again shortly."));
            }
            // What is shown stays, but not as LIVE: nothing vouches for that
            // any more, and the session may have ended since.
            if (ext_answered_ && (ext_sessions_.after_hours.live || ext_sessions_.pre_market.live)) {
                ext_sessions_.after_hours.live = false;
                ext_sessions_.pre_market.live = false;
                render_extended_sessions();
            }
            return;
        }
        ext_sessions_ = services::equity::parse_extended_sessions(r);
        ext_answered_ = true;
        // An instrument with no extended session will not grow one: stop
        // asking. One that simply has not traded outside regular hours lately
        // (a fund priced once a day, a thin listing) is looked at now and then.
        if (ext_timer_) {
            const bool any = ext_sessions_.after_hours.valid || ext_sessions_.pre_market.valid;
            if (ext_sessions_.unsupported)
                ext_timer_->stop();
            else
                ext_timer_->start(any ? 60 * 1000 : 10 * 60 * 1000);
        }
        render_extended_sessions();
    });
}

void EquityOverviewTab::render_ext_block(ExtBlock& b, const services::equity::ExtSession& s, exthours::ExtSide side,
                                         bool latest) {
    b.box->setVisible(s.valid);
    if (!s.valid)
        return;
    // Live is a green dot (tooltip says so): the column has no room for the word.
    const QString name = exthours::ext_side_name(side).toUpper();
    b.title->setText(s.live ? QString("%1 <span style='color:%2;'>●</span>").arg(name, ui::colors::POSITIVE()) : name);
    b.title->setToolTip(s.live ? QStringLiteral("Trading now") : QString());
    b.window->setText(exthours::ext_side_window(side));
    b.window->setToolTip(
        QString("%1 session, Eastern time%2.")
            .arg(exthours::ext_side_name(side),
                 side == exthours::ExtSide::Post ? QStringLiteral(" (13:00–17:00 on an early close)") : QString()));

    const QLocale en = QLocale::c();
    if (std::isfinite(s.pct)) {
        const char* tone = s.pct > 0   ? ui::colors::POSITIVE()
                           : s.pct < 0 ? ui::colors::NEGATIVE()
                                       : ui::colors::TEXT_SECONDARY();
        b.price->setText(QString("%1 <span style='color:%2;'>%3%4%</span>")
                             .arg(fmt_price(s.last), tone, s.pct > 0 ? "+" : "", QString::number(s.pct, 'f', 2)));
        const QString against = side == exthours::ExtSide::Pre ? QStringLiteral("Against the previous close:")
                                                               : QStringLiteral("Against that day's close:");
        b.price->setToolTip(
            s.ref_date.isValid()
                ? QString("%1 %2 on %3.").arg(against, fmt_price(s.ref_close), en.toString(s.ref_date, "ddd d MMM"))
                : QString("%1 %2.").arg(against, fmt_price(s.ref_close)));
    } else {
        b.price->setText(fmt_price(s.last));
        b.price->setToolTip(QStringLiteral("No close to measure this session against."));
    }

    // EVENT-STAMP: the session's last print — a real instant, read in ET.
    const QDateTime at = QDateTime::fromSecsSinceEpoch(s.last_ts, QTimeZone("America/New_York"));
    const QString when =
        s.last_ts > 0 ? en.toString(at.date(), "d MMM") + at.toString(" HH:mm") : en.toString(s.date, "ddd d MMM");
    b.last->setText(latest ? QString("<span style='color:%1;'>LATEST</span> %2").arg(ui::colors::AMBER(), when) : when);
    b.last->setToolTip(
        QString("The session's last print, Eastern time.%1%2")
            .arg(s.minutes > 0 ? QString(" It traded in %1 of the session's minutes.").arg(s.minutes) : QString(),
                 latest ? QStringLiteral("\nLATEST: the print the portfolio's EXT% shows.") : QString()));

    // Range and volume come from the bars; a session they do not cover (the
    // overnight one, or a newer print than the bars have) shows neither —
    // omitted, never a 0.
    const bool has_range = std::isfinite(s.low) && std::isfinite(s.high);
    const bool has_volume = std::isfinite(s.volume);
    b.bar_rows[0]->setVisible(has_range);
    b.bar_rows[1]->setVisible(has_volume);
    if (has_range)
        b.range->setText(QString("%1 – %2").arg(fmt_price(s.low), fmt_price(s.high)));
    // A partial reading is a floor, and is shown as one.
    const QString more = s.volume_partial && has_volume ? QStringLiteral("+") : QString();
    const double share = s.volume_pct_of_day();
    b.volume->setText(
        fmt_large(s.volume) + more +
        (std::isfinite(share) ? QString(" (%1%)").arg(QString::number(share, 'f', share < 10 ? 2 : 1)) : QString()));
    QString tip = QStringLiteral("In brackets: this session's volume as a share of an average full trading day\n"
                                 "(the 20 sessions before it). Extended hours are thin: a move on a fraction of\n"
                                 "a percent of a day's volume is a handful of orders. After-hours volume includes\n"
                                 "closing-auction and late-reported trades that print after 16:00.");
    if (s.volume_partial)
        tip += QStringLiteral("\n\nAt least this much: read while the session was still trading,\n"
                              "and its total was gone from the source by the next look.");
    b.volume->setToolTip(tip);
}

void EquityOverviewTab::render_extended_sessions() {
    if (!ext_note_)
        return;
    const auto& svc = services::ExtendedHoursService::instance();
    const auto live = svc.sessions(current_symbol_);
    const auto shown = services::equity::with_live_readings(ext_sessions_, live, QDateTime::currentSecsSinceEpoch());
    const auto latest = svc.quote(current_symbol_);
    const bool any = shown.after_hours.valid || shown.pre_market.valid || shown.overnight.valid;
    if (ext_loading_) {
        if (ext_answered_ || any)
            ext_loading_->hide_loading();
        else
            ext_loading_->show_loading(QStringLiteral("LOADING…"));
    }
    ext_note_->setVisible(!any);
    if (!any) {
        ext_note_->setText(
            !ext_answered_ ? QString() // the overlay's bars say it
            : shown.unsupported
                ? QStringLiteral("No US pre-market, after-hours or overnight session for this instrument.")
                : QStringLiteral("No pre-market, after-hours or overnight trades in the last five sessions."));
    }
    // Most recent first.
    struct Item {
        const services::equity::ExtSession* s;
        exthours::ExtSide side;
    };
    std::array<Item, 3> items{{{&shown.pre_market, exthours::ExtSide::Pre},
                               {&shown.after_hours, exthours::ExtSide::Post},
                               {&shown.overnight, exthours::ExtSide::Overnight}}};
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.s->valid != b.s->valid)
            return a.s->valid;
        return a.s->last_ts > b.s->last_ts;
    });
    for (int i = 0; i < 3; ++i) {
        const auto& it = items[static_cast<size_t>(i)];
        // LATEST marks the session whose print the portfolio's EXT% shows —
        // the same reading, so the same price.
        const bool is_latest = latest && latest->side == it.side && it.s->valid && it.s->last == latest->price;
        render_ext_block(ext_blocks_[i], *it.s, it.side, is_latest);
    }
    if (ext_on_note_)
        ext_on_note_->setVisible(any && !shown.overnight.valid && !shown.unsupported &&
                                 exthours::has_us_extended_session(current_symbol_));
}

QWidget* EquityOverviewTab::build_valuation_panel() {
    auto* p = make_panel("VALUATION");
    mktcap_val_ = add_row(p, "MARKET CAP", CYAN, "market-cap");
    pe_val_ = add_row(p, "P/E RATIO", YELLOW, "pe-ratio");
    fwd_pe_val_ = add_row(p, "FWD P/E", YELLOW, "pe-ratio");
    peg_val_ = add_row(p, "PEG RATIO", YELLOW, "peg-ratio");
    pb_val_ = add_row(p, "P/B RATIO", CYAN, "pb-ratio");
    div_val_ = add_row(p, "DIV YIELD", ui::colors::POSITIVE, "dividend-yield");
    beta_val_ = add_row(p, "BETA", ui::colors::TEXT_PRIMARY, "beta");
    static_cast<QVBoxLayout*>(p->layout())->setSpacing(2);
    p->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    return p;
}

QWidget* EquityOverviewTab::build_share_stats_panel() {
    auto* p = make_panel("SHARE STATS");
    shares_out_val_ = add_row(p, "SHARES OUT", CYAN, "market-cap");
    float_val_ = add_row(p, "FLOAT", CYAN, "float");
    insiders_val_ = add_row(p, "INSIDERS", YELLOW);
    institutions_val_ = add_row(p, "INSTITUTIONS", YELLOW);
    short_pct_val_ = add_row(p, "SHORT %", ui::colors::NEGATIVE, "short-interest");
    // Compact: tighter rows, no stretch — the height goes to Extended Hours.
    static_cast<QVBoxLayout*>(p->layout())->setSpacing(2);
    p->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    return p;
}

// ── Chart Panel ───────────────────────────────────────────────────────────────

QWidget* EquityOverviewTab::build_chart_panel() {
    auto* p = new QFrame;
    p->setStyleSheet(QString("QFrame{background:%1;border:1px solid %2;border-radius:2px;}")
                         .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));

    auto* vl = new QVBoxLayout(p);
    vl->setContentsMargins(8, 6, 8, 6);
    vl->setSpacing(4);

    // Period buttons row
    auto* btn_row = new QHBoxLayout;
    btn_row->setSpacing(4);
    btn_row->setContentsMargins(0, 0, 0, 0);

    auto* period_lbl = new QLabel("PERIOD");
    period_lbl->setStyleSheet(QString("color:%1;font-size:12px;font-weight:600;background:transparent;border:0;")
                                  .arg(ui::colors::TEXT_SECONDARY()));
    btn_row->addWidget(period_lbl);

    auto btn_style_inactive =
        QString("QPushButton{ background:%4; border:1px solid %5; color:%1;"
                "border-radius:2px;padding:3px 10px;font-size:12px;font-weight:700;font-family:'Consolas',monospace;}"
                "QPushButton:hover{ background:%2; border-color:%3; }")
            .arg(ui::colors::TEXT_ACTION()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
            .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION());

    auto btn_style_active =
        QString("QPushButton{background:%1;color:%2;border:1px solid %2;"
                "border-radius:2px;padding:3px 10px;font-size:12px;font-weight:700;font-family:'Consolas',monospace;}")
            .arg(ui::colors::ACCENT_BG(), ui::colors::AMBER());

    auto make_btn = [&](const QString& label, QPushButton*& out, const QString& period) {
        out = new QPushButton(label);
        out->setCursor(Qt::PointingHandCursor);
        out->setStyleSheet(period == current_period_ ? btn_style_active : btn_style_inactive);
        connect(out, &QPushButton::clicked, this, [this, out, period]() { switch_period(out, period); });
        btn_row->addWidget(out);
    };

    make_btn("1M", btn_1m_, "1mo");
    make_btn("3M", btn_3m_, "3mo");
    make_btn("6M", btn_6m_, "6mo");
    make_btn("1Y", btn_1y_, "1y");
    make_btn("5Y", btn_5y_, "5y");

    // Custom date-range button. Opens a tiny popover with two QDateEdits;
    // confirming routes through switch_period with a "range:start:end"
    // encoded period string. The daemon's get_historical_period decodes
    // it back to yfinance .history(start=, end=) — same code path as the
    // fixed periods so QueryStore caching, late-arrival filtering, and
    // overlay rendering all just work.
    // Label is plain ASCII, deliberately. This was a ✎ (U+270E), which the
    // user saw render as a corrupt glyph. The row is styled
    // font-family:'Consolas',monospace and Consolas does not exist on Linux,
    // so the label's appearance depends on whatever the fontconfig fallback
    // resolves to and whether THAT face covers Dingbats — which varies by
    // machine and by the user's configured theme font. (On this build box
    // the fallback is DejaVu Sans Mono, which does cover it, so the exact
    // mechanism behind the report is unconfirmed.) ASCII sidesteps the whole
    // question: "CUSTOM" renders in every face, and it names the control
    // instead of asking the user to interpret a pictogram.
    //
    // No explicit width. QStyleSheetStyle::sizeFromContents already folds
    // padding and border into the size hint, and QHBoxLayout sizes each child
    // from its own hint — so the longer label widens this button on its own.
    // An explicit setMinimumWidth would be actively worse: qSmartMinSize
    // OVERRIDES the hint downward rather than taking a maximum, so a
    // mismeasured minimum (e.g. taken before the stylesheet font is resolved)
    // would clip the text it was meant to protect.
    btn_custom_ = new QPushButton(QStringLiteral("CUSTOM"));
    btn_custom_->setCursor(Qt::PointingHandCursor);
    btn_custom_->setStyleSheet(btn_style_inactive);
    sync_custom_tooltip();
    connect(btn_custom_, &QPushButton::clicked, this, [this]() { open_custom_range_picker(); });
    btn_row->addWidget(btn_custom_);

    // Canvas first — the chart toggles need candle_canvas_ to wire callbacks.
    candle_canvas_ = new ResearchCandleCanvas;

    // ── Chart overlay toggles ───────────────────────────────────────────────
    // LOG / VOL / SMA20/50/200 / EARN. Checkable QPushButtons; clicking
    // toggles the corresponding canvas option. Persist across symbol changes
    // (they live on the canvas, which we don't rebuild).
    btn_row->addSpacing(12);

    auto make_toggle = [&](const QString& label, const QString& tooltip, const QString& accent,
                           std::function<void(bool)> on_toggle, bool initial = false) -> QPushButton* {
        auto* b = new QPushButton(label);
        b->setCheckable(true);
        b->setChecked(initial);
        b->setCursor(Qt::PointingHandCursor);
        b->setToolTip(tooltip);
        const QString ss = QString("QPushButton{ background:%6; border:1px solid %7; color:%1;"
                                   "border-radius:2px;padding:3px 8px;font-size:11px;font-weight:700;"
                                   "font-family:'Consolas',monospace;}"
                                   "QPushButton:hover{ background:%4; border-color:%5; }"
                                   "QPushButton:checked{background:%2;color:%3;border-color:%2;}")
                               .arg(ui::colors::TEXT_ACTION(), accent, ui::colors::BG_BASE()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
                               .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION());
        b->setStyleSheet(ss);
        QObject::connect(b, &QPushButton::toggled, this, on_toggle);
        btn_row->addWidget(b);
        return b;
    };

    btn_log_ =
        make_toggle("LOG", "Log-scale price axis (better for long periods)", ui::colors::AMBER(), [this](bool on) {
            if (candle_canvas_)
                candle_canvas_->set_log_scale(on);
            save_chart_view();
        });
    btn_vol_ = make_toggle("VOL", "Volume subchart under candles", ui::colors::AMBER(), [this](bool on) {
        if (candle_canvas_)
            candle_canvas_->set_show_volume(on);
        save_chart_view();
    });
    btn_row->addSpacing(8);
    btn_sma20_ = make_toggle("SMA20", "20-day simple moving average overlay", "#3b82f6", [this](bool on) {
        if (candle_canvas_)
            candle_canvas_->set_show_sma(20, on);
        save_chart_view();
    });
    btn_sma50_ = make_toggle("SMA50", "50-day simple moving average overlay", "#a855f7", [this](bool on) {
        if (candle_canvas_)
            candle_canvas_->set_show_sma(50, on);
        save_chart_view();
    });
    btn_sma200_ = make_toggle("SMA200", "200-day simple moving average overlay", "#eab308", [this](bool on) {
        if (candle_canvas_)
            candle_canvas_->set_show_sma(200, on);
        save_chart_view();
    });
    btn_row->addSpacing(8);
    btn_earn_ =
        make_toggle("EARN", "Earnings markers — vertical lines on report dates", ui::colors::AMBER(), [this](bool on) {
            show_earnings_ = on;
            refresh_earnings_subscription();
            save_chart_view();
        });

    btn_row->addSpacing(8);
    btn_comp_ = new QPushButton(QStringLiteral("COMP"));
    btn_comp_->setCursor(Qt::PointingHandCursor);
    btn_comp_->setToolTip(QStringLiteral("Comparison overlays"));
    btn_comp_->setStyleSheet(
        QString("QPushButton{ background:%4; border:1px solid %5; color:%1;"
                "border-radius:2px;padding:3px 8px;font-size:11px;font-weight:700;"
                "font-family:'Consolas',monospace;}"
                "QPushButton:hover{ background:%2; border-color:%3; }")
            .arg(ui::colors::TEXT_ACTION()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
            .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    // Click the COMP label → focus the inline input. Keeps the keyboard
    // shortcut (C) cheap: also just focus the input.
    connect(btn_comp_, &QPushButton::clicked, this, [this]() {
        if (comp_input_)
            comp_input_->setFocus();
    });
    btn_row->addWidget(btn_comp_);

    // Inline ticker input stays on the button row (Enter adds a comparison).
    // The chips themselves live on a separate always-visible row below the
    // button row — see comp_row below.
    comp_input_ = new QLineEdit;
    comp_input_->setMaxLength(12);
    comp_input_->setFixedWidth(80);
    comp_input_->setStyleSheet(QString("QLineEdit{background:%1;color:%2;border:1px solid %3;border-radius:2px;"
                                       "padding:2px 6px;font-size:11px;font-family:'Consolas',monospace;}"
                                       "QLineEdit:focus{border-color:%4;}"
                                       "QLineEdit:disabled{color:%5;background:transparent;}")
                                   .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(),
                                        ui::colors::CYAN(), ui::colors::TEXT_SECONDARY()));
    connect(comp_input_, &QLineEdit::returnPressed, this, [this]() {
        const QString sym = comp_input_->text().trimmed().toUpper();
        if (sym.isEmpty())
            return;
        comp_input_->clear();
        add_comparison(sym);
    });
    btn_row->addWidget(comp_input_);
    refresh_comp_input_state();

    btn_row->addStretch();
    vl->addLayout(btn_row);

    // Permanent primary-ticker stats strip — date · O H L C · Δ · Vol ·
    // 52w-hi · SMA50. Always visible; tracks the crosshair via hover_changed
    // (latest candle when not hovering). Wrapped in a QWidget container with
    // minimum height for the same reason the comp row is — a bare
    // QHBoxLayout could otherwise lose its vertical share to the canvas
    // (stretch=1) and render at 0 height.
    auto* primary_row_widget = new QWidget;
    primary_row_widget->setMinimumHeight(22);
    primary_row_widget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* primary_row = new QHBoxLayout(primary_row_widget);
    primary_row->setContentsMargins(2, 0, 2, 0);
    primary_row->setSpacing(12);
    // Important: do NOT bake `color:` into the QSS. We update colors on
    // hover via setPalette(QPalette::WindowText), and Qt's QSS `color:`
    // wins over palette — so a static QSS color would lock these labels
    // and the Δ/52w/SMA50 conditional coloring would never take effect.
    // Initial colors are set below via the same setPalette path.
    auto make_stat = [&](QLabel*& target, const QColor& initial) {
        target = new QLabel();
        target->setStyleSheet(QStringLiteral("QLabel{font-family:'Consolas',monospace;font-size:11px;"
                                             "background:transparent;border:0;}"));
        QPalette pal = target->palette();
        pal.setColor(QPalette::WindowText, initial);
        target->setPalette(pal);
        primary_row->addWidget(target);
    };
    make_stat(primary_date_lbl_, QColor(ui::colors::TEXT_PRIMARY()));
    make_stat(primary_ohlc_lbl_, QColor(ui::colors::TEXT_PRIMARY()));
    make_stat(primary_delta_lbl_, QColor(ui::colors::TEXT_SECONDARY()));
    make_stat(primary_vol_lbl_, QColor(ui::colors::TEXT_SECONDARY()));
    make_stat(primary_52w_lbl_, QColor(ui::colors::TEXT_SECONDARY()));
    make_stat(primary_sma50_lbl_, QColor(ui::colors::TEXT_SECONDARY()));
    primary_row->addStretch();
    vl->addWidget(primary_row_widget);

    // Always-visible comparison legend row: one chip per active comp
    // ([✕][color] TICKER: chg% $price). Sits between the primary stats row
    // and the canvas — primary stats are immediately above; chart is below.
    auto* comp_row_widget = new QWidget;
    comp_row_widget->setMinimumHeight(24);
    comp_row_widget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* comp_row = new QHBoxLayout(comp_row_widget);
    comp_row->setContentsMargins(0, 0, 0, 0);
    comp_row->setSpacing(4);
    comp_chips_ = comp_row;
    comp_row->addStretch();
    vl->addWidget(comp_row_widget);

    vl->addWidget(candle_canvas_, 1);

    // Under the chart: where this price sits in its own year, with the two
    // averages most capital watches marked for reference. Deliberately not a
    // buy/sell read — see PriceRangeStrip for the evidence on why "below the
    // average" is not the entry signal it is widely assumed to be.
    range_strip_ = new PriceRangeStrip;
    vl->addWidget(range_strip_);

    // Canvas → tab hover updates. Crosshair-moved → recompute both the
    // permanent primary stats strip AND the comp chip labels in lockstep.
    connect(candle_canvas_, &ResearchCandleCanvas::hover_changed, this, &EquityOverviewTab::update_primary_stats_row);
    connect(candle_canvas_, &ResearchCandleCanvas::hover_changed, this, &EquityOverviewTab::update_comp_chip_labels);
    update_primary_stats_row(-1); // initial state (will repopulate when candles load)

    return p;
}

// Keep the CUSTOM button's tooltip in step with current_period_.
//
// The button's label can't show the active window without resizing the row on
// every pick, so the dates live in the tooltip — which means every path that
// changes current_period_ has to refresh it. There are two: switch_period()
// (user picks) and load_chart_view() (per-ticker view restore). Missing the
// restore path left the tooltip advertising the PREVIOUS symbol's window:
// pick a range on AAPL, switch to MSFT, and hovering CUSTOM still showed
// AAPL's dates. Hence one helper, called from both.
void EquityOverviewTab::sync_custom_tooltip() {
    if (!btn_custom_)
        return;
    // "range:YYYY-MM-DD:YYYY-MM-DD" → "2026-05-13 → 2026-08-11". ISO dates
    // contain no colons, so the split is exactly three parts.
    if (current_period_.startsWith(QStringLiteral("range:"))) {
        const QStringList parts = current_period_.split(QLatin1Char(':'));
        if (parts.size() == 3) {
            btn_custom_->setToolTip(parts.at(1) + QStringLiteral(" → ") + parts.at(2));
            return;
        }
    }
    btn_custom_->setToolTip(QStringLiteral("Custom date range"));
}

void EquityOverviewTab::switch_period(QPushButton* btn, const QString& period) {
    // Same period as current and we already have candles? Nothing to do.
    // (The cached_candles_ check replaces the old historical_loaded_ flag;
    // QueryStore owns the load state now, but we still want to avoid
    // re-binding the subscription when the user re-clicks the active button.)
    // Capture the "nothing changed" test BEFORE assigning — comparing period
    // against an already-updated current_period_ is trivially true and would
    // make this early return unreachable.
    const bool unchanged = (period == current_period_) && !cached_candles_.isEmpty();
    current_period_ = period;
    // Refresh the tooltip even on the unchanged path: a re-click of the
    // already-active range must still be able to repair a stale tooltip.
    sync_custom_tooltip();
    if (unchanged)
        return;

    // Update button styles
    auto inactive =
        QString("QPushButton{ background:%4; border:1px solid %5; color:%1;"
                "border-radius:2px;padding:3px 10px;font-size:12px;font-weight:700;font-family:'Consolas',monospace;}"
                "QPushButton:hover{ background:%2; border-color:%3; }")
            .arg(ui::colors::TEXT_ACTION()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
            .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION());

    auto active =
        QString("QPushButton{background:%1;color:%2;border:1px solid %2;"
                "border-radius:2px;padding:3px 10px;font-size:12px;font-weight:700;font-family:'Consolas',monospace;}")
            .arg(ui::colors::ACCENT_BG(), ui::colors::AMBER());

    for (auto* b : {btn_1m_, btn_3m_, btn_6m_, btn_1y_, btn_5y_, btn_custom_})
        if (b)
            b->setStyleSheet(b == btn ? active : inactive);

    // Clear the canvas + show the overlay so the user gets immediate visual
    // feedback that the chart is updating. QueryStore takes care of the
    // gate logic — switching the subscription key replaces the previous
    // historical subscription so late deliveries for the old period (if any
    // are still in flight) go to the dropped subscription, not us.
    if (candle_canvas_) {
        candle_canvas_->clear();
        candle_canvas_->set_placeholder_state(ResearchCandleCanvas::PlaceholderState::Loading);
    }
    // Blank the always-visible primary stats strip in lockstep with the
    // canvas — otherwise the prior period's last candle keeps showing
    // until the new period's historical resolves. cached_info_ is
    // period-independent so we leave it alone.
    cached_candles_.clear();
    hist_as_of_ = QDateTime(); // only the candles were dropped
    update_primary_stats_row(-1);
    if (loading_overlay_)
        loading_overlay_->show_loading("LOADING CHART\xe2\x80\xa6");

    // Rebind the historical subscription to the new period. Quote+info
    // subscriptions keep their existing keys (they don't depend on period).
    if (!current_symbol_.isEmpty()) {
        auto& store = services::query::QueryStore::instance();
        // Drop the prior period's historical subscription before binding
        // the new one. A late resolve for the previous period would
        // otherwise overwrite the chart with old data once the new period's
        // fetch finishes.
        if (!current_historical_key_.isEmpty())
            store.unsubscribe(this, current_historical_key_);
        services::equity::EquityResearchService::instance().subscribe_historical(
            this, current_symbol_, period,
            [this](const services::query::QueryStore::State& s) { apply_historical_state(s); });
        current_historical_key_ = "equity:candles:" + current_symbol_ + ":" + period;
    }
    // Re-fetch comparison series at the new period so the overlays stay in
    // sync with the primary chart's window.
    refresh_comparisons();
    save_chart_view();
}

void EquityOverviewTab::save_chart_view() const {
    if (restoring_view_)
        return;
    if (current_symbol_.isEmpty())
        return;
    // Read overlay state from the button check marks rather than mirroring
    // it on the tab. Those bools live on the canvas (ResearchCandleCanvas)
    // and accessors aren't exposed — buttons are the single source of truth
    // for what the user has toggled.
    QJsonObject view;
    view.insert("period", current_period_);
    view.insert("log", btn_log_ ? btn_log_->isChecked() : false);
    view.insert("vol", btn_vol_ ? btn_vol_->isChecked() : false);
    view.insert("sma20", btn_sma20_ ? btn_sma20_->isChecked() : false);
    view.insert("sma50", btn_sma50_ ? btn_sma50_->isChecked() : false);
    view.insert("sma200", btn_sma200_ ? btn_sma200_->isChecked() : false);
    view.insert("earn", show_earnings_);
    const QString blob = QString::fromUtf8(QJsonDocument(view).toJson(QJsonDocument::Compact));
    finterm::SettingsRepository::instance().set("er.chart_view." + current_symbol_, blob);
}

void EquityOverviewTab::load_chart_view(const QString& symbol) {
    auto r = finterm::SettingsRepository::instance().get("er.chart_view." + symbol);
    if (!r.is_ok() || r.value().isEmpty()) {
        // No saved view for this symbol — keep the previous tab's settings.
        // (We don't reset toggles to off; users typically want their chart
        // preferences to persist across un-saved tickers too.)
        return;
    }
    const auto doc = QJsonDocument::fromJson(r.value().toUtf8());
    if (!doc.isObject())
        return;
    const auto v = doc.object();

    restoring_view_ = true;
    const QString period = v.value("period").toString("1y");
    current_period_ = period;

    auto apply = [](QPushButton* b, bool on) {
        if (b && b->isChecked() != on)
            b->setChecked(on);
    };
    apply(btn_log_, v.value("log").toBool(false));
    apply(btn_vol_, v.value("vol").toBool(false));
    apply(btn_sma20_, v.value("sma20").toBool(false));
    apply(btn_sma50_, v.value("sma50").toBool(false));
    apply(btn_sma200_, v.value("sma200").toBool(false));
    apply(btn_earn_, v.value("earn").toBool(false));

    // Reflect the saved period in the active-button highlight. The set of
    // fixed period buttons may not include the saved period (e.g. saved
    // value was a "range:…" custom). In that case the CUSTOM button takes the
    // active style and its tooltip carries the restored window.
    QPushButton* match = nullptr;
    if (period == "1mo")
        match = btn_1m_;
    else if (period == "3mo")
        match = btn_3m_;
    else if (period == "6mo")
        match = btn_6m_;
    else if (period == "1y")
        match = btn_1y_;
    else if (period == "5y")
        match = btn_5y_;
    else if (period.startsWith("range:"))
        match = btn_custom_;
    // The restore path also changes current_period_, so the tooltip has to
    // follow it here too — otherwise it keeps advertising the window from
    // whichever ticker was open before.
    sync_custom_tooltip();

    auto inactive_ss =
        QString("QPushButton{ background:%4; border:1px solid %5; color:%1;"
                "border-radius:2px;padding:3px 10px;font-size:12px;font-weight:700;font-family:'Consolas',monospace;}"
                "QPushButton:hover{ background:%2; border-color:%3; }")
            .arg(ui::colors::TEXT_ACTION()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
            .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION());
    auto active_ss =
        QString("QPushButton{background:%1;color:%2;border:1px solid %2;"
                "border-radius:2px;padding:3px 10px;font-size:12px;font-weight:700;font-family:'Consolas',monospace;}")
            .arg(ui::colors::ACCENT_BG(), ui::colors::AMBER());
    for (auto* b : {btn_1m_, btn_3m_, btn_6m_, btn_1y_, btn_5y_, btn_custom_})
        if (b)
            b->setStyleSheet(b == match ? active_ss : inactive_ss);

    restoring_view_ = false;
}

// Tight cap on series count — beyond 3 the chart starts to wash out and
// the legend column eats the right edge of the plot.
static constexpr int kMaxComparisons = 3;

// Fixed 6-step palette for comparison lines. We pick by index modulo so
// even after removes the remaining series keep deterministic colours
// matching the canvas legend.
static const QVector<QColor>& comp_palette() {
    static const QVector<QColor> kPalette = {
        QColor("#06b6d4"), QColor("#10b981"), QColor("#f59e0b"),
        QColor("#ef4444"), QColor("#a855f7"), QColor("#3b82f6"),
    };
    return kPalette;
}

void EquityOverviewTab::add_comparison(const QString& symbol) {
    const QString sym = symbol.trimmed().toUpper();
    if (sym.isEmpty())
        return;
    if (sym == current_symbol_)
        return; // pointless self-comp
    for (const auto& c : comp_state_)
        if (c.symbol == sym)
            return; // already added
    if (comp_state_.size() >= kMaxComparisons)
        return;

    const QColor color = comp_palette().at(comp_state_.size() % comp_palette().size());
    comp_state_.append({sym, color, {}});
    refresh_comparisons();
    rebuild_comp_strip();
    // Notify external surfaces (Peers checkbox column) so they can mirror.
    QStringList syms;
    syms.reserve(comp_state_.size());
    for (const auto& c : comp_state_)
        syms.append(c.symbol);
    emit comparisons_changed(syms);
}

void EquityOverviewTab::remove_comparison(const QString& symbol) {
    const QString sym = symbol.trimmed().toUpper();
    if (sym.isEmpty())
        return;
    bool removed = false;
    for (int j = 0; j < comp_state_.size(); ++j) {
        if (comp_state_[j].symbol == sym) {
            comp_state_.removeAt(j);
            removed = true;
            break;
        }
    }
    if (!removed)
        return;
    refresh_comparisons();
    rebuild_comp_strip();
    QStringList syms;
    syms.reserve(comp_state_.size());
    for (const auto& c : comp_state_)
        syms.append(c.symbol);
    emit comparisons_changed(syms);
}

void EquityOverviewTab::rebuild_comp_strip() {
    if (!comp_chips_)
        return;
    // Tear down existing chip widgets. Skip the trailing addStretch item so
    // it survives across rebuilds — without that, the strip would no longer
    // pin chips to the left after the first rebuild.
    while (comp_chips_->count() > 0) {
        QLayoutItem* it = comp_chips_->itemAt(0);
        if (!it)
            break;
        if (!it->widget())
            break; // trailing stretch — leave it
        comp_chips_->takeAt(0);
        it->widget()->deleteLater();
        delete it;
    }
    comp_chip_labels_.clear();

    // Each chip: [✕][color swatch] TICKER: chg% $price.
    //   - ✕ first: matches Bloomberg-style "click ✕ to dismiss" patterns
    //     and pairs the destructive action with the chip's leading edge.
    //   - The label is one QLabel whose text is dynamically rewritten by
    //     update_comp_chip_labels() — cheaper than swapping multiple
    //     widgets, and lets hover updates avoid touching the layout.
    for (int i = 0; i < comp_state_.size(); ++i) {
        const QString sym = comp_state_[i].symbol;
        const QString color_name = comp_state_[i].color.name();

        auto* chip = new QFrame;
        chip->setStyleSheet(QString("QFrame{background:%1;border:1px solid %2;border-radius:2px;}")
                                .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
        auto* hl = new QHBoxLayout(chip);
        hl->setContentsMargins(2, 1, 6, 1);
        hl->setSpacing(4);

        auto* rm = new QPushButton(QStringLiteral("✕"));
        rm->setToolTip(QStringLiteral("Remove from comparison")); // icon-only: the tooltip is its label
        rm->setCursor(Qt::PointingHandCursor);
        rm->setFixedSize(16, 16);
        rm->setStyleSheet(QString("QPushButton{ background:%3; border:1px solid %4; border-radius:3px; color:%1;"
                                  "padding:0;font-size:11px;font-weight:700;}"
                                  "QPushButton:hover{color:%2;}")
                              .arg(ui::colors::TEXT_ACTION(), ui::colors::NEGATIVE())
                              .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
        // Route through the public remove_comparison path so the chip ✕
        // shares the same removal + comparisons_changed emission as the
        // Peers-tab checkbox uncheck. deleteLater (via rebuild_comp_strip)
        // is safe because the connect's receiver context is `this` (the
        // tab) and deleteLater defers to the next event-loop tick.
        connect(rm, &QPushButton::clicked, this, [this, sym]() { remove_comparison(sym); });
        hl->addWidget(rm);

        auto* swatch = new QLabel;
        swatch->setFixedSize(8, 8);
        swatch->setStyleSheet(QString("background:%1;border-radius:1px;").arg(color_name));
        hl->addWidget(swatch);

        auto* lbl = new QLabel(sym);
        lbl->setStyleSheet(QString("color:%1;font-weight:700;font-size:11px;font-family:'Consolas',monospace;"
                                   "background:transparent;border:0;")
                               .arg(ui::colors::TEXT_PRIMARY()));
        hl->addWidget(lbl);
        comp_chip_labels_.insert(sym, lbl);

        // Insert before the trailing addStretch so chips stay left-packed.
        comp_chips_->insertWidget(comp_chips_->count() - 1, chip);
    }
    refresh_comp_input_state();
    update_comp_chip_labels(-1); // populate with full-window/static values
}

void EquityOverviewTab::update_comp_chip_labels(int hover_idx) {
    if (comp_chip_labels_.isEmpty())
        return;

    // Currency follows the primary ticker — comp prices are still in their
    // own currency on the chart, but for the chip label we accept the primary
    // symbol for the prefix glyph because the chip row already lives inside
    // the primary's context (one ER tab is one primary). Falls back to $ when
    // we haven't learned the currency yet.
    const QString cur_sym = current_currency_.isEmpty() ? QStringLiteral("$") : currency_symbol(current_currency_);

    auto fmt_price = [](double v) { return (v >= 1000.0 ? QString::number(v, 'f', 0) : QString::number(v, 'f', 2)); };

    for (const auto& cs : comp_state_) {
        QLabel* lbl = comp_chip_labels_.value(cs.symbol, nullptr);
        if (!lbl)
            continue;
        if (cs.candles.isEmpty()) {
            lbl->setText(cs.symbol + QStringLiteral(" loading…"));
            continue;
        }

        // Anchor close at the visible window's start. For hover_idx == -1
        // (no hover) the anchor is the comp's first candle; the "price" is
        // the comp's last close so the chip reads as "full-window return +
        // current price". For hover_idx >= 0 the anchor is comp's first
        // candle at-or-after the visible-window-start timestamp, and the
        // price is comp's close at-or-before the hovered candle.
        const auto& comp_candles = cs.candles;
        const int n = comp_candles.size();

        double anchor_c = comp_candles.first().close;
        double price_c = comp_candles.last().close;

        if (hover_idx >= 0 && hover_idx < cached_candles_.size() && !cached_candles_.isEmpty()) {
            // Resolve "visible window" via cached_candles_ — the tab's
            // working copy of the primary's data, kept consistent with the
            // canvas. Without the cached copy we'd have no anchor timestamp
            // to share with the comp.
            // Find a window-start anchor by scanning from the most recent
            // common-sense default: the primary's first candle (good enough
            // when the user is on a "full series" period; for shorter
            // periods we rely on the primary always being fetched at the
            // same period as comps so the first candle aligns).
            const qint64 anchor_ts = cached_candles_.first().timestamp;
            for (int k = 0; k < n; ++k) {
                if (comp_candles[k].timestamp >= anchor_ts) {
                    anchor_c = comp_candles[k].close;
                    break;
                }
            }
            const qint64 hover_ts = cached_candles_[hover_idx].timestamp;
            int j = -1;
            for (int k = 0; k < n; ++k) {
                if (comp_candles[k].timestamp > hover_ts)
                    break;
                j = k;
            }
            if (j >= 0)
                price_c = comp_candles[j].close;
        }

        const double pct = (anchor_c > 0.0) ? (price_c - anchor_c) / anchor_c * 100.0 : 0.0;
        const QString sign = pct >= 0 ? QStringLiteral("+") : QString();
        lbl->setText(
            QString("%1: %2%3%  %4%5").arg(cs.symbol, sign, QString::number(pct, 'f', 1), cur_sym, fmt_price(price_c)));
    }
}

void EquityOverviewTab::update_primary_stats_row(int hover_idx) {
    // Pre-construction guard — build_chart_panel hasn't created the labels
    // yet on the very first set_symbol() path during constructor wiring.
    if (!primary_date_lbl_)
        return;

    if (cached_candles_.isEmpty()) {
        primary_date_lbl_->clear();
        primary_ohlc_lbl_->clear();
        primary_delta_lbl_->clear();
        primary_vol_lbl_->clear();
        primary_52w_lbl_->clear();
        primary_52w_lbl_->setToolTip({});
        primary_sma50_lbl_->clear();
        return;
    }

    const int n = cached_candles_.size();
    const int idx = (hover_idx >= 0 && hover_idx < n) ? hover_idx : n - 1;
    const auto& c = cached_candles_[idx];

    auto fmt_p = [](double v) { return QString::number(v, 'f', 2); };
    auto fmt_v = [](double v) -> QString {
        if (v >= 1e9)
            return QString::number(v / 1e9, 'f', 2) + "B";
        if (v >= 1e6)
            return QString::number(v / 1e6, 'f', 1) + "M";
        if (v >= 1e3)
            return QString::number(v / 1e3, 'f', 1) + "K";
        return QString::number(v, 'f', 0);
    };
    // Lambda to flip a label's foreground via palette (cheaper than
    // setStyleSheet, which triggers a full QSS reparse for the widget).
    auto set_fg = [](QLabel* lbl, const QColor& col) {
        QPalette pal = lbl->palette();
        pal.setColor(QPalette::WindowText, col);
        lbl->setPalette(pal);
    };

    // c.date(), not a UTC decode: the crosshair read-out was a day early on
    // every exchange east of Greenwich, while the same file's OHLC tooltip
    // twenty lines up already used bar_date correctly.
    primary_date_lbl_->setText(c.date().toString("ddd dd MMM yyyy"));
    primary_ohlc_lbl_->setText(
        QString("O %1  H %2  L %3  C %4").arg(fmt_p(c.open), fmt_p(c.high), fmt_p(c.low), fmt_p(c.close)));

    // Δ vs previous close (or open if it's the first candle).
    const double prev_close = (idx > 0) ? cached_candles_[idx - 1].close : c.open;
    const double dchg = c.close - prev_close;
    const double dpct = (prev_close != 0.0) ? (dchg / prev_close * 100.0) : 0.0;
    primary_delta_lbl_->setText(QString("Δ %1%2 (%3%4%)")
                                    .arg(dchg >= 0 ? "+" : "")
                                    .arg(fmt_p(dchg))
                                    .arg(dpct >= 0 ? "+" : "")
                                    .arg(dpct, 0, 'f', 2));
    set_fg(primary_delta_lbl_, dchg >= 0 ? QColor(ui::colors::POSITIVE.get()) : QColor(ui::colors::NEGATIVE.get()));

    primary_vol_lbl_->setText(QStringLiteral("Vol ") + fmt_v(c.volume));

    // 52w-hi delta. Prefer the band derived from these very candles so the
    // comparison is basis-consistent; fall back to the vendor figure only
    // when the loaded window is too short to contain a year.
    const double derived_hi = week52_from_candles(cached_candles_).first;
    const double w52h = derived_hi > 0.0 ? derived_hi : cached_info_.week52_high;
    if (w52h > 0.0) {
        const double off_high = (c.close - w52h) / w52h * 100.0;
        primary_52w_lbl_->setText(QString("52w-hi %1%").arg(off_high, 0, 'f', 1));
        // Which basis this actually used depends on whether the loaded window
        // spans a year; say the one that was used rather than assuming.
        primary_52w_lbl_->setToolTip(derived_hi > 0.0 ? QStringLiteral("From the 52-week high, adjusted prices")
                                                      : QStringLiteral("From the vendor's raw 52-week high"));
        // Green when close to the high (within 5%), dim otherwise. Always
        // negative for normal data so we don't bother with a "+" prefix.
        set_fg(primary_52w_lbl_,
               off_high > -5.0 ? QColor(ui::colors::POSITIVE.get()) : QColor(ui::colors::TEXT_SECONDARY()));
    } else {
        primary_52w_lbl_->clear();
        primary_52w_lbl_->setToolTip({});
    }

    // SMA50 delta — needs at least 50 candles ending at idx.
    if (n >= 50) {
        double sum = 0.0;
        const int s = qMax(0, idx - 49);
        for (int k = s; k <= idx; ++k)
            sum += cached_candles_[k].close;
        const int win = idx - s + 1;
        if (win >= 50) {
            const double sma = sum / win;
            const double off_sma = (c.close - sma) / sma * 100.0;
            primary_sma50_lbl_->setText(QString("SMA50 %1%2%").arg(off_sma >= 0 ? "+" : "").arg(off_sma, 0, 'f', 1));
            set_fg(primary_sma50_lbl_,
                   off_sma >= 0 ? QColor(ui::colors::POSITIVE.get()) : QColor(ui::colors::NEGATIVE.get()));
        } else {
            primary_sma50_lbl_->clear();
        }
    } else {
        primary_sma50_lbl_->clear();
    }
}

void EquityOverviewTab::refresh_comp_input_state() {
    if (!comp_input_)
        return;
    const bool at_max = comp_state_.size() >= kMaxComparisons;
    comp_input_->setEnabled(!at_max);
    comp_input_->setPlaceholderText(at_max ? QStringLiteral("(max %1)").arg(kMaxComparisons)
                                           : QStringLiteral("ticker…"));
}

void EquityOverviewTab::refresh_comparisons() {
    if (!candle_canvas_)
        return;
    if (comp_state_.isEmpty()) {
        candle_canvas_->set_comparisons({});
        return;
    }

    // Push the current candle snapshots up to the canvas right away so the
    // user sees the existing overlays immediately on dialog close. Any
    // empty `candles` slots will be filled in by the callbacks below.
    auto push_to_canvas = [this]() {
        QVector<ResearchCandleCanvas::Comparison> out;
        out.reserve(comp_state_.size());
        for (const auto& cs : comp_state_) {
            out.append({cs.symbol, cs.color, cs.candles});
        }
        candle_canvas_->set_comparisons(out);
    };
    push_to_canvas();

    auto& svc = services::equity::EquityResearchService::instance();
    const QString period_at_fetch = current_period_;
    const QString primary_at_fetch = current_symbol_;
    for (int i = 0; i < comp_state_.size(); ++i) {
        const QString sym = comp_state_[i].symbol;
        svc.subscribe_historical(this, sym, period_at_fetch,
                                 [this, sym, period_at_fetch, primary_at_fetch,
                                  push_to_canvas](const services::query::QueryStore::State& s) {
                                     // Drop stale callbacks (primary or period changed mid-flight).
                                     if (primary_at_fetch != current_symbol_)
                                         return;
                                     if (period_at_fetch != current_period_)
                                         return;
                                     if (!candle_canvas_)
                                         return;
                                     if (!s.data.isValid() || s.data.isNull())
                                         return;
                                     const auto candles = s.data.value<QVector<services::equity::Candle>>();
                                     if (candles.isEmpty())
                                         return;
                                     // Update the running CompState entry — by symbol, since
                                     // index could have shifted if the user removed a chip
                                     // mid-flight. Re-push the whole list so the canvas keeps
                                     // all currently-loaded series visible.
                                     for (auto& cs : comp_state_) {
                                         if (cs.symbol == sym) {
                                             cs.candles = candles;
                                             break;
                                         }
                                     }
                                     push_to_canvas();
                                     // The chip-row label for this symbol still says "loading…"
                                     // until we recompute with the fresh candles.
                                     update_comp_chip_labels(-1);
                                 });
    }
}

// ── Keyboard shortcuts ───────────────────────────────────────────────────────
//
// Each method routes the keystroke through the same path a mouse click
// would take — clicking the button, toggling the canvas, opening the
// dialog. No new state, no side channels. The QPushButton::click() call
// fires the existing toggled/clicked signals so save_chart_view runs
// automatically.

void EquityOverviewTab::shortcut_set_period(int slot) {
    QPushButton* b = nullptr;
    switch (slot) {
        case 1:
            b = btn_1m_;
            break;
        case 2:
            b = btn_3m_;
            break;
        case 3:
            b = btn_6m_;
            break;
        case 4:
            b = btn_1y_;
            break;
        case 5:
            b = btn_5y_;
            break;
        default:
            return;
    }
    if (b)
        b->click();
}

void EquityOverviewTab::shortcut_toggle_log() {
    if (btn_log_)
        btn_log_->toggle();
}
void EquityOverviewTab::shortcut_toggle_volume() {
    if (btn_vol_)
        btn_vol_->toggle();
}
void EquityOverviewTab::shortcut_toggle_sma50() {
    if (btn_sma50_)
        btn_sma50_->toggle();
}
void EquityOverviewTab::shortcut_toggle_earnings() {
    if (btn_earn_)
        btn_earn_->toggle();
}
void EquityOverviewTab::shortcut_open_comparison() {
    if (comp_input_)
        comp_input_->setFocus();
}
void EquityOverviewTab::shortcut_open_range_picker() {
    if (btn_custom_)
        btn_custom_->click();
}

void EquityOverviewTab::open_custom_range_picker() {
    // Two QDateEdits in a small dialog — Bloomberg-style date input is over-
    // kill here, the user picks a window once and lives with it. Seeds with
    // the last 90 days so the dialog opens to a useful default.
    QDialog dlg(this);
    dlg.setWindowTitle("Custom date range");
    dlg.setModal(true);

    auto* fl = new QFormLayout(&dlg);
    fl->setContentsMargins(16, 16, 16, 16);
    fl->setSpacing(10);

    const QDate today = QDate::currentDate();
    auto* start_edit = new QDateEdit(today.addDays(-90), &dlg);
    auto* end_edit = new QDateEdit(today, &dlg);
    for (auto* de : {start_edit, end_edit}) {
        de->setCalendarPopup(true);
        de->setDisplayFormat("yyyy-MM-dd");
        // Hard cap at today — yfinance can't price the future.
        de->setMaximumDate(today);
        // Yahoo only retains ~30 years of daily data; deeper than 1990
        // wastes a daemon round-trip that always comes back empty.
        de->setMinimumDate(QDate(1990, 1, 1));
    }
    fl->addRow("Start", start_edit);
    fl->addRow("End", end_edit);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &dlg);
    fl->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted)
        return;

    QDate start = start_edit->date();
    QDate end = end_edit->date();
    // Swap if user picked backwards — keeps the daemon path safe and the
    // resulting candle vector non-empty.
    if (start > end)
        std::swap(start, end);
    if (start == end)
        return; // degenerate — yfinance returns 0 candles

    // Encode as "range:YYYY-MM-DD:YYYY-MM-DD". get_historical_period in
    // yfinance_data.py decodes this back to ticker.history(start=, end=).
    // QueryStore caches by key, so re-picking the same window in the same
    // session hits cache.
    const QString range = "range:" + start.toString(Qt::ISODate) + ":" + end.toString(Qt::ISODate);
    switch_period(btn_custom_, range);
}

// ── Column 4: Analyst + 52W + Profitability + Growth ─────────────────────────

QWidget* EquityOverviewTab::build_col4() {
    auto* w = new QWidget(this);
    auto* vl = new QVBoxLayout(w);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(6);
    vl->addWidget(build_analyst_panel());
    vl->addWidget(build_52w_panel());
    vl->addWidget(build_profitability_panel());
    vl->addWidget(build_growth_panel());
    return w;
}

QWidget* EquityOverviewTab::build_analyst_panel() {
    auto* p = make_panel("ANALYST TARGETS");
    // Say whose opinion this is and over what horizon, because the same word
    // appears on the Technicals gauge one tab over meaning something else
    // entirely. IONQ carried a SELL there (correctly: below all four moving
    // averages, -37% in three months) while showing STRONG BUY here
    // (correctly: 13 analysts, mean rating 1.38, a $67.68 mean target against
    // $39.28 spot). Neither is wrong and they must not be reconciled — one
    // describes the tape, the other is a twelve-month fundamental view, and a
    // falling price against unchanged targets widens the gap mechanically.
    // What was missing is that only the technical badge said so: the gauge
    // prints its own hit rates, this one asserted a verdict with no horizon
    // and no provenance at all, and the asymmetry read as a contradiction.
    p->setToolTip(QStringLiteral("Analyst consensus: 1–5 scale, 5 = Strong Buy"));
    target_high_val_ = add_row(p, "HIGH", ui::colors::POSITIVE);
    target_mean_val_ = add_row(p, "MEAN", YELLOW);
    target_low_val_ = add_row(p, "LOW", ui::colors::NEGATIVE);
    analyst_count_val_ = add_row(p, "ANALYSTS", CYAN);
    rec_consensus_val_ = add_row(p, "CONSENSUS", CYAN);

    rec_key_label_ = new QLabel("\xe2\x80\x94");
    rec_key_label_->setAlignment(Qt::AlignCenter);
    rec_key_label_->setStyleSheet(QString("background:%1;color:%2;border-radius:2px;padding:3px 8px;"
                                          "font-size:12px;font-weight:700;")
                                      .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_SECONDARY()));
    static_cast<QVBoxLayout*>(p->layout())->addWidget(rec_key_label_);

    // The horizon is DATA, not a footnote — Bloomberg's ANR carries the price
    // target time period as its own field beside the targets and the consensus,
    // and it is the single fact that stops this panel reading as a rebuttal of
    // the Technicals verdict. Shown permanently rather than on hover, because
    // the reader confused by the disagreement is exactly the reader who never
    // thinks to hover.
    horizon_note_ = new QLabel(QStringLiteral("12-month targets · sell-side consensus"));
    horizon_note_->setWordWrap(true);
    horizon_note_->setStyleSheet(
        QString("color:%1;font-size:10px;background:transparent;border:0;").arg(ui::colors::TEXT_SECONDARY()));
    static_cast<QVBoxLayout*>(p->layout())->addWidget(horizon_note_);

    targets_age_ = new QLabel;
    targets_age_->setWordWrap(true);
    targets_age_->hide();
    static_cast<QVBoxLayout*>(p->layout())->addWidget(targets_age_);

    targets_note_ = new QLabel;
    targets_note_->setWordWrap(true);
    targets_note_->setStyleSheet(
        QString("color:%1;font-size:10px;background:transparent;border:0;").arg(ui::colors::TEXT_SECONDARY()));
    targets_note_->hide();
    static_cast<QVBoxLayout*>(p->layout())->addWidget(targets_note_);

    static_cast<QVBoxLayout*>(p->layout())->addStretch();
    return p;
}

QWidget* EquityOverviewTab::build_52w_panel() {
    auto* p = make_panel("52 WEEK RANGE");
    p->setToolTip(QStringLiteral("Raw (unadjusted) prices"));
    w52h_val_ = add_row(p, "HIGH", ui::colors::POSITIVE);
    w52l_val_ = add_row(p, "LOW", ui::colors::NEGATIVE);
    avg_vol_val_ = add_row(p, "AVG VOL", CYAN);
    static_cast<QVBoxLayout*>(p->layout())->addStretch();
    return p;
}

QWidget* EquityOverviewTab::build_profitability_panel() {
    auto* p = make_panel("PROFITABILITY");
    gross_margin_val_ = add_row(p, "GROSS MARGIN", ui::colors::POSITIVE);
    op_margin_val_ = add_row(p, "OPER. MARGIN", ui::colors::POSITIVE);
    profit_margin_val_ = add_row(p, "PROFIT MARGIN", ui::colors::POSITIVE);
    roa_val_ = add_row(p, "ROA", CYAN);
    roe_val_ = add_row(p, "ROE", CYAN);
    static_cast<QVBoxLayout*>(p->layout())->addStretch();
    return p;
}

QWidget* EquityOverviewTab::build_growth_panel() {
    auto* p = make_panel("GROWTH RATES");
    rev_growth_val_ = add_row(p, "REVENUE", ui::colors::POSITIVE);
    earnings_growth_val_ = add_row(p, "EARNINGS", ui::colors::POSITIVE);
    static_cast<QVBoxLayout*>(p->layout())->addStretch();
    return p;
}

// ── Bottom Row ────────────────────────────────────────────────────────────────

QWidget* EquityOverviewTab::build_bottom_row() {
    auto* w = new QWidget(this);
    auto* hl = new QHBoxLayout(w);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(6);
    hl->addWidget(build_company_desc_panel(), 2);

    auto* right = new QWidget(this);
    auto* rvl = new QVBoxLayout(right);
    rvl->setContentsMargins(0, 0, 0, 0);
    rvl->setSpacing(6);
    rvl->addWidget(build_company_info_panel());
    rvl->addWidget(build_financial_health_panel());

    hl->addWidget(right, 1);
    return w;
}

QWidget* EquityOverviewTab::build_company_desc_panel() {
    auto* p = make_panel("COMPANY OVERVIEW");
    company_desc_ = new QLabel("\xe2\x80\x94");
    company_desc_->setWordWrap(true);
    company_desc_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    company_desc_->setStyleSheet(QString("color:%1;font-size:%2px;"
                                         "background:transparent;border:0;")
                                     .arg(ui::colors::TEXT_PRIMARY())
                                     .arg(FONT_DESC));
    company_desc_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    static_cast<QVBoxLayout*>(p->layout())->addWidget(company_desc_);
    return p;
}

QWidget* EquityOverviewTab::build_company_info_panel() {
    auto* p = make_panel("COMPANY INFO");
    company_emp_ = add_row(p, "EMPLOYEES", CYAN);
    company_web_ = add_row(p, "WEBSITE", BLUE);
    company_currency_ = add_row(p, "CURRENCY", CYAN);
    static_cast<QVBoxLayout*>(p->layout())->addStretch();
    return p;
}

QWidget* EquityOverviewTab::build_financial_health_panel() {
    auto* p = make_panel("FINANCIAL HEALTH");
    cash_val_ = add_row(p, "CASH", ui::colors::POSITIVE);
    debt_val_ = add_row(p, "DEBT", ui::colors::NEGATIVE);
    free_cf_val_ = add_row(p, "FREE CF", CYAN);
    static_cast<QVBoxLayout*>(p->layout())->addStretch();
    return p;
}

// ── Slots ─────────────────────────────────────────────────────────────────────

QDateTime EquityOverviewTab::data_as_of() const {
    // The OLDEST of the three: the panel is only as current as its stalest
    // component, and claiming otherwise is the lie this replaces.
    QDateTime oldest;
    for (const QDateTime& t : {quote_as_of_, info_as_of_, hist_as_of_}) {
        if (!t.isValid())
            continue;
        if (!oldest.isValid() || t < oldest)
            oldest = t;
    }
    return oldest;
}

void EquityOverviewTab::clear_info_panels() {
    // Every label apply_info_state writes describes the PREVIOUS symbol, and
    // info is the slowest of the three fetches — so without this, AAPL's
    // market cap, P/E, margins, share stats, analyst targets, business
    // description and cash/debt all sit under the SPY header until info
    // lands, and PERMANENTLY if that fetch errors (apply_info_state returns
    // early on an invalid payload). The loading overlay is parented to the
    // chart canvas, so it hides none of this.
    //
    // Listed exhaustively rather than "the ones that looked stalest": a
    // partial clear is worse than none, because the labels that DO reset stop
    // contradicting the ones that do not, and the panel then reads as a
    // coherent picture of the wrong company.
    for (QLabel* l : {mktcap_val_,
                      pe_val_,
                      fwd_pe_val_,
                      peg_val_,
                      pb_val_,
                      div_val_,
                      beta_val_,
                      shares_out_val_,
                      float_val_,
                      insiders_val_,
                      institutions_val_,
                      short_pct_val_,
                      w52h_val_,
                      w52l_val_,
                      avg_vol_val_,
                      target_high_val_,
                      target_mean_val_,
                      target_low_val_,
                      analyst_count_val_,
                      rec_consensus_val_,
                      gross_margin_val_,
                      op_margin_val_,
                      profit_margin_val_,
                      roa_val_,
                      roe_val_,
                      rev_growth_val_,
                      earnings_growth_val_,
                      cash_val_,
                      debt_val_,
                      free_cf_val_,
                      company_emp_,
                      company_web_,
                      company_currency_}) {
        if (l)
            l->setText(ui::formatting::placeholder());
    }
    if (company_desc_)
        company_desc_->clear();
    if (rec_key_label_)
        rec_key_label_->setText(ui::formatting::placeholder());
    if (targets_note_)
        targets_note_->hide();
}

void EquityOverviewTab::set_info_loading(bool on) {
    for (auto* o : info_overlays_) {
        if (on)
            o->show_loading(QStringLiteral("LOADING\u2026"));
        else
            o->hide_loading();
    }
}

void EquityOverviewTab::fetch_target_age() {
    const QString symbol = current_symbol_;
    services::equity::fetch_analyst_targets(symbol, this, [this, symbol](bool ok, QJsonObject r, QString) {
        if (!ok || symbol != current_symbol_)
            return; // the card keeps what it has; the next round asks again
        firm_targets_ = services::equity::parse_firm_targets(r);
        targets_ref_close_ = r.value(QLatin1String("ref_close")).isDouble()
                                 ? r.value(QLatin1String("ref_close")).toDouble()
                                 : std::numeric_limits<double>::quiet_NaN();
        render_target_age_detail();
    });
}

void EquityOverviewTab::render_target_age_detail() {
    // The per-firm table changes only when the targets do — built here, not
    // on every price tick.
    if (!targets_age_)
        return;
    using namespace services::equity;
    QString tip;
    if (!firm_targets_.isEmpty()) {
        tip = QStringLiteral("<table cellspacing='4'><tr><th align='left'>SET</th><th align='left'>FIRM</th>"
                             "<th align='right'>TARGET</th><th align='right'>WAS</th></tr>");
        for (const auto& t : std::as_const(firm_targets_))
            tip += QStringLiteral("<tr><td>%1</td><td>%2</td><td align='right'>%3</td><td align='right'>%4</td></tr>")
                       .arg(QLocale::c().toString(t.date, QStringLiteral("d MMM yy")), t.firm.toHtmlEscaped(),
                            fmt_price(t.target),
                            std::isfinite(t.prior) ? fmt_price(t.prior) : ui::formatting::placeholder());
        tip += QStringLiteral("</table>");
        const TargetFreshness f = target_freshness(firm_targets_, QDate::currentDate(), kNoPrice, kNoPrice);
        if (std::isfinite(f.fresh_mean))
            tip += QStringLiteral("<p>Targets from the last 30 days average %1 (%2 firms).</p>")
                       .arg(fmt_price(f.fresh_mean))
                       .arg(f.fresh_30d);
        tip += QStringLiteral("<p>Each firm's latest target, as Yahoo lists them, dated in New York. The consensus "
                              "above is the vendor's own and can count firms not listed here. The move is measured "
                              "from the last close before the newest target was published.</p>");
    }
    targets_age_->setToolTip(tip);
    targets_age_text_.clear(); // force the label to repaint from the new targets
    targets_age_amber_ = -1;
    render_target_age();
}

void EquityOverviewTab::render_target_age() {
    if (!targets_age_)
        return;
    using namespace services::equity;
    const double px = std::isfinite(cached_quote_.price) ? cached_quote_.price : cached_info_.current_price;
    const TargetFreshness f = target_freshness(firm_targets_, QDate::currentDate(), px, targets_ref_close_);
    const QString text = target_age_lines(f).join(QLatin1Char('\n'));
    // Called on every price tick: nothing is touched unless what is shown changes.
    const int amber = targets_overtaken(f) ? 1 : 0;
    if (amber != targets_age_amber_) {
        targets_age_amber_ = amber;
        // Amber when the price has left the targets behind: the upside above
        // is then mostly the fall, not a fresh opinion.
        targets_age_->setStyleSheet(QString("color:%1;font-size:10px;background:transparent;border:0;")
                                        .arg(amber ? ui::colors::AMBER() : ui::colors::TEXT_SECONDARY()));
    }
    if (text == targets_age_text_ && targets_age_->isVisible() == !text.isEmpty())
        return;
    targets_age_text_ = text;
    targets_age_->setText(text);
    targets_age_->setVisible(!text.isEmpty());
}

void EquityOverviewTab::refresh_target_rows() {
    render_target_age(); // the move since the newest target follows the live price
    const auto& info = cached_info_;
    // ── Analyst Targets ──────────────────────────────────────────────────────
    // Each target is shown with its distance from the CURRENT price, which is
    // the number the panel exists to convey — "mean $571" is only actionable
    // next to "+14% from here". Both sides are raw prices: targets are quoted
    // raw and the live quote is raw, so they compare like with like. (The
    // chart's series is split/dividend-adjusted and must NOT be used here.)
    const double ref_px = std::isfinite(cached_quote_.price) ? cached_quote_.price : info.current_price;
    const auto target_text = [&](double t) {
        if (!std::isfinite(t))
            return ui::formatting::placeholder();
        const QString px = fmt_price(t);
        if (!std::isfinite(ref_px) || ref_px <= 0.0)
            return px;
        const double up = (t / ref_px - 1.0) * 100.0;
        return QString("%1  %2%3%").arg(px, up >= 0 ? "+" : "").arg(up, 0, 'f', 1);
    };
    target_high_val_->setText(target_text(info.target_high));
    target_mean_val_->setText(target_text(info.target_mean));
    target_low_val_->setText(target_text(info.target_low));
    analyst_count_val_->setText(info.analyst_count > 0 ? QString::number(info.analyst_count) : "N/A");

    // The bucket word alone discards most of what the vendor sent: "STRONG BUY"
    // spans a raw mean anywhere from 1.0 to 1.49, and the score is what
    // separates a unanimous book from one that barely cleared the boundary.
    // ANR leads with this number for that reason. It was already fetched,
    // parsed and stored on EquityInfo — only the panel never read it.
    //
    // Re-oriented to Bloomberg's convention (5 = Strong Buy), because "1.4 out
    // of 5" reads as bearish to anyone who does not know the vendor inverts its
    // scale. Guarded to the documented 1..5 domain: a value outside it is not a
    // rating that can be re-oriented, and 6 - x would silently invent one.
    if (rec_consensus_val_) {
        const double m = info.recommendation_mean;
        const bool sane = std::isfinite(m) && m >= 1.0 && m <= 5.0;
        rec_consensus_val_->setText(sane ? QString("%1 / 5").arg(6.0 - m, 0, 'f', 1) : ui::formatting::placeholder());
    }
}

void EquityOverviewTab::apply_quote_state(const services::query::QueryStore::State& s) {
    if (s.fetched_at.isValid())
        quote_as_of_ = s.fetched_at;
    // Loading/error transitions: no panel update needed — the quote panel
    // already shows dashes from clear_quote_bar() / initial state. If a
    // future iteration wants a skeleton-pulse on loading, it slots in here.
    if (!s.data.isValid() || s.data.isNull())
        return;
    const auto q = s.data.value<services::equity::QuoteData>();
    if (!q.valid)
        return;
    cached_quote_ = q;
    // The analyst-target rows state each target's distance from the LIVE
    // price, so they have to be re-rendered whenever that price moves.
    // The quote refreshes every minute and the info (MarketDataService::
    // kInfoTtlSec) far less often: rendering these once at info time pinned
    // the percentages to a reference up to the info's age while the header
    // price beside them kept moving.
    if (cached_info_.valid)
        refresh_target_rows();
    open_val_->setText(fmt_price(q.open));
    high_val_->setText(fmt_price(q.high));
    low_val_->setText(fmt_price(q.low));
    prev_close_val_->setText(fmt_price(q.prev_close));
    vol_val_->setText(fmt_large(q.volume));
    render_current_price();
}

void EquityOverviewTab::render_current_price() {
    if (!current_val_)
        return;
    // The live topic's price when it has spoken; until then the tab's quote.
    const bool live = live_price_ > 0;
    const double price = live ? live_price_ : cached_quote_.valid ? cached_quote_.price : 0;
    const double pct = live ? live_change_pct_ : cached_quote_.valid ? cached_quote_.change_pct : NAN;
    if (!(price > 0))
        return;
    if (!std::isfinite(pct)) {
        current_val_->setText(fmt_price(price));
        return;
    }
    const char* tone = pct > 0   ? ui::colors::POSITIVE()
                       : pct < 0 ? ui::colors::NEGATIVE()
                                 : ui::colors::TEXT_SECONDARY();
    current_val_->setText(QString("%1 <span style='color:%2;'>%3%4%</span>")
                              .arg(fmt_price(price), tone, pct > 0 ? "+" : "", QString::number(pct, 'f', 2)));
}

void EquityOverviewTab::follow_live_quote() {
    auto& hub = datahub::DataHub::instance();
    const QString want =
        (isVisible() && !current_symbol_.isEmpty()) ? QStringLiteral("market:quote:") + current_symbol_ : QString();
    if (want == live_topic_)
        return;
    if (!live_topic_.isEmpty())
        hub.unsubscribe(this, live_topic_);
    live_topic_ = want;
    if (live_topic_.isEmpty())
        return;
    hub.subscribe(this, live_topic_, [this](const QVariant& v) {
        if (!v.canConvert<services::QuoteData>())
            return;
        const auto q = v.value<services::QuoteData>();
        if (q.symbol != current_symbol_ || !std::isfinite(q.price) || !(q.price > 0))
            return;
        live_price_ = q.price;
        live_change_pct_ = q.change_pct;
        render_current_price();
    });
}

void EquityOverviewTab::show_book(double bid, double ask) {
    // 0 is the read's "no quote" (closed market, thin listing): a dash, never $0.00.
    if (bid_val_)
        bid_val_->setText(bid > 0 ? fmt_price(bid) : ui::formatting::placeholder());
    if (ask_val_)
        ask_val_->setText(ask > 0 ? fmt_price(ask) : ui::formatting::placeholder());
}

void EquityOverviewTab::fetch_book() {
    if (book_in_flight_ || current_symbol_.isEmpty() || !isVisible())
        return;
    book_in_flight_ = true;
    const QString want = current_symbol_;
    QPointer<EquityOverviewTab> self = this;
    services::MarketDataService::instance().fetch_orderbook(
        want, [self, want](bool ok, const services::MarketDataService::OrderbookData& ob) {
            if (!self)
                return;
            self->book_in_flight_ = false;
            if (want != self->current_symbol_) {
                self->fetch_book(); // the symbol moved on while this was out
                return;
            }
            if (ok) // a failed read keeps what is shown; the next tick asks again
                self->show_book(ob.bid, ob.ask);
        });
}

void EquityOverviewTab::apply_info_state(const services::query::QueryStore::State& s) {
    if (s.fetched_at.isValid())
        info_as_of_ = s.fetched_at;
    const bool has_data = s.data.isValid() && !s.data.isNull();
    const auto info = has_data ? s.data.value<services::equity::StockInfo>() : services::equity::StockInfo{};
    if (!has_data || !info.valid) {
        // Nothing to show. A failure says so over the panels rather than
        // leaving "—", which reads as a company with no targets and no 52-week
        // range. Static (no animation): nothing is in flight. The screen's
        // 20s refresh re-kicks a failed key while this tab is visible, at
        // most once a minute — worth saying only when the vendor refused,
        // since a permanent error will fail the same way again.
        if (s.loading) {
            set_info_loading(true);
        } else if (!s.error.isEmpty()) {
            const QString msg = services::equity::is_transient_error(s.error)
                                    ? QStringLiteral("PROFILE DID NOT LOAD\nYahoo refused \u2014 will retry")
                                    : QStringLiteral("NO PROFILE DATA\n") + s.error.section(QStringLiteral(" ("), 0, 0);
            for (auto* o : info_overlays_)
                o->show_message(msg);
        } else {
            set_info_loading(false);
        }
        return;
    }
    set_info_loading(false);
    cached_info_ = info;
    current_currency_ = info.currency;
    // The 52w-hi cell on the always-visible primary stats strip depends on
    // cached_info_.week52_high. If info arrives after candles (common —
    // .info is the slowest yfinance call), the strip rendered earlier
    // would have blanked the 52w cell. Repaint now so the cell appears
    // without waiting for the user to mouse over the canvas.
    update_primary_stats_row(-1);

    // Re-render quote (now with correct currency symbol) and chart (likewise).
    if (cached_quote_.valid) {
        open_val_->setText(fmt_price(cached_quote_.open));
        high_val_->setText(fmt_price(cached_quote_.high));
        low_val_->setText(fmt_price(cached_quote_.low));
        prev_close_val_->setText(fmt_price(cached_quote_.prev_close));
        render_current_price();
    }
    if (!cached_candles_.isEmpty()) {
        candle_canvas_->set_candles(cached_candles_,
                                    currency_symbol(current_currency_.isEmpty() ? "USD" : current_currency_));
    }

    // Valuation
    mktcap_val_->setText(info.market_cap > 0 ? fmt_large(info.market_cap) : "N/A");
    pe_val_->setText(info.pe_ratio > 0 ? QString::number(info.pe_ratio, 'f', 2) : "N/A");
    fwd_pe_val_->setText(info.forward_pe > 0 ? QString::number(info.forward_pe, 'f', 2) : "N/A");
    peg_val_->setText(info.peg_ratio > 0 ? QString::number(info.peg_ratio, 'f', 2) : "N/A");
    pb_val_->setText(info.price_to_book > 0 ? QString::number(info.price_to_book, 'f', 2) : "N/A");
    div_val_->setText(info.dividend_yield > 0 ? fmt_pct(info.dividend_yield) : "N/A");
    beta_val_->setText(std::isfinite(info.beta) ? QString::number(info.beta, 'f', 2) : "N/A");

    // Share Stats
    shares_out_val_->setText(fmt_large(info.shares_outstanding));
    float_val_->setText(fmt_large(info.float_shares));
    insiders_val_->setText(fmt_pct(info.held_insiders_pct));
    institutions_val_->setText(fmt_pct(info.held_institutions_pct));
    short_pct_val_->setText(fmt_pct(info.short_pct_of_float));

    // 52 Week Range — RAW, deliberately, and on one basis always.
    //
    // This is a level someone trades against: "how far below its actual high
    // is it now", and the two figures it will be read next to — the header
    // price and the analyst targets — are both raw. Quoting an adjusted band
    // beside them compares different definitions of price. The chart's own
    // band stays adjusted (a dividend IS performance, which is the question
    // the chart answers); the two are labelled so the difference is visible
    // rather than silent.
    //
    // It previously used the adjusted candle band with a fallback to these
    // raw fields, so the same two labels meant different things depending on
    // whether the series had loaded. Measured over 69 cached symbols the
    // bases differ by >1% on the high for 7 of them, and JEPQ's low by 8.45%.
    w52h_val_->setText(fmt_price(info.week52_high));
    w52l_val_->setText(fmt_price(info.week52_low));
    avg_vol_val_->setText(fmt_large(info.avg_volume));

    refresh_target_rows();

    // Blank targets have three different causes and they are not
    // interchangeable: a fund has no analysts by construction, a stock with a
    // degraded payload has analysts we failed to fetch, and only the third
    // case is genuinely "nobody covers this". Saying which is the difference
    // between "no upside published" and "go look somewhere else".
    if (targets_note_) {
        const bool have_targets =
            std::isfinite(info.target_mean) || std::isfinite(info.target_high) || std::isfinite(info.target_low);
        const QString qt = info.quote_type.toUpper();
        const bool is_fund =
            qt == "ETF" || qt == "MUTUALFUND" || qt == "INDEX" || qt == "CRYPTOCURRENCY" || qt == "CURRENCY";
        // Plural nouns, not qt.toLower() + "s" — that produced "indexs",
        // "cryptocurrencys" and "currencys" for three of the five values.
        static const QHash<QString, QString> kFundNoun = {
            {"ETF", QStringLiteral("ETFs")},
            {"MUTUALFUND", QStringLiteral("mutual funds")},
            {"INDEX", QStringLiteral("indices")},
            {"CRYPTOCURRENCY", QStringLiteral("cryptocurrencies")},
            {"CURRENCY", QStringLiteral("currency pairs")},
        };
        if (have_targets) {
            targets_note_->hide();
        } else if (is_fund) {
            targets_note_->setText(QStringLiteral("Analysts do not publish price targets "
                                                  "for %1.")
                                       .arg(kFundNoun.value(qt, qt.toLower())));
            targets_note_->show();
        } else if (!std::isfinite(info.profit_margins) && info.recommendation_key.isEmpty()) {
            // Discriminate on a field only Yahoo's financialData module
            // supplies. current_price cannot do it any more: it now falls back
            // to regularMarketPrice, which comes from the QUOTE module and is
            // present for any live symbol — so keying on it would report the
            // degraded BRK.B-class payload as "no analyst coverage", asserting
            // a fact about coverage the data never supported.
            //
            // Margins and the recommendation key ride in the same module as
            // the targets. A genuinely uncovered small-cap still reports
            // margins, so "margins present, targets absent" really is no
            // coverage; "both absent" is a module that did not arrive.
            targets_note_->setText(QStringLiteral("Estimates unavailable — the vendor "
                                                  "returned an incomplete profile. Refresh to retry."));
            targets_note_->show();
        } else {
            targets_note_->setText(QStringLiteral("No analyst coverage reported."));
            targets_note_->show();
        }
    }

    QString rec = info.recommendation_key.toUpper().replace("_", " ");
    const char* rec_color = ui::colors::TEXT_SECONDARY;
    if (rec == "STRONG BUY" || rec == "BUY")
        rec_color = ui::colors::POSITIVE;
    else if (rec == "STRONG SELL" || rec == "SELL")
        rec_color = ui::colors::NEGATIVE;
    else if (rec == "HOLD")
        rec_color = ui::colors::AMBER;
    rec_key_label_->setText(rec.isEmpty() ? "\xe2\x80\x94" : rec);
    rec_key_label_->setStyleSheet(QString("background:%1;color:%2;border-radius:2px;padding:3px 8px;"
                                          "font-size:12px;font-weight:700;")
                                      .arg(ui::colors::BG_RAISED(), rec_color));

    // Profitability
    gross_margin_val_->setText(fmt_pct(info.gross_margins));
    op_margin_val_->setText(fmt_pct(info.operating_margins));
    profit_margin_val_->setText(fmt_pct(info.profit_margins));
    roa_val_->setText(fmt_pct(info.roa));
    roe_val_->setText(fmt_pct(info.roe));

    // Growth
    rev_growth_val_->setText(fmt_pct(info.revenue_growth));
    earnings_growth_val_->setText(fmt_pct(info.earnings_growth));

    // Company Info
    company_desc_->setText(info.description);
    company_emp_->setText(info.employees > 0 ? fmt_large(static_cast<double>(info.employees)) : "N/A");
    company_web_->setText(info.website.left(40));
    company_currency_->setText(info.currency.isEmpty() ? "N/A" : info.currency);

    // Financial Health
    cash_val_->setText(fmt_large(info.total_cash));
    debt_val_->setText(fmt_large(info.total_debt));
    free_cf_val_->setText(fmt_large(info.free_cashflow));
}

void EquityOverviewTab::apply_historical_state(const services::query::QueryStore::State& s) {
    if (s.fetched_at.isValid())
        hist_as_of_ = s.fetched_at;
    // The historical subscription owns the overlay. Other categories
    // (quote/info) populate their panels asynchronously and don't gate the
    // chart-loading affordance.
    if (!s.error.isEmpty()) {
        // Fetch failed — show the Error placeholder and hide the overlay so
        // the message is readable. Cached candles, if any, are kept on
        // screen until the next successful fetch overwrites them.
        if (candle_canvas_) {
            candle_canvas_->set_error_detail(s.error);
            candle_canvas_->set_placeholder_state(ResearchCandleCanvas::PlaceholderState::Error);
        }
        if (loading_overlay_)
            loading_overlay_->hide_loading();
        return;
    }
    if (!s.data.isValid() || s.data.isNull()) {
        // Still loading — keep the overlay up.
        if (s.loading && loading_overlay_ && !loading_overlay_->isVisible())
            loading_overlay_->show_loading("LOADING CHART\xe2\x80\xa6");
        return;
    }
    const auto candles = s.data.value<QVector<services::equity::Candle>>();
    cached_candles_ = candles;
    // Empty success = valid symbol, no candles for this period (delisted /
    // pre-IPO / illiquid). Show the NoData placeholder; the Error
    // placeholder is reserved for actual fetch failures (s.error path
    // above).
    if (candle_canvas_ && candles.isEmpty())
        candle_canvas_->set_placeholder_state(ResearchCandleCanvas::PlaceholderState::NoData);
    rebuild_chart(candles);
    // Repopulate the permanent primary-stats strip — until now it was
    // empty/stale because cached_candles_ was empty.
    update_primary_stats_row(-1);
    if (loading_overlay_ && !s.loading)
        loading_overlay_->hide_loading();
}

void EquityOverviewTab::apply_earnings_state(const services::query::QueryStore::State& s) {
    if (!candle_canvas_)
        return;
    if (!s.error.isEmpty() || !s.data.isValid() || s.data.isNull()) {
        candle_canvas_->set_earnings_events({});
        return;
    }
    const auto events = s.data.value<QVector<services::equity::EarningsEvent>>();
    candle_canvas_->set_earnings_events(events);
}

void EquityOverviewTab::refresh_earnings_subscription() {
    auto& store = services::query::QueryStore::instance();
    // Drop any prior earnings subscription unconditionally — either the
    // toggle is off (clear markers) or the symbol has changed (rebind below).
    if (!current_earnings_key_.isEmpty())
        store.unsubscribe(this, current_earnings_key_);
    current_earnings_key_.clear();
    if (candle_canvas_)
        candle_canvas_->set_earnings_events({}); // clear any prior

    if (!show_earnings_ || current_symbol_.isEmpty())
        return;
    services::equity::EquityResearchService::instance().subscribe_earnings(
        this, current_symbol_, [this](const services::query::QueryStore::State& st) { apply_earnings_state(st); });
    current_earnings_key_ = "equity:earnings:" + current_symbol_;
}

void EquityOverviewTab::rebuild_chart(const QVector<services::equity::Candle>& candles) {
    const QString cs = currency_symbol(current_currency_.isEmpty() ? "USD" : current_currency_);
    candle_canvas_->set_candles(candles, cs);
    // Same series, so the range strip and the chart can never disagree about
    // what the 52-week high was.
    if (range_strip_)
        range_strip_->set_candles(candles, cs);
}

// ── Formatters ────────────────────────────────────────────────────────────────

QString EquityOverviewTab::fmt_large(double v) {
    if (!std::isfinite(v))
        return ui::formatting::placeholder(); // absent ≠ 0 (FLOAT, AVG VOL)
    bool neg = v < 0;
    double av = qAbs(v);
    QString s;
    if (av >= 1e12)
        s = QString("%1T").arg(av / 1e12, 0, 'f', 2);
    else if (av >= 1e9)
        s = QString("%1B").arg(av / 1e9, 0, 'f', 2);
    else if (av >= 1e6)
        s = QString("%1M").arg(av / 1e6, 0, 'f', 2);
    else if (av >= 1e3)
        s = QString("%1K").arg(av / 1e3, 0, 'f', 1);
    else
        s = QString::number(static_cast<qint64>(av));
    return neg ? "-" + s : s;
}

QString EquityOverviewTab::fmt_pct(double v) {
    // Absent is not zero. yfinance's info is routinely partial, and printing
    // "0.00%" for a margin the vendor never sent stated a fact about the
    // company. A real 0.0 still renders as 0.00% — see NumberFormat.h.
    if (!std::isfinite(v))
        return ui::formatting::placeholder();
    return QString("%1%").arg(v * 100.0, 0, 'f', 2);
}

QString EquityOverviewTab::currency_symbol(const QString& currency_code) {
    static const QHash<QString, QString> map = {
        {"USD", "$"},
        {"EUR", "\xe2\x82\xac"},
        {"GBP", "\xc2\xa3"},
        {"JPY", "\xc2\xa5"},
        {"CNY", "\xc2\xa5"},
        {"INR", "\xe2\x82\xb9"},
        {"KRW", "\xe2\x82\xa9"},
        {"RUB", "\xe2\x82\xbd"},
        {"BRL", "R$"},
        {"TRY", "\xe2\x82\xba"},
        {"CHF", "CHF "},
        {"CAD", "C$"},
        {"AUD", "A$"},
        {"NZD", "NZ$"},
        {"HKD", "HK$"},
        {"SGD", "S$"},
        {"TWD", "NT$"},
        {"MXN", "MX$"},
        {"ZAR", "R"},
        {"SEK", "kr"},
        {"NOK", "kr"},
        {"DKK", "kr"},
        {"PLN", "z\xc5\x82"},
        {"THB", "\xe0\xb8\xbf"},
        {"IDR", "Rp"},
        {"MYR", "RM"},
        {"PHP", "\xe2\x82\xb1"},
        {"CZK", "K\xc4\x8d"},
        {"HUF", "Ft"},
        {"ILS", "\xe2\x82\xaa"},
        {"CLP", "CL$"},
        {"COP", "COL$"},
        {"PEN", "S/."},
        {"ARS", "AR$"},
        {"EGP", "E\xc2\xa3"},
        {"NGN", "\xe2\x82\xa6"},
        {"PKR", "Rs"},
        {"BDT", "\xe0\xa7\xb3"},
        {"VND", "\xe2\x82\xab"},
        {"SAR", "SR"},
        {"QAR", "QR"},
        {"AED", "AED "},
        {"KWD", "KD"},
    };
    const auto it = map.find(currency_code.toUpper());
    return (it != map.end()) ? it.value() : (currency_code + " ");
}

QString EquityOverviewTab::fmt_price(double v) const {
    // Gate on absence, not on zero — NumberFormat.h's rule. (A price of
    // exactly 0.00 is odd but it is a fact; a missing one is not.)
    if (!std::isfinite(v))
        return ui::formatting::placeholder();
    const QString sym = current_currency_.isEmpty() ? "$" : currency_symbol(current_currency_);
    return QString("%1%2").arg(sym).arg(v, 0, 'f', 2);
}

} // namespace finterm::screens
