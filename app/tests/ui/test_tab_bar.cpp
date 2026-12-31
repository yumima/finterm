// test_tab_bar.cpp — every tab of the top bar opens its screen with one click,
// and the page row a screen puts under it (PageBar) switches pages the same way.
//
// STRATEGY and QUANT LAB once opened a menu of two screens each; both are one
// screen now, with its pages in a PageBar.

#include "ui/navigation/FKeyBar.h"
#include "ui/widgets/PageBar.h"

#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTest>

using finterm::ui::PageBar;
using finterm::ui::TabBar;

namespace {

QPushButton* button(const QWidget& bar, const QString& text) {
    for (auto* btn : bar.findChildren<QPushButton*>())
        if (btn->text() == text)
            return btn;
    return nullptr;
}

bool lit(const QPushButton* btn) {
    return btn->styleSheet().contains("font-weight:600");
}

} // namespace

class TestTabBar : public QObject {
    Q_OBJECT

  private slots:
    void every_tab_opens_its_screen_with_one_click() {
        TabBar bar;
        const QList<QPair<QString, QString>> tabs = {{"DASHBOARD", "dashboard"},
                                                     {"MARKETS", "markets"},
                                                     {"CRYPTO", "crypto_trading"},
                                                     {"PORTFOLIO", "portfolio"},
                                                     {"INSIDER", "ownership"},
                                                     {"SCREENER", "screener"},
                                                     {"PRIVATE MARKET", "pre_ipo"},
                                                     {"NEWS", "news"},
                                                     {"RESEARCH", "equity_research"},
                                                     {"STRATEGY", "algo_trading"},
                                                     {"NODES", "node_editor"},
                                                     {"CODE", "code_editor"},
                                                     {"QUANT LAB", "ai_quant_lab"},
                                                     {"KNOWLEDGE", "knowledge"}};
        QStringList labels, expected;
        for (auto* btn : bar.findChildren<QPushButton*>())
            labels << btn->text();
        for (const auto& tab : tabs)
            expected << tab.first;
        QCOMPARE(labels, expected);
        for (const auto& tab : tabs) {
            auto* btn = button(bar, tab.first);
            QVERIFY2(!btn->menu(), qPrintable(tab.first));
            QSignalSpy spy(&bar, &TabBar::tab_changed);
            btn->click();
            QCOMPARE(spy.count(), 1);
            QCOMPARE(spy.at(0).at(0).toString(), tab.second);
            for (auto* other : bar.findChildren<QPushButton*>())
                QCOMPARE(lit(other), other == btn);
        }
    }

    void a_page_opens_with_one_click_and_stays_lit() {
        PageBar bar(PageBar::Style::Header, "STRATEGY");
        bar.add_page("build", "BUILD", "");
        bar.add_page("scan", "SCAN", "", true);
        bar.add_rule();
        bar.add_page("learn", "LEARN", "");
        QCOMPARE(bar.page_ids(), QStringList({"build", "scan", "learn"}));
        int steps = 0;
        for (auto* l : bar.findChildren<QLabel*>("pbStep"))
            steps += l->text() == QStringLiteral("›");
        QCOMPARE(steps, 1);

        QSignalSpy spy(&bar, &PageBar::page_selected);
        bar.set_current("build");
        QCOMPARE(spy.count(), 0); // the screen's own change is not a click
        for (int i = 1; i <= 2; ++i) { // the second click must not put it out
            button(bar, "SCAN")->click();
            QCOMPARE(spy.count(), i);
            QCOMPARE(spy.last().at(0).toString(), QString("scan"));
            QVERIFY(button(bar, "SCAN")->isChecked());
            QVERIFY(!button(bar, "BUILD")->isChecked());
        }
    }

    void the_module_row_can_be_filled_again() {
        PageBar bar(PageBar::Style::Tabs);
        bar.add_page("a", "A", "");
        bar.set_current("a");
        bar.clear();
        QVERIFY(bar.page_ids().isEmpty());
        bar.add_page("b", "B", "");
        bar.add_page("a", "A", "");
        QCOMPARE(bar.page_ids(), QStringList({"b", "a"}));
        QCOMPARE(bar.current(), QString());
    }

    void a_narrow_pane_keeps_the_current_page_in_view() {
        PageBar bar(PageBar::Style::Header, "QUANT LAB");
        for (const char* id : {"DATA", "FACTORS", "MODELS", "PORTFOLIO", "SIGNALS", "STATISTICS", "PRICING"})
            bar.add_page(id, id, "");
        QVERIFY(bar.minimumSizeHint().width() < 200); // it scrolls, it does not hold the pane wide
        bar.resize(200, bar.height());
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        auto* scroll = bar.findChild<QScrollArea*>();
        const auto in_view = [&](const QString& text) {
            auto* b = button(bar, text);
            const QRect r(b->mapTo(scroll->viewport(), QPoint(0, 0)), b->size());
            return scroll->viewport()->rect().contains(r);
        };
        QVERIFY(!in_view("PRICING"));
        bar.set_current("PRICING");
        QTRY_VERIFY(in_view("PRICING"));
    }
};

QTEST_MAIN(TestTabBar)
#include "test_tab_bar.moc"
