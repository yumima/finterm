// src/core/util/XWaylandScale.h
#pragma once

#include <cmath>

namespace finterm::util {

/// The font DPI that gives Qt on X11 the scale a Wayland Qt app has, when
/// XWayland's Xft.dpi carries GNOME's text scaling (Large Text): Qt on X11
/// takes its whole-window scale from Xft.dpi (96 → 1.0, 120 → 1.25), while Qt
/// on Wayland ignores text scaling. `xft_dpi` = 96 × monitor scale × text
/// scale, rounded; the result is that without the text scale, snapped to the
/// monitor's quarter steps when one is within rounding (scale exactly 1.0,
/// 1.25, …: no fractional seams), else exact (133%, 160% monitors).
/// 0 = leave Qt alone: no text scaling, or an Xft.dpi that doesn't carry it
/// (one the user set in ~/.Xresources, say), or one below 96 once divided.
inline int xwayland_font_dpi(double xft_dpi, double text_scale) {
    if (!(xft_dpi > 0) || !(text_scale >= 0.5 && text_scale <= 3.0) || std::abs(text_scale - 1.0) < 0.001)
        return 0;
    const double base = xft_dpi / text_scale;
    // A quarter step (96 × 1.0, 1.25, …) when one is within rounding (Xft.dpi
    // is a whole number); else the exact value (a 133% or 160% monitor).
    const double quarter = std::round(base / 24.0) * 24.0;
    const double target = std::abs(quarter * text_scale - xft_dpi) <= 2.0 ? quarter : std::round(base);
    // Xft.dpi that doesn't carry the text scaling, or below 96 once divided:
    // left alone.
    if (target < 96.0 || std::abs(target * text_scale - xft_dpi) > 2.0 || std::abs(target - xft_dpi) < 0.5)
        return 0;
    return static_cast<int>(target);
}

} // namespace finterm::util
