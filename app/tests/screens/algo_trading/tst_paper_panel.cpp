// tests/screens/algo_trading/tst_paper_panel.cpp — ALGO › PAPER: while REPLAY LAST YEAR plays, the player, the
// price and ACCOUNT charts and the account's value fit on the page, and the value is the shown bar's own.
// No Python, network or database: the few service members PaperPanel links to are defined here.
#include "screens/algo_trading/LabView.h"
#include "screens/algo_trading/PaperPanel.h"
#include "screens/algo_trading/ReplayView.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "services/backtesting/BacktestingService.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/LocaleFormat.h"

#include <QApplication>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QTableWidget>
#include <QTest>
#include <QTextDocumentFragment>

#include <algorithm>
#include <cmath>

using finterm::screens::PaperPanel;
using finterm::screens::ReplayView;
using finterm::ui::TimeSeriesChart;
using namespace finterm::services;

namespace {
QVector<algo::AlgoPaperTrade> g_trades; // what list_paper() answers
quint64 g_last_run = 0;                 // the last id execute() gave
} // namespace

// ── The services, as far as PaperPanel uses them ─────────────────────────────

namespace finterm::services::algo {
AlgoTradingService::AlgoTradingService(QObject* parent) : QObject(parent) {}
AlgoTradingService& AlgoTradingService::instance() {
    static AlgoTradingService s;
    return s;
}
void AlgoTradingService::list_paper() {
    emit paper_loaded(g_trades);
}
void AlgoTradingService::stop_paper(const QString&) {}
} // namespace finterm::services::algo

namespace finterm::services::backtest {
BacktestingService::BacktestingService(QObject* parent) : QObject(parent) {}
BacktestingService::~BacktestingService() = default;
BacktestingService& BacktestingService::instance() {
    static BacktestingService s;
    return s;
}
quint64 BacktestingService::execute(const QString&, const QString&, const QJsonObject&) {
    return ++g_last_run;
}
bool BacktestingService::cancel(quint64) {
    return true;
}
} // namespace finterm::services::backtest

namespace finterm::screens {
services::backtest::BtSetup learn_setup(const services::algo::AlgoStrategy&,const QString&, int, const QString&) {
    return {};
}
} // namespace finterm::screens

// ── The test ─────────────────────────────────────────────────────────────────

