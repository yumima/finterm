// The colour scheme of docs/COLORS.md: text that has to be read clears 4.5:1 on
// every panel background, and something to click never looks like a caption.
#include "ui/theme/Theme.h"

#include <QColor>
#include <QTest>

#include <algorithm>
#include <cmath>

namespace {

namespace c = finterm::ui::colors;

double luminance(const QColor& q) {
    const auto lin = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(q.redF()) + 0.7152 * lin(q.greenF()) + 0.0722 * lin(q.blueF());
}

double contrast(const char* a, const char* b) {
    const double x = luminance(QColor(a));
    const double y = luminance(QColor(b));
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

} // namespace

class TestThemeColors : public QObject {
    Q_OBJECT

  private slots:
    void readable_text_has_contrast_data() {
        QTest::addColumn<QString>("text");
        QTest::newRow("primary") << QString(c::TEXT_PRIMARY());
        QTest::newRow("action") << QString(c::TEXT_ACTION());
        QTest::newRow("nav") << QString(c::TEXT_NAV());
        QTest::newRow("secondary") << QString(c::TEXT_SECONDARY());
        QTest::newRow("tertiary") << QString(c::TEXT_TERTIARY());
        QTest::newRow("amber") << QString(c::AMBER());
        QTest::newRow("positive") << QString(c::POSITIVE());
        QTest::newRow("negative") << QString(c::NEGATIVE());
        QTest::newRow("warning") << QString(c::WARNING());
        QTest::newRow("info") << QString(c::INFO());
        QTest::newRow("cyan") << QString(c::CYAN());
    }
    void readable_text_has_contrast() {
        QFETCH(QString, text);
        const QByteArray t = text.toLatin1();
        for (const char* ground : {c::BG_BASE(), c::BG_SURFACE(), c::BG_RAISED()})
            QVERIFY2(contrast(t.constData(), ground) >= 4.5, ground);
    }

    void text_on_filled_buttons() {
        for (const char* fill : {c::AMBER(), c::AMBER_HOVER(), c::POSITIVE(), c::NEGATIVE()})
            QVERIFY2(contrast(c::TEXT_ON_ACCENT(), fill) >= 4.5, fill);
    }
    void selected_toggle() { QVERIFY(contrast(c::AMBER(), c::ACCENT_BG()) >= 4.5); }

    void clickable_is_not_a_caption() {
        const double action = contrast(c::TEXT_ACTION(), c::BG_SURFACE());
        QVERIFY(action >= 1.8 * contrast(c::TEXT_SECONDARY(), c::BG_SURFACE()));
    }
    // Without a box that can be seen, a tab looks like a label.
    void clickable_has_a_visible_box() {
        for (const char* ground : {c::BG_BASE(), c::BG_SURFACE(), c::BG_RAISED()}) {
            QVERIFY2(contrast(c::BORDER_ACTION(), ground) >= 3.0, ground);
            QVERIFY2(contrast(c::AMBER(), ground) >= 3.0, ground);
        }
        QVERIFY(contrast(c::TEXT_ACTION(), c::BG_ACTION()) >= 4.5);
        QVERIFY(contrast(c::TEXT_PRIMARY(), c::BG_ACTION_HOVER()) >= 4.5);
        QVERIFY(contrast(c::TEXT_DIM(), c::BG_RAISED()) < contrast(c::TEXT_ACTION(), c::BG_ACTION()));
    }
};

QTEST_MAIN(TestThemeColors)
#include "test_theme_colors.moc"
