// tests/screens/test_canvas_resize.cpp
//
// The dashboard grid under the mouse: tiles resized and dragged on the real
// DashboardCanvas with a stand-in widget. A tile could only be resized in
// whole rows — 100 px and more on a fitted MARKETS page, so a two-row tile
// could only be halved.

#include "screens/dashboard/canvas/DashboardCanvas.h"
#include "screens/dashboard/canvas/WidgetRegistry.h"
#include "screens/dashboard/widgets/BaseWidget.h"

#include <QtTest/QtTest>

// The app's registry names every widget in it; the canvas only looks one up.
namespace finterm::screens {
WidgetRegistry& WidgetRegistry::instance() {
    static WidgetRegistry r;
    return r;
}
WidgetRegistry::WidgetRegistry() {
    WidgetMeta m;
    m.type_id = QStringLiteral("w");
    m.min_w = 2;
    m.min_h = 1;
    m.factory = [](const QJsonObject&) { return new widgets::BaseWidget(QStringLiteral("W")); };
    registry_.insert(m.type_id, m);
}
const WidgetMeta* WidgetRegistry::find(const QString& id) const {
    const auto it = registry_.constFind(id);
    return it == registry_.constEnd() ? nullptr : &it.value();
}
} // namespace finterm::screens

using namespace finterm::screens;

namespace {
GridItem item(const char* id, int x, int y, int w, int h) {
    GridItem it;
    it.id = QStringLiteral("w");
    it.instance_id = id;
    it.cell = {x, y, w, h, 2, 1};
    return it;
}
WidgetTile* tile(const DashboardCanvas& c, const char* id) {
    for (auto* t : c.findChildren<WidgetTile*>())
        if (t->instance_id() == QLatin1String(id))
            return t;
    return nullptr;
}
GridCell cell(const DashboardCanvas& c, const char* id) {
    for (const auto& it : c.current_layout().items)
        if (it.instance_id == QLatin1String(id))
            return it.cell;
    return {};
}
QRect settled(const DashboardCanvas& c, const char* id) {
    const GridLayout l = c.current_layout();
    return grid_to_rect(cell(c, id), l.cols, c.width(), l.row_h, l.margin, l.row_div);
}
void drag(QWidget* w, QPoint from, QPoint by) {
    QTest::mousePress(w, Qt::LeftButton, {}, from);
    const QPoint global = w->mapToGlobal(from);
    QTest::mouseMove(w, w->mapFromGlobal(global + QPoint(by.isNull() ? 0 : 5, 0))); // past the drag threshold
    for (int i = 1; i <= 10; ++i) // the tile moves under the pointer: global positions
        QTest::mouseMove(w, w->mapFromGlobal(global + by * i / 10));
    QTest::mouseRelease(w, Qt::LeftButton, {}, w->mapFromGlobal(global + by));
    QTest::qWait(250); // the settling animation
}
void resize_by(DashboardCanvas& c, const char* id, int dy) {
    auto* t = tile(c, id);
    drag(t, QPoint(t->width() / 2, t->height() - 3), {0, dy});
}
/// A fitted page: three columns, eight rows over 900 px (112 px a row).
void load_page(DashboardCanvas& c) {
    c.set_fit_exact(true);
    c.resize(1400, 900);
    GridLayout l;
    l.rows = 8;
    l.items = {item("a", 0, 0, 3, 2), item("b", 0, 2, 3, 6), item("c", 3, 0, 6, 5), item("d", 3, 5, 6, 3),
               item("e", 9, 0, 3, 8)};
    c.load_layout(l);
    c.fit_rows_to_viewport(900);
    c.show();
    QVERIFY(QTest::qWaitForWindowExposed(&c));
}
} // namespace