namespace {

constexpr int kYear = 252;

/// The account after bar `i`: another value on every bar, above and below the 10,000 it starts with.
double equity_at(int i) {
    return 10000.0 + 900.0 * std::sin(i / 25.0) + 1.37 * i;
}

QJsonObject operand(const QString& label, const QString& indicator, bool price, int bars, double base) {
    QJsonArray values;
    for (int i = 0; i < bars; ++i)
        values.append(base + 5.0 * std::sin(i / 9.0));
    return {{"label", label}, {"indicator", indicator}, {"price", price}, {"values", values}};
}

QJsonObject condition(const QString& text, const QJsonObject& a, double level, int bars) {
    QJsonArray met;
    for (int i = 0; i < bars; ++i)
        met.append(i % 2);
    return {{"side", "entry"}, {"text", text}, {"operator", ">"}, {"a", a}, {"levels", QJsonArray{level}}, {"met", met}};
}

backtest::BtOutcome run_of(int bars, bool three_indicators) {
    QJsonArray dates, open, high, low, close, position, cash, equity, entry, exit;
    const QDate first = QDate::currentDate().addDays(-bars);
    for (int i = 0; i < bars; ++i) {
        const double px = 100.0 + 8.0 * std::sin(i / 15.0);
        dates.append(first.addDays(i).toString(Qt::ISODate));
        open.append(px - 0.5);
        high.append(px + 1);
        low.append(px - 1);
        close.append(px);
        position.append(i >= 10 && i < 20 ? 50.0 : 0.0);
        cash.append(i >= 10 && i < 20 ? 5000.0 : equity_at(i));
        equity.append(equity_at(i));
        entry.append(i == 9 ? 1 : 0);
        exit.append(i == 19 ? 1 : 0);
    }
    const auto fill = [](int bar, const char* side) {
        return QJsonObject{{"bar", bar},        {"side", side},      {"quantity", 50.0},  {"price", 100.0},
                           {"refPrice", 99.95}, {"commission", 1.0}, {"reason", "signal"}};
    };
    QJsonArray conditions;
    if (three_indicators) {
        conditions = {condition("RSI(14) > 50", operand("RSI(14)", "RSI", false, bars, 50), 50, bars),
                      condition("MACD(12,26,9) line > 0", operand("MACD(12,26,9) line", "MACD", false, bars, 0), 0, bars),
                      condition("ADX(14) > 20", operand("ADX(14)", "ADX", false, bars, 20), 20, bars)};
    } else {
        conditions = {condition("SMA(20) > 90", operand("SMA(20)", "SMA", true, bars, 100), 90, bars)};
    }
    backtest::BtOutcome out;
    out.kind = backtest::BtOutcome::Kind::Ok;
    out.data = QJsonObject{
        {"performance", QJsonObject{{"totalReturn", equity_at(bars - 1) / equity_at(0) - 1}, {"maxDrawdown", 0.1}}},
        {"extendedStats", QJsonObject{{"buyAndHoldReturn", 0.05}}},
        {"replay", QJsonObject{{"symbol", "SPY"},
                               {"dates", dates},
                               {"open", open},
                               {"high", high},
                               {"low", low},
                               {"close", close},
                               {"position", position},
                               {"cash", cash},
                               {"equity", equity},
                               {"entry", entry},
                               {"exit", exit},
                               {"conditions", conditions},
                               {"fills", QJsonArray{fill(10, "buy"), fill(20, "sell")}}}}};
    return out;
}

QVector<algo::AlgoPaperTrade> paper_trades(int count) {
    QVector<algo::AlgoPaperTrade> out;
    for (int i = 0; i < count; ++i) {
        algo::AlgoPaperTrade t;
        t.id = QStringLiteral("t%1").arg(i);
        t.strategy.name = QStringLiteral("Strategy %1").arg(i + 1);
        t.symbol = QStringLiteral("SPY");
        t.capital = 10000;
        t.started = QDate::currentDate().addDays(-60);
        out.append(t);
    }
    return out;
}

/// `w` lies wholly inside what `area` shows.
bool in_view(const QWidget* w, const QScrollArea* area) {
    const QRect r(w->mapTo(area->viewport(), QPoint(0, 0)), w->size());
    return w->isVisible() && !r.isEmpty() && area->viewport()->rect().contains(r);
}

/// Whether `row` is wholly in sight in the list.
bool row_in_sight(const QTableWidget* t, int row) {
    return t->viewport()->rect().contains(t->visualItemRect(t->item(row, 1)));
}

/// A PAPER page with `count` trades, all computed.
struct Page {
    PaperPanel panel;
    QScrollArea* area = nullptr;
    ReplayView* replay = nullptr;
    QTableWidget* table = nullptr;
    QLabel* account = nullptr;
    QSlider* slider = nullptr;
    quint64 answered = g_last_run;

