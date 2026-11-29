// src/core/util/XWaylandScale.h
#pragma once

#include <cmath>
#include <initializer_list>

namespace finterm::util {

/// The font DPI that gives Qt on X11 the scale a Wayland Qt app has, when
/// XWayland's Xft.dpi carries GNOME's text scaling (Large Text): Qt on X11
/// takes its whole-window scale from Xft.dpi (96 → 1.0, 120 → 1.25), while Qt
/// on Wayland ignores text scaling. `xft_dpi` = 96 × monitor scale × text
/// scale, rounded; the result is 96 × the monitor scale — one GNOME offers, a
/// quarter (1.0, 1.25, 1.5, 1.75, 2.0, …) or a third (1.33, 1.67, …) — that
/// gives that Xft.dpi within rounding.
/// 0 = leave Qt alone: no text scaling, or an Xft.dpi no such monitor scale
/// explains (one the user set in ~/.Xresources, say: 96, 110, 144 at 1.25).
inline int xwayland_font_dpi(double xft_dpi, double text_scale) {
    if (!(xft_dpi > 0) || !(text_scale >= 0.5 && text_scale <= 3.0) || std::abs(text_scale - 1.0) < 0.001)
        return 0;
    const double base = xft_dpi / text_scale;
    double best = 0;
    for (const double step : {24.0, 32.0}) { // 96 × a quarter, 96 × a third
        const double candidate = std::round(base / step) * step;
        if (candidate >= 96.0 && std::abs(candidate * text_scale - xft_dpi) <= 2.0 &&
            (best == 0 || std::abs(candidate - base) < std::abs(best - base)))
            best = candidate;
    }
    if (best == 0 || std::abs(best - xft_dpi) < 0.5)
        return 0;
    return static_cast<int>(std::round(best));
}

} // namespace finterm::util
