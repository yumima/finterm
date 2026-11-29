// src/core/util/XWaylandScale.h
#pragma once

#include <cmath>

namespace finterm::util {

/// The Qt scale factor that gives Qt on X11 the scale a Wayland Qt app has,
/// on GNOME's Wayland session: GNOME's settings daemon gives XWayland
/// Xft.dpi = 96 × monitor scale × text scaling (Large Text: 1.25), Qt on X11
/// scales the whole window by Xft.dpi / 96, and Qt on Wayland ignores text
/// scaling — so 1 / text scaling takes it out and keeps the monitor's scale,
/// whatever it is. (GNOME's Wayland session doesn't load ~/.Xresources: the
/// Xft.dpi is GNOME's.) 0 = leave Qt alone: no text scaling, or no usable
/// answer.
inline double xwayland_scale_factor(double text_scale) {
    if (!(text_scale >= 0.5 && text_scale <= 3.0) || std::abs(text_scale - 1.0) < 0.001)
        return 0;
    return 1.0 / text_scale;
}

} // namespace finterm::util
