// The AppImage on GNOME's Wayland session (XWayland): GNOME's text scaling
// taken out of Qt's scale, so finterm has the scale a Wayland Qt app has.
#include "core/util/XWaylandScale.h"

#include <QtTest>

using finterm::util::xwayland_scale_factor;

class TestXWaylandScale : public QObject {
    Q_OBJECT
  private slots:
    void takes_text_scaling_out() {
        QCOMPARE(xwayland_scale_factor(1.25), 0.8); // the owner's desktop: 120/96 × 0.8 = 1.0
        QCOMPARE(xwayland_scale_factor(1.5), 1.0 / 1.5);
        QCOMPARE(xwayland_scale_factor(2.0), 0.5);
    }
    void leaves_qt_alone_otherwise() {
        QCOMPARE(xwayland_scale_factor(1.0), 0.0); // no text scaling
        QCOMPARE(xwayland_scale_factor(0.0), 0.0); // no answer from gsettings
        QCOMPARE(xwayland_scale_factor(9.0), 0.0); // nonsense
    }
};

QTEST_GUILESS_MAIN(TestXWaylandScale)
#include "test_xwayland_scale.moc"
