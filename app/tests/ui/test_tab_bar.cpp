// test_tab_bar.cpp — the top bar groups the four quant screens under two menus.
//
// STRATEGY and QUANT LAB are names of buttons, not of screens: what reaches
// tab_changed must be the id of the screen chosen in the menu.

#include "ui/navigation/FKeyBar.h"

#include <QAction>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>

using finterm::ui::TabBar;

namespace {

QPushButton* button(const TabBar& bar, const QString& text) {
    for (auto* btn : bar.findChildren<QPushButton*>())
        if (btn->text() == text)
            return btn;
    return nullptr;
}

QStringList page_ids(const QPushButton* btn) {
    QStringList ids;
    if (btn && btn->menu())
        for (const auto* action : btn->menu()->actions())
            ids << action->data().toString();
    return ids;
}

bool lit(const QPushButton* btn) {
    return btn->styleSheet().contains("font-weight:600");
}

} // namespace

class TestTabBar : public QObject {
    Q_OBJECT

  private slots:
    void quant_screens_are_grouped() {
        TabBar bar;
        QStringList labels;
        for (auto* btn : bar.findChildren<QPushButton*>())
            labels << btn->text();
        const QStringList expected = {"DASHBOARD", "MARKETS",        "CRYPTO", "PORTFOLIO", "INSIDER",
                                      "SCREENER",  "PRIVATE MARKET", "NEWS",   "RESEARCH",  "STRATEGY",
                                      "NODES",     "CODE",           "QUANT LAB", "KNOWLEDGE"};
        QCOMPARE(labels, expected);
        const QStringList strategy_pages = {"algo_trading", "backtesting"};
        const QStringList quant_pages = {"ai_quant_lab", "quantlib"};
        QCOMPARE(page_ids(button(bar, "STRATEGY")), strategy_pages);
        QCOMPARE(page_ids(button(bar, "QUANT LAB")), quant_pages);
    }

    void menu_entry_opens_its_screen() {
        TabBar bar;
        for (const char* label : {"STRATEGY", "QUANT LAB"}) {
            auto* btn = button(bar, label);
            QVERIFY(btn && btn->menu());
            for (auto* action : btn->menu()->actions()) {
                QSignalSpy spy(&bar, &TabBar::tab_changed);
                action->trigger();
                QCOMPARE(spy.count(), 1);
                QCOMPARE(spy.at(0).at(0).toString(), action->data().toString());
                QVERIFY(lit(btn));
            }
        }
    }

    void button_is_lit_for_each_of_its_screens() {
        TabBar bar;
        auto* strategy = button(bar, "STRATEGY");
        auto* quant = button(bar, "QUANT LAB");
        QVERIFY(strategy && quant);
        for (const char* id : {"algo_trading", "backtesting"}) {
            bar.set_active(id);
            QVERIFY(lit(strategy));
            QVERIFY(!lit(quant));
        }
        for (const char* id : {"ai_quant_lab", "quantlib"}) {
            bar.set_active(id);
            QVERIFY(lit(quant));
            QVERIFY(!lit(strategy));
        }
        bar.set_active("markets");
        QVERIFY(!lit(strategy));
        QVERIFY(!lit(quant));
        QVERIFY(lit(button(bar, "MARKETS")));
    }

    void other_tabs_open_with_one_click() {
        TabBar bar;
        const QList<QPair<QString, QString>> tabs = {
            {"MARKETS", "markets"}, {"NODES", "node_editor"}, {"CODE", "code_editor"}};
        for (const auto& tab : tabs) {
            auto* btn = button(bar, tab.first);
            QVERIFY(btn && !btn->menu());
            QSignalSpy spy(&bar, &TabBar::tab_changed);
            btn->click();
            QCOMPARE(spy.count(), 1);
            QCOMPARE(spy.at(0).at(0).toString(), tab.second);
        }
    }
};

QTEST_MAIN(TestTabBar)
#include "test_tab_bar.moc"
