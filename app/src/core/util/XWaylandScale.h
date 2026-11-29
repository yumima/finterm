// src/core/util/XWaylandScale.h
#pragma once

#include <cmath>
#include <initializer_list>

namespace finterm::util {

/// The font DPI that gives Qt on X11 the scale a Wayland Qt app has, on
/// GNOME's Wayland session: GNOME's settings daemon gives XWayland Xft.dpi =
/// 96 × monitor scale × text scaling (Large Text: 1.25), rounded; Qt on X11
/// scales the whole window by its DPI / 96, and Qt on Wayland ignores text
/// scaling. The result — given to Qt as QT_FONT_DPI, which Qt then uses
/// instead of Xft.dpi — is 96 × the monitor scale: a quarter or a third step
/// (1.0, 1.25, 1.33, …) within 1.5% of Xft.dpi / text scaling (rounding, and
/// Mutter's adjusted fractional scales such as 1.739), so the ratio is exact.
/// 0 = leave Qt alone: no text scaling, no Xft.dpi, or one that doesn't carry
/// the text scaling (96, 110, 144 at 1.25) — never smaller than the desktop.
inline int xwayland_font_dpi(double xft_dpi, double text_scale) {
    if (!(xft_dpi > 0) || !(text_scale >= 0.5 && text_scale <= 3.0) || std::abs(text_scale - 1.0) < 0.001)
        return 0;
    const double base = xft_dpi / text_scale;
    double best = 0;
    for (const double step : {24.0, 32.0}) { // 96 × a quarter, 96 × a third
        const double candidate = std::round(base / step) * step;
        if (candidate >= 96.0 && std::abs(candidate - base) <= 0.015 * base &&
            (best == 0 || std::abs(candidate - base) < std::abs(best - base)))
            best = candidate;
    }
    if (best == 0 || std::abs(best - xft_dpi) < 0.5)
        return 0;
    return static_cast<int>(std::lround(best));
}

} // namespace finterm::util
