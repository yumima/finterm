// tests/ui/tst_ts_chart_wheel.cpp — the mouse wheel over a TimeSeriesChart: on a page that scrolls it scrolls
// the page and Ctrl + wheel zooms; on a page that does not, the plain wheel zooms.
#include "ui/charts/TimeSeriesChart.h"

#include <QApplication>
#include <QImage>
#include <QPixmap>
#include <QScrollArea>
#include <QScrollBar>
#include <QTest>
#include <QVBoxLayout>

using finterm::ui::TimeSeriesChart;

namespace {

constexpr double kDay = 86400000.0;

/// A 600 x 400 page: a chart with a widget `below` pixels high under it.
struct Page {
    QScrollArea area;
    TimeSeriesChart* chart = nullptr;

    explicit Page(int below) {
        auto* body = new QWidget;
        auto* col = new QVBoxLayout(body);
        chart = new TimeSeriesChart;
        chart->setFixedHeight(240);
        QVector<QPointF> points;
        for (int i = 0; i < 100; ++i)
            points.append({i * kDay, 100.0 + i});
        const int s = chart->add_series({});
        chart->set_series_data(s, points);
        col->addWidget(chart);
        auto* rest = new QWidget;
        rest->setFixedHeight(below);
        col->addWidget(rest);
        area.setWidgetResizable(true);
        area.setWidget(body);
        area.resize(600, 400);
        area.show();
        (void)QTest::qWaitForWindowExposed(&area);
        chart->grab(); // lays the chart out
    }

    QScrollBar* bar() const { return area.verticalScrollBar(); }
    double span() const { return chart->x_to() - chart->x_from(); }
    QPoint centre() const { return chart->mapTo(&area, chart->rect().center()); }

    /// One notch at the chart's centre, sent to the window so that it travels to the parents as a real one does.
    void wheel(int delta, Qt::KeyboardModifiers mods = Qt::NoModifier) { wheel_at(chart->rect().center(), delta, mods); }

    /// The same at a point of the chart.
    void wheel_at(QPoint at, int delta, Qt::KeyboardModifiers mods) {
        QTest::wheelEvent(area.windowHandle(), chart->mapTo(&area, at), QPoint(0, delta), QPoint(), mods);
    }
};

} // namespace

class TstTsChartWheel : public QObject {
    Q_OBJECT
  private slots:
    void plain_wheel_scrolls_the_page() {
        Page page(2000);
        QVERIFY(page.bar()->maximum() > 0);
        page.chart->set_x_range(20 * kDay, 60 * kDay); // room to zoom either way
        page.chart->grab();
        const double span = page.span();
        page.wheel(120); // already at the top: nothing moves, nothing zooms
        QCOMPARE(page.bar()->value(), 0);
        QCOMPARE(page.span(), span);
        page.wheel(-120);
        QVERIFY(page.bar()->value() > 0);
        QCOMPARE(page.span(), span);
    }

    void plain_wheel_at_the_bottom_does_not_zoom() {
        Page page(200); // scrolls a little: the chart is still in sight at the bottom
        QVERIFY(page.bar()->maximum() > 0);
        page.chart->set_x_range(20 * kDay, 60 * kDay);
        page.chart->grab();
        page.bar()->setValue(page.bar()->maximum());
        const double span = page.span();
        page.wheel(-120);
        QCOMPARE(page.bar()->value(), page.bar()->maximum());
        QCOMPARE(page.span(), span);
    }

    void ctrl_wheel_zooms_and_the_page_stays() {
        Page page(2000);
        const double span = page.span();
        page.wheel(120, Qt::ControlModifier);
        const double zoomed = page.span();
        QVERIFY(zoomed < span);
        QCOMPARE(page.bar()->value(), 0);
        page.chart->grab();
        page.wheel(-120, Qt::ControlModifier); // out again: the page could scroll down, and does not
        QVERIFY(page.span() > zoomed);
        QCOMPARE(page.bar()->value(), 0);
    }

    /// The legend row, the date labels and the value labels are the chart too.
    void ctrl_wheel_beside_the_plot_zooms_and_the_page_stays() {
        Page page(2000);
        const QRect r = page.chart->rect();
        const QList<QPoint> spots{QPoint(r.center().x(), r.top() + 2), QPoint(r.center().x(), r.bottom() - 2),
                                  QPoint(r.left() + 2, r.center().y()), QPoint(r.right() - 2, r.center().y())};
        for (const QPoint& at : spots) {
            page.chart->set_x_range(20 * kDay, 60 * kDay);
            page.chart->grab();
            const double span = page.span();
            page.wheel_at(at, -120, Qt::ControlModifier);
            QCOMPARE(page.bar()->value(), 0);
            QVERIFY(page.span() > span);
        }
    }

    void ctrl_wheel_over_an_empty_chart_leaves_the_page() {
        Page page(2000);
        page.chart->clear();
        page.chart->grab();
        page.wheel(-120, Qt::ControlModifier);
        QCOMPARE(page.bar()->value(), 0);
    }

    void plain_wheel_zooms_where_nothing_scrolls() {
        Page page(20);
        QCOMPARE(page.bar()->maximum(), page.bar()->minimum());
        const double span = page.span();
        page.wheel(120);
        QVERIFY(page.span() < span);
        QVERIFY(page.chart->wheel_hint().isEmpty());
    }

    void hint_only_where_ctrl_is_needed() {
        Page page(2000);
        QVERIFY(page.chart->wheel_hint().contains(QStringLiteral("wheel")));
#ifndef Q_OS_MACOS
        QCOMPARE(page.chart->wheel_hint(), QStringLiteral("Ctrl + wheel zooms"));
#endif
        page.chart->set_zoom_enabled(false);
        QVERIFY(page.chart->wheel_hint().isEmpty());
    }

    /// The box that follows the pointer is drawn with the hint.
    void box_shows_the_hint() {
        Page page(2000);
        QTest::mouseMove(page.area.windowHandle(), page.centre());
        const QImage with = page.chart->grab().toImage();
        page.chart->set_zoom_enabled(false); // of what is drawn, this changes the hint alone
        const QImage without = page.chart->grab().toImage();
        QVERIFY(with != without);
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstTsChartWheel t;
    return QTest::qExec(&t, argc, argv);
}
#include "tst_ts_chart_wheel.moc"