class TestCanvasResize : public QObject {
    Q_OBJECT
  private slots:
    void a_tile_takes_the_height_it_is_dragged_to() {
        DashboardCanvas c;
        load_page(c);
        const int before = tile(c, "a")->height();
        QVERIFY(before > 200);
        for (int step : {-40, -40, 25}) { // well under a row each
            const int h = tile(c, "a")->height();
            resize_by(c, "a", step);
            const int got = tile(c, "a")->height() - h;
            QVERIFY2(std::abs(got - step) <= 8, qPrintable(QString("asked %1, got %2").arg(step).arg(got)));
            QCOMPARE(tile(c, "b")->y(), tile(c, "a")->geometry().bottom() + 1 + 4); // the next one follows
        }
        QCOMPARE(tile(c, "c")->height(), settled(c, "c").height()); // nothing beside it changed
        QCOMPARE(cell(c, "c").h, 5 * kRowDiv);
    }
    void grabbing_the_edge_changes_nothing() {
        DashboardCanvas c;
        load_page(c);
        const QRect was = tile(c, "a")->geometry();
        resize_by(c, "a", 0);
        QCOMPARE(tile(c, "a")->geometry(), was);
    }
    void the_edge_lines_up_with_the_tile_beside_it() {
        DashboardCanvas c;
        load_page(c);
        // a grows to 7 px short of c's bottom edge.
        resize_by(c, "a", tile(c, "c")->geometry().bottom() - 7 - tile(c, "a")->geometry().bottom());
        QCOMPARE(tile(c, "a")->geometry().bottom(), tile(c, "c")->geometry().bottom());
    }
    void widening_keeps_the_height() {
        DashboardCanvas c;
        c.resize(1400, 900);
        GridLayout l;
        l.row_div = kRowDiv;
        l.items = {item("a", 0, 0, 3, 25), item("c", 6, 0, 3, 24)}; // one 8 px row apart
        c.load_layout(l);
        c.show();
        QVERIFY(QTest::qWaitForWindowExposed(&c));
        auto* t = tile(c, "a");
        drag(t, QPoint(t->width() - 3, t->height() / 2), {t->width() / 3, 0});
        QCOMPARE(cell(c, "a").w, 4);
        QCOMPARE(cell(c, "a").h, 25);
        resize_by(c, "a", 16);
        resize_by(c, "a", -16); // back to one row off its neighbour
        QCOMPARE(cell(c, "a").h, 25);
    }
    void the_page_end_is_the_end() {
        DashboardCanvas c;
        load_page(c);
        resize_by(c, "d", -90);
        resize_by(c, "d", 300); // far past the page: to its last row
        QCOMPARE(tile(c, "d")->geometry().bottom(), tile(c, "e")->geometry().bottom());
        resize_by(c, "a", 700); // b keeps one authored row
        QCOMPARE(cell(c, "b").h, kRowDiv);
        QCOMPARE(tile(c, "b")->geometry().bottom(), tile(c, "e")->geometry().bottom());
        resize_by(c, "a", -2000); // the title bar stays
        QVERIFY(tile(c, "a")->height() >= 26);
    }
    void a_short_tile_keeps_its_title_bar_on_a_smaller_window() {
        DashboardCanvas c;
        load_page(c);
        resize_by(c, "a", -2000);
        c.fit_rows_to_viewport(300);
        QVERIFY2(tile(c, "a")->height() >= 26, qPrintable(QString::number(tile(c, "a")->height())));
        c.set_row_height(30);
        QTest::qWait(250);
        QVERIFY(tile(c, "a")->height() >= 26);
    }
    void dragging_sideways_is_not_thrown_by_a_few_pixels() {
        DashboardCanvas c;
        c.resize(1400, 900);
        GridLayout l;
        l.items = {item("a", 0, 0, 3, 3), item("b", 0, 3, 3, 3), item("c", 3, 0, 6, 3)};
        c.load_layout(l);
        c.show();
        QVERIFY(QTest::qWaitForWindowExposed(&c));
        auto* bar = tile(c, "a")->content_widget()->drag_handle();
        const int col = tile(c, "c")->x() - tile(c, "a")->x();
        drag(bar, {60, 10}, {col * 3, 20}); // to the free third column, 20 px low
        QCOMPARE(cell(c, "a").x, 9);
        QCOMPARE(cell(c, "a").y, 0);
        QCOMPARE(cell(c, "b").y, 0); // moved up into the place left
        QCOMPARE(cell(c, "c").x, 3);
    }
};

QTEST_MAIN(TestCanvasResize)
#include "test_canvas_resize.moc"
