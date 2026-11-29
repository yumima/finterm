// The AppImage on GNOME's Wayland session (XWayland): Large Text divided out
// of Xft.dpi, so finterm has the scale a Wayland Qt app has — and nothing
// changed when Xft.dpi doesn't carry the text scaling.
#include "core/util/XWaylandScale.h"

#include <QtTest>

using finterm::util::xwayland_font_dpi;

class TestXWaylandScale : public QObject {
    Q_OBJECT
  private slots:
    void divides_gnome_text_scaling_out() {
        QCOMPARE(xwayland_font_dpi(120, 1.25), 96);  // the owner's desktop: 100% monitor
        QCOMPARE(xwayland_font_dpi(240, 1.25), 192); // a 200% monitor keeps its 2.0
        QCOMPARE(xwayland_font_dpi(180, 1.25), 144); // 150% keeps its 1.5
        QCOMPARE(xwayland_font_dpi(105, 1.1), 96);   // rounded Xft.dpi: exactly 1.0, not 0.99
        QCOMPARE(xwayland_font_dpi(106, 1.1), 96);
        QCOMPARE(xwayland_font_dpi(160, 1.25), 128); // a 133% monitor (a third): kept
        QCOMPARE(xwayland_font_dpi(200, 1.25), 160); // 167%
        QCOMPARE(xwayland_font_dpi(210, 1.25), 168); // 175% (a quarter)
    }
    void leaves_qt_alone_otherwise() {
        QCOMPARE(xwayland_font_dpi(96, 1.0), 0);   // no text scaling
        QCOMPARE(xwayland_font_dpi(120, 1.0), 0);  // a 125% monitor, no text scaling
        QCOMPARE(xwayland_font_dpi(96, 1.25), 0);  // Xft.dpi without it (~/.Xresources): not shrunk
        QCOMPARE(xwayland_font_dpi(110, 1.25), 0); // doesn't carry it either
        QCOMPARE(xwayland_font_dpi(144, 1.25), 0); // a user's 144 (no GNOME scale gives it): not shrunk
        QCOMPARE(xwayland_font_dpi(0, 1.25), 0);   // no Xft.dpi
        QCOMPARE(xwayland_font_dpi(120, 0), 0);    // no answer from gsettings
        QCOMPARE(xwayland_font_dpi(120, 9), 0);    // nonsense
    }
};

QTEST_GUILESS_MAIN(TestXWaylandScale)
#include "test_xwayland_scale.moc"
