// The AppImage on GNOME's Wayland session (XWayland): GNOME's text scaling
// taken out of the DPI Qt is given, so finterm has a Wayland Qt app's scale —
// and nothing changed when Xft.dpi doesn't carry it (never smaller).
#include "core/util/XWaylandScale.h"

#include <QtTest>

using finterm::util::xwayland_font_dpi;
using finterm::util::xwayland_scale_factor;

class TestXWaylandScale : public QObject {
    Q_OBJECT
  private slots:
    void divides_gnome_text_scaling_out() {
        QCOMPARE(xwayland_font_dpi(120, 1.25), 96);  // the owner's desktop: ratio exactly 1.0
        QCOMPARE(xwayland_font_dpi(144, 1.5), 96);   // exact, not 1.0000005
        QCOMPARE(xwayland_font_dpi(105, 1.1), 96);   // rounded Xft.dpi: exactly 1.0, not 0.99
        QCOMPARE(xwayland_font_dpi(106, 1.1), 96);   //   … nor 1.004
        QCOMPARE(xwayland_font_dpi(240, 1.25), 192); // a 200% monitor keeps its 2.0
        QCOMPARE(xwayland_font_dpi(180, 1.25), 144); // 150%
        QCOMPARE(xwayland_font_dpi(160, 1.25), 128); // 133% (a third)
        QCOMPARE(xwayland_font_dpi(200, 1.25), 160); // 167%
        QCOMPARE(xwayland_font_dpi(501, 3.0), 168);  // Mutter's adjusted 1.739 at text 3.0
    }
    void factor_gives_the_exact_ratio() {
        QCOMPARE(xwayland_scale_factor(120, 1.25) * 120 / 96, 1.0);
        QCOMPARE(xwayland_scale_factor(105, 1.1) * 105 / 96, 1.0);
        QCOMPARE(xwayland_scale_factor(144, 1.5) * 144 / 96, 1.0);
        QCOMPARE(xwayland_scale_factor(240, 1.25) * 240 / 96, 2.0);
        // Docked later to a 200% monitor: Xft.dpi 96 x 2 x 1.25 = 240 → 2.0 (the factor stays)
        QCOMPARE(xwayland_scale_factor(120, 1.25) * 240 / 96, 2.0);
        QCOMPARE(xwayland_scale_factor(96, 1.25), 0.0);
    }
    void leaves_qt_alone_otherwise() {
        QCOMPARE(xwayland_font_dpi(96, 1.0), 0);   // no text scaling
        QCOMPARE(xwayland_font_dpi(120, 1.0), 0);  // a 125% monitor, no text scaling
        QCOMPARE(xwayland_font_dpi(96, 1.25), 0);  // Xft.dpi without it (no settings daemon): not shrunk
        QCOMPARE(xwayland_font_dpi(110, 1.25), 0); // doesn't carry it
        QCOMPARE(xwayland_font_dpi(144, 1.25), 0); // a user's own 144: not shrunk
        QCOMPARE(xwayland_font_dpi(0, 1.25), 0);   // no Xft.dpi (no xrdb, or not set yet)
        QCOMPARE(xwayland_font_dpi(120, 0), 0);    // no answer from gsettings
        QCOMPARE(xwayland_font_dpi(120, 9), 0);    // nonsense
    }
};

QTEST_GUILESS_MAIN(TestXWaylandScale)
#include "test_xwayland_scale.moc"