    explicit Page(int count) {
        g_trades = paper_trades(count);
        // What a 1440 x 810 window leaves below the app's own bars, with a little to spare.
        panel.resize(1440, 610);
        panel.show();
        area = panel.findChild<QScrollArea*>(QString(), Qt::FindDirectChildrenOnly);
        replay = panel.findChild<ReplayView*>();
        table = panel.findChild<QTableWidget*>();
        account = panel.findChild<QLabel*>(QStringLiteral("replayAccount"));
        slider = replay->findChild<QSlider*>();
    }
    void answer(int bars, bool three_indicators) {
        emit backtest::BacktestingService::instance().run_finished(++answered, run_of(bars, three_indicators));
    }
    void answer_all(bool three_indicators) {
        while (answered < g_last_run)
            answer(30, three_indicators);
    }
    QPushButton* button(const QString& text) const {
        for (QPushButton* b : panel.findChildren<QPushButton*>())
            if (b->text() == text)
                return b;
        return nullptr;
    }
    void rehearse(bool three_indicators) {
        button(QStringLiteral("REPLAY LAST YEAR"))->click();
        answer(kYear, three_indicators);
        QCoreApplication::processEvents(); // the layout
    }
    /// The left button on the list, at `pos` in its viewport; the layout follows at once.
    void mouse(QEvent::Type type, QPoint pos) {
        QWidget* on = table->viewport();
        QMouseEvent e(type, pos, on->mapToGlobal(pos), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &e);
        QCoreApplication::processEvents();
    }
    int selected() const { return table->selectionModel()->selectedRows().value(0).row(); }
    bool shows(int bar) const {
        const double eq = equity_at(bar), pct = (eq / equity_at(0) - 1.0) * 100.0;
        const QString want = QStringLiteral("%1 (%2%3%)")
                                 .arg(finterm::ui::formatting::number(eq, 2), pct >= 0 ? QStringLiteral("+") : QString(),
                                      QString::number(pct, 'f', 2));
        const bool ok = slider->value() == bar && account->text().contains(want);
        if (!ok)
            qWarning() << "bar" << slider->value() << "wanted" << bar << want << "shown" << account->text();
        return ok;
    }
};

} // namespace

class TstPaperPanel : public QObject {
    Q_OBJECT
  private slots:
    void rehearsal_fits_and_shows_the_account_data() {
        QTest::addColumn<int>("trades");
        QTest::addColumn<bool>("three_indicators");
        QTest::newRow("one trade") << 1 << false;
        QTest::newRow("twenty trades") << 20 << false;
        QTest::newRow("twenty trades, three indicators") << 20 << true;
    }

    void rehearsal_fits_and_shows_the_account() {
        QFETCH(int, trades);
        QFETCH(bool, three_indicators);
        Page p(trades);
        p.answer_all(three_indicators);
        p.rehearse(three_indicators);

        // (1) playing, and all of it in view without scrolling
        QVERIFY(p.button(QStringLiteral("PAUSE")));
        QCOMPARE(p.area->verticalScrollBar()->maximum(), 0);
        const auto buttons = p.replay->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly);
        QCOMPARE(buttons.size(), 7);
        for (const QPushButton* b : buttons)
            QVERIFY2(in_view(b, p.area), qPrintable(b->text()));
        const auto* chart = p.replay->findChild<TimeSeriesChart*>(); // the price and ACCOUNT panes
        QVERIFY(in_view(chart, p.area));
        QVERIFY(p.account);
        QVERIFY(in_view(p.account, p.area));
        QVERIFY(p.account->mapTo(p.replay, QPoint(0, p.account->height())).y() <= chart->mapTo(p.replay, QPoint(0, 0)).y());
        const QLabel* rehearsal = nullptr;
        for (const QLabel* l : p.panel.findChildren<QLabel*>())
            if (l->text().contains(QLatin1String("REHEARSAL")))
                rehearsal = l;
        QVERIFY(rehearsal);
        QVERIFY(in_view(rehearsal, p.area));
        QVERIFY(rehearsal->text().contains(QLatin1String("buy and hold")));
        QVERIFY(rehearsal->text().contains(QLatin1String("Past prices say nothing certain")));

        // (2) the value is the shown bar's own, however the bar is reached
        QTRY_VERIFY(p.slider->value() > 0); // it plays
        QVERIFY(p.shows(p.slider->value()));
        for (int bar : {0, 125, kYear - 1}) {
            p.slider->setValue(bar);
            QVERIFY(p.shows(bar));
        }
        QTest::keyClick(p.replay, Qt::Key_Home);
        QVERIFY(p.shows(0));
        QPushButton* next_fill = p.button(QStringLiteral("FILL ▶"));
        QVERIFY(next_fill);
        next_fill->click();
        QVERIFY(p.shows(10));
        next_fill->click();
        QVERIFY(p.shows(20));
        QTest::keyClick(p.replay, Qt::Key_Right);
        QVERIFY(p.shows(21));

