// A second start of finterm hands over to the one running, except when that one is closing.
#include "app/SecondStart.h"

#include <QtTest>

using namespace finterm::second_start;

namespace {
/// A running finterm on a clock of its own: answers from `answers_from` to `quits_at`, exits at `gone_at`.
struct Fake {
    int answers_from = 0, quits_at = 1 << 30, gone_at = 1 << 30;
    int now = 0, new_windows = 0, shown = 0;
    Outcome start() {
        return hand_over({[this](bool first) {
                              if (now < answers_from || now >= quits_at)
                                  return false;
                              ++(first ? new_windows : shown);
                              return true;
                          },
                          [this]() { return now < gone_at; }, [this](int ms) { now += ms; }});
    }
};
} // namespace

class TestSecondStart : public QObject {
    Q_OBJECT
  private slots:
    void running_one_opens_a_window() {
        Fake f;
        QCOMPARE(f.start(), Outcome::Taken);
        QCOMPARE(f.new_windows, 1);
    }
    void closing_one_is_waited_for() {
        Fake f{.quits_at = 0, .gone_at = 5000};
        QCOMPARE(f.start(), Outcome::Gone);
        QVERIFY(f.now >= 5000 && f.now < 6000);
    }
    void answered_while_closing() {
        Fake f{.gone_at = 1000};
        QCOMPARE(f.start(), Outcome::Gone);
    }
    void still_starting_shows_one_window() {
        Fake f{.answers_from = 3000};
        QCOMPARE(f.start(), Outcome::Taken);
        QCOMPARE(f.new_windows, 0);
        QCOMPARE(f.shown, 1);
    }
    void stuck_one_is_said() {
        Fake f{.answers_from = 1 << 29};
        QCOMPARE(f.start(), Outcome::Busy);
        QVERIFY(f.now <= kGiveUpMs + 1000);
    }
};

QTEST_GUILESS_MAIN(TestSecondStart)
#include "test_second_start.moc"
