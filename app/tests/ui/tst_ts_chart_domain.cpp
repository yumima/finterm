// tests/ui/tst_ts_chart_domain.cpp — TimeSeriesChart::set_x_domain: a replay drawing bar by bar shows the
// window it asked for from its first bar, not a zero-wide axis around one point.
#include "ui/charts/TimeSeriesChart.h"

#include <QApplication>
#include <QTest>

using finterm::ui::TimeSeriesChart;

namespace {
constexpr double kDay = 86400000.0;
}

class TstTsChartDomain : public QObject {
    Q_OBJECT
  private slots:
    void one_point_without_domain_is_narrow() {
        TimeSeriesChart c;
        const int s = c.add_series({});
        c.set_series_data(s, {10 * kDay}, {100000.0});
        c.set_x_range(10 * kDay, 40 * kDay); // clamped to the data: one point
        QVERIFY(c.x_to() - c.x_from() <= kDay);
    }

    void domain_widens_the_extent() {
        TimeSeriesChart c;
        const int s = c.add_series({});
        c.set_series_data(s, {10 * kDay}, {100000.0});
        c.set_x_domain(10 * kDay, 200 * kDay);
        c.set_x_range(10 * kDay, 40 * kDay); // a 30-day window from the first bar
        QCOMPARE(c.x_from(), 10 * kDay);
        QCOMPARE(c.x_to(), 40 * kDay);
        c.reset_x_range(); // All: the whole domain
        QCOMPARE(c.x_from(), 10 * kDay);
        QCOMPARE(c.x_to(), 200 * kDay);
        c.set_x_domain(qQNaN(), qQNaN()); // cleared: the data alone
        QVERIFY(c.x_to() - c.x_from() <= kDay);
    }

    void clear_drops_the_domain() {
        TimeSeriesChart c;
        c.set_x_domain(0, 100 * kDay);
        c.clear();
        const int s = c.add_series({});
        c.set_series_data(s, {5 * kDay, 6 * kDay}, {1.0, 2.0});
        QCOMPARE(c.x_from(), 5 * kDay);
        QCOMPARE(c.x_to(), 6 * kDay);
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstTsChartDomain t;
    return QTest::qExec(&t, argc, argv);
}
#include "tst_ts_chart_domain.moc"