        // (3) the list is as tall as its rows, at most three; with more it scrolls by itself
        const int row = p.table->verticalHeader()->defaultSectionSize();
        QVERIFY(std::abs(p.table->viewport()->height() - std::min(trades, 3) * row) <= 2); // the frame's pixels
        QCOMPARE(p.table->verticalScrollBar()->maximum() > 0, trades > 3);
    }

    void selected_trade_stays_in_sight() {
        Page p(20);
        QCoreApplication::processEvents();
        p.table->selectRow(8); // still computing: the list is tall, and the row at its lower end
        QCoreApplication::processEvents();
        QVERIFY(row_in_sight(p.table, 8));
        const int tall = p.table->height();
        p.answer_all(false); // its replay is shown, and the list is short
        QCoreApplication::processEvents();
        QVERIFY(p.table->height() < tall);
        QVERIFY(row_in_sight(p.table, 8));
        p.rehearse(false);
        QVERIFY(row_in_sight(p.table, 8));
    }

    // The list gets short for the replay of the trade clicked: not before the button is let go, or the rows would move
    // under the pointer and its next move would select another trade.
    void click_selects_the_row_pressed_data() {
        QTest::addColumn<int>("row");
        QTest::newRow("row 3") << 3;
        QTest::newRow("row 5") << 5;
    }

    void click_selects_the_row_pressed() {
        QFETCH(int, row);
        Page p(20);
        for (int i = 0; i < 10; ++i)
            p.answer(30, false);
        p.table->selectRow(15); // still computing: no replay, and the list is tall
        QCoreApplication::processEvents();
        p.table->scrollToTop();
        const int tall = p.table->height();
        const QPoint at = p.table->visualItemRect(p.table->item(row, 1)).center();
        p.mouse(QEvent::MouseButtonPress, at);
        QCOMPARE(p.selected(), row);
        QVERIFY(!p.replay->isHidden());
        QCOMPARE(p.table->rowAt(at.y()), row);
        p.mouse(QEvent::MouseMove, at + QPoint(0, 1));
        QCOMPARE(p.selected(), row);
        p.mouse(QEvent::MouseButtonRelease, at + QPoint(0, 1));
        QCOMPARE(p.selected(), row);
        QVERIFY(p.table->height() < tall);
        QVERIFY(row_in_sight(p.table, row));
    }

    void replay_arriving_during_a_press_keeps_the_row() {
        Page p(20);
        p.table->selectRow(5);
        QCoreApplication::processEvents();
        p.table->scrollToTop();
        const int tall = p.table->height();
        const QPoint at = p.table->visualItemRect(p.table->item(5, 1)).center();
        p.mouse(QEvent::MouseButtonPress, at);
        p.answer_all(false);
        p.mouse(QEvent::MouseMove, at + QPoint(0, 1));
        QCOMPARE(p.selected(), 5);
        p.mouse(QEvent::MouseButtonRelease, at + QPoint(0, 1));
        QCOMPARE(p.selected(), 5);
        QVERIFY(p.table->height() < tall);
        QVERIFY(row_in_sight(p.table, 5));
    }

    void selected_trade_is_in_sight_after_another_tab() {
        Page p(20);
        QCoreApplication::processEvents();
        p.table->selectRow(8);
        QCoreApplication::processEvents();
        p.panel.hide(); // the replay arrives while another tab is shown
        p.answer_all(false);
        p.panel.show();
        QCoreApplication::processEvents();
        QVERIFY(row_in_sight(p.table, 8));
    }

    void list_is_as_before_without_a_replay() {
        Page p(20);
        p.answer_all(false);
        QVERIFY(p.table->maximumHeight() < 140);
        g_trades.clear();
        algo::AlgoTradingService::instance().list_paper();
        QVERIFY(p.replay->isHidden());
        QCOMPARE(p.table->minimumHeight(), 140);
        QCOMPARE(p.table->maximumHeight(), 260);
    }

    // (4) LEARN's player: no value line, the chart as tall as before
    void plain_replay_is_as_before() {
        ReplayView v;
        v.set_replay(run_of(kYear, false).data.value("replay").toObject());
        const auto* account = v.findChild<QLabel*>(QStringLiteral("replayAccount"));
        QVERIFY(account);
        QVERIFY(account->isHidden());
        QCOMPARE(v.findChild<TimeSeriesChart*>()->minimumHeight(), 420);
    }

    // (5) a fill can be checked by hand: the reference plus or minus the slippage is the price, as printed
    void fill_sum_gives_the_price_shown_data() {
        QTest::addColumn<QString>("side");
        QTest::addColumn<QString>("reason");
        QTest::addColumn<double>("ref");
        QTest::addColumn<double>("price");
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("name");
        QTest::addColumn<double>("open"); // of bar 0
        const auto row = [](const char* title, const char* side, const char* reason, double ref, double price,
                            const char* mode, const char* name, double open = 99.5) {
            QTest::newRow(title) << QString(side) << QString(reason) << ref << price << QString(mode) << QString(name)
                                 << open;
        };
        row("buy", "buy", "signal", 451.9549, 452.180877, "next_open", "the open");
        row("sale", "sell", "signal", 451.9549, 451.728923, "next_open", "the open");
        row("sale at the close", "sell", "signal", 99.95, 99.9, "next_close", "the close");
        row("stop-loss", "sell", "stop_loss", 95, 94.9525, "next_open", "the trigger price");
        row("trailing stop", "sell", "trailing_stop", 95, 94.9525, "next_open", "the trigger price");
        row("take-profit, no slippage", "sell", "take_profit", 110, 110, "next_open", "the trigger price");
        row("stop-loss, gapped", "sell", "stop_loss", 99.5, 99.45, "next_open", "the open");
        row("stop-loss below a cent", "sell", "stop_loss", 0.0000095, 0.000009495, "next_open", "the trigger price",
            0.00001);
        row("stop-loss below a cent, gapped", "sell", "stop_loss", 0.00001, 0.000009995, "next_open", "the open",
            0.00001);
        row("end of the data", "sell", "end_of_data", 100, 99.95, "next_open", "the close");
    }

    void fill_sum_gives_the_price_shown() {
        QFETCH(QString, side);
        QFETCH(QString, reason);
        QFETCH(double, ref);
        QFETCH(double, price);
        QFETCH(QString, mode);
        QFETCH(QString, name);
        QFETCH(double, open);
        QJsonObject replay = run_of(kYear, false).data.value("replay").toObject();
        QJsonArray opens = replay.value("open").toArray();
        opens[0] = open;
        replay["open"] = opens;
        replay["fill"] = mode;
        replay["fills"] = QJsonArray{QJsonObject{{"bar", 0},        {"side", side},      {"quantity", 50.0}, {"price", price},
                                                 {"refPrice", ref}, {"commission", 1.0}, {"reason", reason}}};
        ReplayView v;
        v.set_replay(replay);
        QString text;
        for (const QLabel* l : v.findChildren<QLabel*>())
            if (l->text().contains(QLatin1String("slippage")))
                text = QTextDocumentFragment::fromHtml(l->text()).toPlainText().replace(QChar(QChar::Nbsp), QLatin1Char(' '));
        QVERIFY(!text.isEmpty());
        static const QRegularExpression re(QStringLiteral(
            "(?:BUY|SELL) \\S+ at (\\S+) = \\S+\\s+(the [a-z ]+) ([\\d.,]+) ([+−]) slippage ([\\d.,]+) per share"));
        const QRegularExpressionMatch m = re.match(text);
        QVERIFY2(m.hasMatch(), qPrintable(text));
        const auto value = [&m](int group) { return m.captured(group).remove(QLatin1Char(',')).toDouble(); };
        const bool buy = side == QLatin1String("buy");
        QCOMPARE(m.captured(2), name);
        QCOMPARE(m.captured(4), buy ? QStringLiteral("+") : QStringLiteral("−"));
        QCOMPARE(QString::number(value(3) + (buy ? value(5) : -value(5)), 'f', 4), QString::number(value(1), 'f', 4));
        QVERIFY(std::fabs(value(1) - price) < 1e-4);
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstPaperPanel t;
    return QTest::qExec(&t, argc, argv);
}
#include "tst_paper_panel.moc"
