// ThemePalettes.cpp — the data-visualisation colour scales (categorical,
// diverging, sequential) and the contrast helpers ThemeManager exposes.
// From FinceptTerminal's ThemePalettes.cpp (AGPL-3.0), reduced to finterm's one dark theme.

#include "ui/theme/ThemeManager.h"

#include <QtGlobal>

#include <cmath>

namespace finterm::ui {

namespace {

struct TpLab {
    double L = 0;
    double a = 0;
    double b = 0;
};

double tp_to_linear(double c) {
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double tp_to_srgb(double c) {
    c = qBound(0.0, c, 1.0);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

TpLab tp_to_oklab(const QColor& c) {
    const double r = tp_to_linear(c.redF());
    const double g = tp_to_linear(c.greenF());
    const double b = tp_to_linear(c.blueF());
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}

QColor tp_from_oklab(const TpLab& lab) {
    const double l_ = lab.L + 0.3963377774 * lab.a + 0.2158037573 * lab.b;
    const double m_ = lab.L - 0.1055613458 * lab.a - 0.0638541728 * lab.b;
    const double s_ = lab.L - 0.0894841775 * lab.a - 1.2914855480 * lab.b;
    const double l = l_ * l_ * l_;
    const double m = m_ * m_ * m_;
    const double s = s_ * s_ * s_;
    const double r = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
    const double g = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
    const double b = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
    return QColor::fromRgbF(static_cast<float>(tp_to_srgb(r)), static_cast<float>(tp_to_srgb(g)),
                            static_cast<float>(tp_to_srgb(b)));
}

/// `from` → `to` at `t` (0..1), interpolated in OKLab (perceptually even).
QColor tp_mix_oklab(const QColor& from, const QColor& to, double t) {
    t = qBound(0.0, t, 1.0);
    const TpLab a = tp_to_oklab(from);
    const TpLab b = tp_to_oklab(to);
    return tp_from_oklab({a.L + (b.L - a.L) * t, a.a + (b.a - a.a) * t, a.b + (b.b - a.b) * t});
}

double tp_relative_luminance(const QColor& c) {
    return 0.2126 * tp_to_linear(c.redF()) + 0.7152 * tp_to_linear(c.greenF()) + 0.0722 * tp_to_linear(c.blueF());
}

/// `over` composited onto the opaque `under`.
QColor tp_composite(const QColor& over, const QColor& under) {
    const double a = over.alphaF();
    if (a >= 1.0)
        return over;
    return QColor::fromRgbF(static_cast<float>(over.redF() * a + under.redF() * (1.0 - a)),
                            static_cast<float>(over.greenF() * a + under.greenF() * (1.0 - a)),
                            static_cast<float>(over.blueF() * a + under.blueF() * (1.0 - a)));
}

} // namespace

QFont ThemeManager::current_font() const {
    QFont f(font_family_);
    f.setStyleHint(QFont::Monospace);
    return f;
}

QColor ThemeManager::chart_color(int index) const {
    const int n = static_cast<int>(current_.chart_palette.size());
    const int i = ((index % n) + n) % n;
    return QColor(current_.chart_palette[static_cast<size_t>(i)]);
}

QColor ThemeManager::diverging_color(double t) const {
    const QColor mid(current_.chart_neutral);
    if (std::isnan(t))
        return mid;
    t = qBound(-1.0, t, 1.0);
    // The direction colours are text colours; as large fills they glare, so the
    // ends of the scale sit a little deeper.
    const QColor end = tp_mix_oklab(QColor(t >= 0 ? current_.positive : current_.negative), QColor(current_.bg_base), 0.18);
    return tp_mix_oklab(mid, end, std::abs(t));
}

QColor ThemeManager::sequential_color(double t) const {
    if (std::isnan(t))
        t = 0.0;
    return tp_mix_oklab(QColor(current_.seq_low), QColor(current_.seq_high), t);
}

double ThemeManager::contrast_ratio(const QColor& a, const QColor& b) {
    const double la = tp_relative_luminance(a);
    const double lb = tp_relative_luminance(b);
    return (qMax(la, lb) + 0.05) / (qMin(la, lb) + 0.05);
}

QColor ThemeManager::contrast_text_on(const QColor& bg) const {
    const QColor solid = tp_composite(bg, QColor(current_.bg_surface));
    const QColor light_ink(current_.text_primary);
    const QColor dark_ink(QStringLiteral("#111111"));
    return contrast_ratio(light_ink, solid) >= contrast_ratio(dark_ink, solid) ? light_ink : dark_ink;
}

QColor ThemeManager::tint_background(const QColor& color, double strength) const {
    if (!color.isValid())
        return color;
    const QColor base(current_.bg_base);
    const double k = qBound(0.0, strength, 1.0);
    return QColor::fromRgbF(static_cast<float>(base.redF() + (color.redF() - base.redF()) * k),
                            static_cast<float>(base.greenF() + (color.greenF() - base.greenF()) * k),
                            static_cast<float>(base.blueF() + (color.blueF() - base.blueF()) * k));
}

QString ThemeManager::overlay_rgba(double alpha) const {
    return QStringLiteral("rgba(255,255,255,%1)").arg(QString::number(qBound(0.0, alpha, 1.0), 'g', 3));
}

} // namespace finterm::ui
