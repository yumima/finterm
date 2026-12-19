// src/screens/backtesting/BtReport.cpp
#include "screens/backtesting/BtReport.h"

#include "screens/backtesting/BtFormat.h"

#include <QBuffer>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QLocale>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPrinter>
#include <QRegularExpression>
#include <QTextDocument>
#include <QTimeZone>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace finterm::screens::bt {

using services::backtest::BtDrawdown;
using services::backtest::BtRun;
using services::backtest::BtTrade;
using services::backtest::BtWarning;

namespace {

constexpr int kPdfDpi = 110;     // the page is laid out in pixels at a screen-like resolution (as the ER report)
constexpr int kPdfWidth = 778;   // A4 less 15 mm margins at kPdfDpi
constexpr int kHtmlWidth = 1040;
constexpr int kTopDrawdowns = 5;

// Paper colours: the report is printed and read on white.
const QString kInk = QStringLiteral("#1a1a1a");
const QString kMuted = QStringLiteral("#666666");
const QString kRule = QStringLiteral("#d0d0d0");
const QString kPos = QStringLiteral("#1b7f3b");
const QString kNeg = QStringLiteral("#b3261e");
const QString kWarnBg = QStringLiteral("#fff4e0");
const QColor kStrategy(0x1f, 0x5f, 0xbf);
const QColor kBenchmark(0x88, 0x88, 0x88);
const QColor kDrawdown(0xb3, 0x26, 0x1e);

QString esc(const QString& s) {
    return s.toHtmlEscaped();
}

QString paper_tone(Tone t) {
    switch (t) {
        case Tone::Pos:
        case Tone::Ok:
            return kPos;
        case Tone::Neg:
        case Tone::Danger:
            return kNeg;
        case Tone::Warn:
            return QStringLiteral("#a15c00");
        default:
            return kInk;
    }
}

QString h2(const QString& text) {
    return QStringLiteral("<h2 style='font-size:15px; margin:18px 0 6px 0; border-bottom:1px solid %1; "
                          "padding-bottom:3px;'>%2</h2>")
        .arg(kRule, esc(text));
}

/// A table: header row and body rows, cells already escaped HTML; `right` columns are right-aligned.
QString table(const QStringList& head, const QVector<QStringList>& rows, const QList<int>& right) {
    QString h = QStringLiteral("<table width='100%' cellspacing='0' cellpadding='3' style='font-size:11px; "
                               "border-collapse:collapse;'>");
    if (std::any_of(head.cbegin(), head.cend(), [](const QString& x) { return !x.isEmpty(); })) { // no blank header row
        h += QStringLiteral("<tr>");
        for (int c = 0; c < head.size(); ++c)
            h += QStringLiteral("<th align='%1' style='color:%2; border-bottom:1px solid %3; font-weight:600;'>%4</th>")
                     .arg(right.contains(c) ? QStringLiteral("right") : QStringLiteral("left"), kMuted, kRule,
                          esc(head[c]));
        h += QStringLiteral("</tr>");
    }
    for (const QStringList& r : rows) {
        h += QStringLiteral("<tr>");
        for (int c = 0; c < r.size(); ++c)
            h += QStringLiteral("<td align='%1' style='border-bottom:1px solid #eeeeee;'>%2</td>")
                     .arg(right.contains(c) ? QStringLiteral("right") : QStringLiteral("left"), r[c]);
        h += QStringLiteral("</tr>");
    }
    return h + QStringLiteral("</table>");
}

QString signed_cell(double v, const QString& text) {
    if (!std::isfinite(v) || v == 0.0)
        return esc(text);
    return QStringLiteral("<span style='color:%1'>%2</span>").arg(v > 0 ? kPos : kNeg, esc(text));
}

/// A nice step for about `n` ticks over `span`.
double nice_step(double span, int n) {
    if (!(span > 0))
        return 1.0;
    const double raw = span / n;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double f = raw / mag;
    return (f < 1.5 ? 1.0 : f < 3.5 ? 2.0 : f < 7.5 ? 5.0 : 10.0) * mag;
}

QString axis_number(double v, bool percent) {
    if (percent)
        return QStringLiteral("%1%").arg(v * 100.0, 0, 'f', 0);
    return QLocale(QLocale::English).toString(v, 'f', std::fabs(v) >= 100 ? 0 : 2);
}

/// Equity (and the benchmark, dashed) over the drawdown: one image `w` x `h` logical px at `dpr`.
QImage equity_chart(const BtRun& r, int w, int h, qreal dpr) {
    QImage img(QSize(int(w * dpr), int(h * dpr)), QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(Qt::white);
    const int n = std::min(r.t.size(), r.equity.size());
    if (n < 2)
        return img;
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    QFont f = p.font();
    f.setPixelSize(10);
    p.setFont(f);
    const QFontMetrics fm(f);
    const int left = fm.horizontalAdvance(QStringLiteral("1,000,000")) + 10, right = 10, top = 8, bottom = 20;
    const int gap = 10;
    const int plot_h = h - top - bottom - gap;
    const QRectF eq_box(left, top, w - left - right, plot_h * 0.70);
    const QRectF dd_box(left, eq_box.bottom() + gap, eq_box.width(), plot_h * 0.30);
    const double t0 = r.t[0], t1 = r.t[n - 1];
    auto xs = [&](double t) { return eq_box.left() + (t1 > t0 ? (t - t0) / (t1 - t0) : 0.0) * eq_box.width(); };

    double lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < n; ++i) {
        for (double v : {r.equity[i], i < r.benchmark.size() ? r.benchmark[i] : NAN})
            if (std::isfinite(v)) {
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
    }
    if (!(hi > lo)) {
        hi = lo + 1.0;
        lo -= 1.0;
    }
    const double pad = (hi - lo) * 0.05;
    lo -= pad;
    hi += pad;
    auto ys = [&](double v) { return eq_box.bottom() - (v - lo) / (hi - lo) * eq_box.height(); };
    double dd_lo = 0.0;
    for (int i = 0; i < std::min<qsizetype>(n, r.drawdown.size()); ++i)
        if (std::isfinite(r.drawdown[i]))
            dd_lo = std::min(dd_lo, r.drawdown[i]);
    if (dd_lo >= 0.0)
        dd_lo = -0.01;
    auto yd = [&](double v) { return dd_box.top() + (v / dd_lo) * dd_box.height(); }; // 0 at the top, dd_lo at the bottom

    // grid + axes labels
    p.setPen(QPen(QColor(0xe6, 0xe6, 0xe6), 1));
    const double step = nice_step(hi - lo, 4);
    for (double v = std::ceil(lo / step) * step; v <= hi; v += step) {
        p.setPen(QPen(QColor(0xe6, 0xe6, 0xe6), 1));
        p.drawLine(QPointF(eq_box.left(), ys(v)), QPointF(eq_box.right(), ys(v)));
        p.setPen(QColor(kMuted));
        p.drawText(QRectF(0, ys(v) - 7, left - 6, 14), Qt::AlignRight | Qt::AlignVCenter, axis_number(v, false));
    }
    const double dstep = nice_step(-dd_lo, 2);
    for (double v = 0.0; v >= dd_lo; v -= dstep) {
        p.setPen(QPen(QColor(0xe6, 0xe6, 0xe6), 1));
        p.drawLine(QPointF(dd_box.left(), yd(v)), QPointF(dd_box.right(), yd(v)));
        p.setPen(QColor(kMuted));
        p.drawText(QRectF(0, yd(v) - 7, left - 6, 14), Qt::AlignRight | Qt::AlignVCenter, axis_number(v, true));
    }
    const QDate d0 = QDateTime::fromMSecsSinceEpoch(qint64(t0), QTimeZone::UTC).date();
    const QDate d1 = QDateTime::fromMSecsSinceEpoch(qint64(t1), QTimeZone::UTC).date();
    const int years = d1.year() - d0.year();
    const int ystep = years > 16 ? 5 : years > 8 ? 2 : 1;
    for (int y = d0.year() + 1; y <= d1.year(); ++y) {
        if (y % ystep)
            continue;
        const double x = xs(double(QDateTime(QDate(y, 1, 1), QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch()));
        p.setPen(QPen(QColor(0xee, 0xee, 0xee), 1));
        p.drawLine(QPointF(x, eq_box.top()), QPointF(x, dd_box.bottom()));
        p.setPen(QColor(kMuted));
        p.drawText(QRectF(x - 30, dd_box.bottom() + 3, 60, 14), Qt::AlignHCenter | Qt::AlignTop, QString::number(y));
    }
    if (years < 1) { // under a year: the first and last date
        p.setPen(QColor(kMuted));
        p.drawText(QRectF(eq_box.left(), dd_box.bottom() + 3, 120, 14), Qt::AlignLeft, d0.toString(Qt::ISODate));
        p.drawText(QRectF(eq_box.right() - 120, dd_box.bottom() + 3, 120, 14), Qt::AlignRight, d1.toString(Qt::ISODate));
    }

    auto line = [&](const QVector<double>& v, auto ymap) {
        QPainterPath path;
        bool pen_down = false;
        for (int i = 0; i < std::min<qsizetype>(n, v.size()); ++i) {
            if (!std::isfinite(v[i])) {
                pen_down = false;
                continue;
            }
            const QPointF pt(xs(r.t[i]), ymap(v[i]));
            if (pen_down)
                path.lineTo(pt);
            else
                path.moveTo(pt);
            pen_down = true;
        }
        return path;
    };
    if (!r.benchmark.isEmpty()) {
        QPen bp(kBenchmark, 1.2);
        bp.setStyle(Qt::DashLine);
        p.setPen(bp);
        p.drawPath(line(r.benchmark, ys));
    }
    p.setPen(QPen(kStrategy, 1.6));
    p.drawPath(line(r.equity, ys));
    if (!r.drawdown.isEmpty()) {
        QPainterPath area = line(r.drawdown, yd);
        area.lineTo(QPointF(xs(r.t[std::min<qsizetype>(n, r.drawdown.size()) - 1]), dd_box.top()));
        area.lineTo(QPointF(xs(r.t[0]), dd_box.top()));
        area.closeSubpath();
        QColor fill = kDrawdown;
        fill.setAlpha(60);
        p.fillPath(area, fill);
        p.setPen(QPen(kDrawdown, 1.0));
        p.drawPath(line(r.drawdown, yd));
    }
    p.setPen(QPen(QColor(kRule), 1));
    p.drawRect(eq_box);
    p.drawRect(dd_box);
    // legend
    p.setPen(QColor(kInk));
    int lx = int(eq_box.left()) + 8;
    const int ly = int(eq_box.top()) + 6;
    auto key = [&](const QColor& c, bool dashed, const QString& text) {
        QPen kp(c, 2);
        if (dashed)
            kp.setStyle(Qt::DashLine);
        p.setPen(kp);
        p.drawLine(QPointF(lx, ly + 6), QPointF(lx + 18, ly + 6));
        p.setPen(QColor(kInk));
        p.drawText(QPointF(lx + 22, ly + 10), text);
        lx += 22 + fm.horizontalAdvance(text) + 16;
    };
    key(kStrategy, false, QStringLiteral("Strategy"));
    if (!r.benchmark.isEmpty())
        key(kBenchmark, true, r.benchmark_symbol.isEmpty() ? QStringLiteral("Benchmark") : r.benchmark_symbol.toUpper());
    p.setPen(QColor(kMuted));
    p.drawText(QRectF(dd_box.left() + 6, dd_box.top() + 2, 200, 14), Qt::AlignLeft | Qt::AlignTop,
               QStringLiteral("Drawdown"));
    return img;
}

QString title_of(const BtRun& r) {
    const QString name = r.provenance.strategy_name.isEmpty() ? r.provenance.strategy_type : r.provenance.strategy_name;
    return name.isEmpty() ? QStringLiteral("Backtest") : name;
}

class ImageDocument : public QTextDocument {
  public:
    QHash<QString, QImage> images;

  protected:
    QVariant loadResource(int type, const QUrl& name) override {
        if (type == QTextDocument::ImageResource && name.scheme() == QLatin1String("report"))
            return images.value(name.path().mid(1));
        return QTextDocument::loadResource(type, name);
    }
};

} // namespace

QString bt_report_html(const BtRun& r, int width, qreal dpr, const BtReportImageSink& sink) {
    const QString ccy = r.currency;
    QString h = QStringLiteral("<html><body style='font-family:sans-serif; color:%1; font-size:12px;'>").arg(kInk);
    h += QStringLiteral("<div style='width:%1px;'>").arg(width);

    // ── what was tested ──
    h += QStringLiteral("<h1 style='font-size:20px; margin:0 0 4px 0;'>%1</h1>").arg(esc(title_of(r)));
    const QString period = QStringLiteral("%1 → %2").arg(date_text(r.provenance.first_bar), date_text(r.provenance.last_bar));
    QString engine = r.engine_implementation.isEmpty() ? r.engine : r.engine_implementation;
    if (!r.engine_version.isEmpty())
        engine += QStringLiteral(" ") + r.engine_version;
    h += QStringLiteral("<p style='color:%1; margin:0 0 10px 0;'>%2</p>")
             .arg(kMuted, esc(QStringList{r.symbols().join(QStringLiteral(", ")), period,
                                          r.provenance.interval.isEmpty() ? QString() : r.provenance.interval, engine,
                                          QStringLiteral("report of %1").arg(QDateTime::currentDateTime().toString(
                                              QStringLiteral("yyyy-MM-dd HH:mm")))}
                                  .filter(QRegularExpression(QStringLiteral("\\S")))
                                  .join(QStringLiteral(" · "))));
    if (r.synthetic)
        h += QStringLiteral("<p style='background:%1; color:%2; padding:6px; font-weight:bold;'>SYNTHETIC PRICES — "
                            "generated data, not market history. Nothing here describes a real market.</p>")
                 .arg(kWarnBg, kNeg);

    // ── the engine's warnings, most severe first ──
    QStringList warn;
    for (const BtWarning& w : r.warnings)
        if (w.severity != QLatin1String("info") && !w.message.isEmpty())
            warn << esc(w.symbol.isEmpty() ? w.message : QStringLiteral("%1: %2").arg(w.symbol, w.message));
    if (!warn.isEmpty())
        h += QStringLiteral("<div style='background:%1; padding:6px 8px; margin:6px 0;'><b>Warnings</b><br>%2</div>")
                 .arg(kWarnBg, warn.join(QStringLiteral("<br>")));

    // ── the OVERVIEW snapshot: the screen's rows ──
    const QVector<BtKvSection> sections = bt_overview_sections(r);
    h += QStringLiteral("<table width='100%' cellspacing='0' cellpadding='0'><tr>");
    for (int i = 0; i < sections.size(); ++i) {
        if (i == 3)
            h += QStringLiteral("</tr><tr>");
        h += QStringLiteral("<td valign='top' width='33%' style='padding:0 14px 10px 0;'>");
        h += QStringLiteral("<div style='font-size:10px; color:%1; font-weight:bold; letter-spacing:1px; "
                            "border-bottom:1px solid %2; margin-bottom:3px;'>%3</div>")
                 .arg(kMuted, kRule, esc(sections[i].title));
        h += QStringLiteral("<table width='100%' cellspacing='0' cellpadding='1' style='font-size:11px;'>");
        for (const BtKv& kv : sections[i].rows)
            h += QStringLiteral("<tr><td style='color:%1;'>%2</td><td align='right' style='color:%3;'>%4</td></tr>")
                     .arg(kMuted, esc(kv.key), paper_tone(kv.tone), esc(kv.value));
        h += QStringLiteral("</table></td>");
    }
    h += QStringLiteral("</tr></table>");

    // ── equity and drawdown ──
    if (r.t.size() >= 2 && sink) {
        const int ch = width * 42 / 100;
        h += h2(QStringLiteral("Equity and drawdown"));
        h += QStringLiteral("<img src='%1' width='%2' height='%3'>")
                 .arg(sink(QStringLiteral("equity"), equity_chart(r, width, ch, dpr)))
                 .arg(width)
                 .arg(ch);
    }

    // ── calendar years ──
    if (!r.yearly.isEmpty()) {
        h += h2(QStringLiteral("Calendar years"));
        QVector<QStringList> rows;
        for (const auto& y : r.yearly)
            rows << QStringList{QString::number(y.year), signed_cell(y.strategy, pct(y.strategy, 1, true)),
                                signed_cell(y.benchmark, pct(y.benchmark, 1, true)),
                                signed_cell(y.excess, pct(y.excess, 1, true))};
        h += table({QStringLiteral("Year"), QStringLiteral("Strategy"),
                    r.benchmark_symbol.isEmpty() ? QStringLiteral("Benchmark") : r.benchmark_symbol.toUpper(),
                    QStringLiteral("Difference")},
                   rows, {1, 2, 3});
    }

    // ── deepest drawdowns ──
    if (!r.drawdowns.isEmpty()) {
        h += h2(QStringLiteral("Deepest drawdowns"));
        QVector<QStringList> rows;
        for (int i = 0; i < r.drawdowns.size() && i < kTopDrawdowns; ++i) {
            const BtDrawdown& d = r.drawdowns[i];
            rows << QStringList{esc(pct(std::isfinite(d.depth) ? -d.depth : NAN, 1, true)), esc(date_text(d.peak_date)),
                                esc(date_text(d.trough_date)),
                                d.recovery_date.isEmpty() ? QStringLiteral("not yet") : esc(date_text(d.recovery_date)),
                                d.duration_bars >= 0 ? QString::number(d.duration_bars) : QStringLiteral("—")};
        }
        h += table({QStringLiteral("Depth"), QStringLiteral("Peak"), QStringLiteral("Trough"), QStringLiteral("Recovered"),
                    QStringLiteral("Bars")},
                   rows, {0, 4});
    }

    // ── trades ──
    h += h2(QStringLiteral("Trades"));
    if (r.trades.isEmpty()) {
        h += QStringLiteral("<p>No trades.</p>");
    } else {
        QVector<QStringList> rows;
        for (int i = 0; i < r.trades.size() && i < kBtReportMaxTrades; ++i) {
            const BtTrade& t = r.trades[i];
            rows << QStringList{esc(t.symbol), esc(t.side), esc(date_text(t.entry_date)), esc(price(t.entry_price, ccy)),
                                t.open ? QStringLiteral("open") : esc(date_text(t.exit_date)),
                                esc(price(t.open ? t.mark_price : t.exit_price, ccy)), esc(quantity(t.quantity)),
                                signed_cell(t.pnl, money(t.pnl, ccy, true)), signed_cell(t.pnl_pct, pct(t.pnl_pct, 2, true)),
                                esc(exit_reason_text(t.exit_reason))};
        }
        if (r.trades.size() > kBtReportMaxTrades)
            h += QStringLiteral("<p style='color:%1;'>The first %2 of %3 trades; the Trades CSV has every one.</p>")
                     .arg(kMuted)
                     .arg(kBtReportMaxTrades)
                     .arg(r.trades.size());
        h += table({QStringLiteral("Symbol"), QStringLiteral("Side"), QStringLiteral("Entry"), QStringLiteral("Price"),
                    QStringLiteral("Exit"), QStringLiteral("Price"), QStringLiteral("Quantity"), QStringLiteral("P&L"),
                    QStringLiteral("P&L %"), QStringLiteral("Exit reason")},
                   rows, {3, 5, 6, 7, 8});
    }

    // ── costs ──
    if (r.costs.present) {
        h += h2(QStringLiteral("Costs"));
        QVector<QStringList> rows;
        auto row = [&](const QString& k, const QString& v) { rows << QStringList{esc(k), esc(v)}; };
        row(QStringLiteral("Commission"), money(r.costs.total_commission, ccy));
        row(QStringLiteral("Slippage"), std::isfinite(r.costs.total_slippage) ? money(r.costs.total_slippage, ccy)
                                                                              : QStringLiteral("inside the fill prices"));
        if (std::isfinite(r.costs.total_borrow) && r.costs.total_borrow != 0.0)
            row(QStringLiteral("Borrow"), money(r.costs.total_borrow, ccy));
        row(QStringLiteral("Total"), money(r.costs.total_costs, ccy));
        row(QStringLiteral("Return lost a year"), pct(r.costs.cost_drag, 2));
        row(QStringLiteral("Share of the gross profit"), pct(r.costs.pct_of_gross_profit, 1));
        h += table({QStringLiteral("Cost"), QStringLiteral("Amount")}, rows, {1});
    }

    // ── assumptions and data ──
    h += h2(QStringLiteral("How it was tested"));
    const auto& a = r.assumptions;
    QVector<QStringList> rows;
    auto add = [&](const QString& k, const QString& v) {
        if (!v.trimmed().isEmpty())
            rows << QStringList{esc(k), esc(v)};
    };
    add(QStringLiteral("Engine"), a.engine);
    add(QStringLiteral("Orders"), a.fill_description.isEmpty() ? a.execution : a.fill_description);
    add(QStringLiteral("Data"), a.data_source);
    add(QStringLiteral("Costs"), a.costs);
    add(QStringLiteral("Position size"), a.position_sizing);
    add(QStringLiteral("Warm-up"), a.warm_up);
    add(QStringLiteral("Survivorship"), a.survivorship);
    add(QStringLiteral("Risk-free rate"), a.risk_free_description);
    add(QStringLiteral("Annualised by"), a.annualization);
    add(QStringLiteral("Not modelled"), a.not_modelled.join(QStringLiteral("; ")));
    add(QStringLiteral("Settings ignored"), a.ignored_settings.join(QStringLiteral("; ")));
    add(QStringLiteral("Notes"), a.notes.join(QStringLiteral(" ")));
    add(QStringLiteral("Derived data"), r.data_disclosures.join(QStringLiteral(" ")));
    const auto& pv = r.provenance;
    add(QStringLiteral("Source"), QStringList{pv.data_source, pv.adjustment.isEmpty() ? QString() : pv.adjustment + QStringLiteral(" adjusted")}
                                      .filter(QRegularExpression(QStringLiteral("\\S")))
                                      .join(QStringLiteral(", ")));
    if (pv.bars >= 0)
        add(QStringLiteral("Bars"), QStringLiteral("%1 (%2 of warm-up)").arg(pv.bars).arg(std::max(0, pv.warmup_bars)));
    add(QStringLiteral("Run"), QStringList{pv.run_id, pv.started_at, pv.library.isEmpty() ? QString() : pv.library + QStringLiteral(" ") + pv.library_version,
                                           pv.python_version.isEmpty() ? QString() : QStringLiteral("Python ") + pv.python_version}
                                   .filter(QRegularExpression(QStringLiteral("\\S")))
                                   .join(QStringLiteral(" · ")));
    if (!pv.parameters.isEmpty())
        add(QStringLiteral("Parameters"),
            QString::fromUtf8(QJsonDocument(pv.parameters).toJson(QJsonDocument::Compact)).left(1200));
    h += table({QString(), QString()}, rows, {});

    h += QStringLiteral("<p style='color:%1; font-size:10px; margin-top:14px;'>Simulated on historical data with the "
                        "assumptions above; not a record of trading, and no guide to what comes next.</p>")
             .arg(kMuted);
    h += QStringLiteral("</div></body></html>");
    return h;
}

bool bt_write_report_html(const BtRun& r, const QString& path) {
    QString html = bt_report_html(r, kHtmlWidth, 2.0, [](const QString&, const QImage& img) {
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
        return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
    });
    html.replace(QStringLiteral("<html><body style='"),
                 QStringLiteral("<!doctype html><html><head><meta charset='utf-8'><title>%1 — backtest</title></head>"
                                "<body style='margin:28px;")
                     .arg(esc(title_of(r))));
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(html.toUtf8()) > 0;
}

int bt_write_report_pdf(const BtRun& r, const QString& path) {
    // Truncate first: it proves the file can be written (QPrinter fails silently), and a print that then
    // writes nothing leaves an empty file, not an older report that would read as success.
    {
        QFile target(path);
        if (!target.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return 0;
    }
    QPrinter printer(QPrinter::ScreenResolution);
    printer.setResolution(kPdfDpi);
    printer.setPageSize(QPageSize(QPageSize::A4));
    printer.setPageMargins(QMarginsF(15, 15, 15, 15), QPageLayout::Millimeter);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(path);
    printer.setDocName(QStringLiteral("%1 — backtest").arg(title_of(r)));
    ImageDocument doc;
    const QString html = bt_report_html(r, kPdfWidth, 3.0, [&doc](const QString& id, const QImage& img) {
        doc.images.insert(id, img);
        return QStringLiteral("report:/") + id;
    });
    doc.setDocumentMargin(0);
    doc.setPageSize(printer.pageRect(QPrinter::DevicePixel).size());
    doc.setHtml(html);
    const int pages = doc.pageCount();
    doc.print(&printer);
    return QFileInfo(path).size() > 0 ? pages : 0;
}

} // namespace finterm::screens::bt
