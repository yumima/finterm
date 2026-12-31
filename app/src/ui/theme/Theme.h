#pragma once
#include "ui/theme/ThemeManager.h"
#include "ui/theme/ThemeTokens.h"

#include <QColor>
#include <QFont>
#include <QString>

class QWidget;

namespace finterm::ui {

// ── Color shim ────────────────────────────────────────────────────────────────
// ColorToken is a single type for all color names.
// It holds a pointer-to-member of ThemeTokens and resolves the live value
// from ThemeManager at the point of use.
//
// Supports all usage patterns:
//   .arg(colors::BG_BASE)              — implicit const char* via operator const char*
//   .arg(colors::BG_BASE, colors::X)   — multi-arg via operator const char* (Qt6 variadic)
//   QColor(colors::BG_BASE())          — call it: QColor(const char*). Write the (),
//                                        not QColor(colors::BG_BASE) / QString(colors::X):
//                                        MSVC finds those ambiguous (operator const char*
//                                        and operator QString/QColor both apply)
//   cond ? colors::A : colors::B       — same type, works natively
//   colors::BG_BASE()                  — explicit call via operator()
//   QString var = colors::X            — via operator const char* -> QString(const char*)

struct ColorToken {
    using Field = const char* ThemeTokens::*;
    Field field_;

    constexpr explicit ColorToken(Field f) noexcept : field_(f) {}

    const char* get() const noexcept { return ThemeManager::instance().tokens().*field_; }

    operator const char*() const noexcept { return get(); }
    operator QColor() const { return QColor(get()); }
    operator QString() const { return QString::fromLatin1(get()); }
    const char* operator()() const noexcept { return get(); }
};

namespace colors {

inline constexpr ColorToken BG_BASE{&ThemeTokens::bg_base};
inline constexpr ColorToken BG_SURFACE{&ThemeTokens::bg_surface};
inline constexpr ColorToken BG_RAISED{&ThemeTokens::bg_raised};
inline constexpr ColorToken BG_HOVER{&ThemeTokens::bg_hover};

inline constexpr ColorToken BORDER_DIM{&ThemeTokens::border_dim};
inline constexpr ColorToken BORDER_MED{&ThemeTokens::border_med};
inline constexpr ColorToken BORDER_BRIGHT{&ThemeTokens::border_bright};
/// The box of anything to click (tab, side-menu entry, button): its outline, fill and fill under the mouse.
inline constexpr ColorToken BORDER_ACTION{&ThemeTokens::border_action};
inline constexpr ColorToken BG_ACTION{&ThemeTokens::bg_action};
inline constexpr ColorToken BG_ACTION_HOVER{&ThemeTokens::bg_action_hover};

inline constexpr ColorToken TEXT_PRIMARY{&ThemeTokens::text_primary};
inline constexpr ColorToken TEXT_SECONDARY{&ThemeTokens::text_secondary};
inline constexpr ColorToken TEXT_TERTIARY{&ThemeTokens::text_tertiary};
inline constexpr ColorToken TEXT_DIM{&ThemeTokens::text_dim};
/// Something to click (tab, side-menu entry, quiet button). Not for captions: those are TEXT_SECONDARY.
inline constexpr ColorToken TEXT_ACTION{&ThemeTokens::text_action};
inline constexpr ColorToken TEXT_NAV{&ThemeTokens::text_nav};

inline constexpr ColorToken AMBER{&ThemeTokens::accent};
inline constexpr ColorToken AMBER_DIM{&ThemeTokens::accent_dim};
/// A filled amber button under the mouse. Not AMBER_DIM: dark text cannot be read on it.
inline constexpr ColorToken AMBER_HOVER{&ThemeTokens::accent_hover};
inline constexpr ColorToken ORANGE{&ThemeTokens::accent};
inline constexpr ColorToken TEXT_ON_ACCENT{&ThemeTokens::text_on_accent};

inline constexpr ColorToken POSITIVE{&ThemeTokens::positive};
inline constexpr ColorToken POSITIVE_DIM{&ThemeTokens::positive_dim};
inline constexpr ColorToken NEGATIVE{&ThemeTokens::negative};
inline constexpr ColorToken NEGATIVE_DIM{&ThemeTokens::negative_dim};
inline constexpr ColorToken WARNING{&ThemeTokens::warning};
inline constexpr ColorToken INFO{&ThemeTokens::info};
inline constexpr ColorToken CYAN{&ThemeTokens::cyan};

inline constexpr ColorToken ACCENT_BG{&ThemeTokens::accent_bg};
inline constexpr ColorToken POSITIVE_BG{&ThemeTokens::positive_bg};
inline constexpr ColorToken NEGATIVE_BG{&ThemeTokens::negative_bg};

// Legacy aliases
inline constexpr ColorToken GREEN{&ThemeTokens::positive};
inline constexpr ColorToken RED{&ThemeTokens::negative};
inline constexpr ColorToken WHITE{&ThemeTokens::text_primary};
inline constexpr ColorToken GRAY{&ThemeTokens::text_secondary};
inline constexpr ColorToken MUTED{&ThemeTokens::text_tertiary};
inline constexpr ColorToken DARK{&ThemeTokens::bg_base};
inline constexpr ColorToken PANEL{&ThemeTokens::bg_surface};
inline constexpr ColorToken HEADER{&ThemeTokens::bg_raised};
inline constexpr ColorToken BORDER{&ThemeTokens::border_dim};
inline constexpr ColorToken ROW_ALT{&ThemeTokens::row_alt};

// Status (not price direction): connected / failed, valid / invalid, passed / error.
inline constexpr ColorToken SUCCESS{&ThemeTokens::success};
inline constexpr ColorToken DANGER{&ThemeTokens::danger};
/// Stylesheet rules a section heading adds to TEXT_PRIMARY: the small amber mark on its left. Amber
/// text is kept for what is selected.
inline constexpr const char* HEADING_MARK = "background-image:url(:/ui/heading_mark.png);background-repeat:no-repeat;"
                                            "background-position:left center;padding-left:9px;";
/// Diverging-scale midpoint and "no change" fill for charts.
inline constexpr ColorToken CHART_NEUTRAL{&ThemeTokens::chart_neutral};

// ── Derived colours ───────────────────────────────────────────────────────────

/// True when the active theme has dark backgrounds (finterm's one theme does).
inline bool is_dark() {
    return ThemeManager::instance().is_dark();
}

/// A foreground colour that is not a token (a brand, category or series colour, chosen
/// for the dark ground) made legible on the active theme: unchanged on a dark theme.
inline QColor legible_color(const QColor& color) {
    return color;
}
inline QString legible(const QColor& color) {
    return legible_color(color).name();
}

/// An opaque background washed with `color` at `strength` (0..1). For badges, chips, rows.
inline QColor tint_color(const QColor& color, double strength = 0.14) {
    return ThemeManager::instance().tint_background(color, strength);
}
inline QString tint(const QColor& color, double strength = 0.14) {
    return tint_color(color, strength).name();
}

/// A translucent white veil: a stylesheet "rgba(...)" value, or a QColor for painting.
inline QString overlay(double alpha) {
    return ThemeManager::instance().overlay_rgba(alpha);
}
inline QColor overlay_color(double alpha) {
    QColor c(255, 255, 255);
    c.setAlphaF(static_cast<float>(alpha < 0 ? 0.0 : alpha > 1 ? 1.0 : alpha));
    return c;
}

/// `color` at `alpha` (0..1) as a stylesheet "rgba(...)" value.
inline QString alpha(const QColor& color, double alpha) {
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(color.red())
        .arg(color.green())
        .arg(color.blue())
        .arg(QString::number(alpha < 0 ? 0.0 : alpha > 1 ? 1.0 : alpha, 'g', 3));
}
inline QString alpha(const ColorToken& token, double a) {
    return alpha(QColor(token.get()), a);
}

/// Categorical series colour (12 distinct, wraps). Assign by entity in a fixed order.
inline QColor chart_color(int index) {
    return ThemeManager::instance().chart_color(index);
}
inline int chart_color_count() {
    return ThemeManager::kChartColorCount;
}
/// Diverging scale for signed values: t in -1..1 (clamped), NEGATIVE → CHART_NEUTRAL → POSITIVE.
inline QColor diverging_color(double t) {
    return ThemeManager::instance().diverging_color(t);
}
/// Sequential single-hue scale for magnitudes: t in 0..1 (clamped).
inline QColor sequential_color(double t) {
    return ThemeManager::instance().sequential_color(t);
}
/// Near-white or near-black text, whichever reads better on `bg`.
inline QColor contrast_text_on(const QColor& bg) {
    return ThemeManager::instance().contrast_text_on(bg);
}

} // namespace colors

/// Fonts — read from active theme tokens.
namespace fonts {

struct FontFamilyToken {
    const char* get() const noexcept { return ThemeManager::instance().tokens().font_family; }
    operator QString() const { return QString::fromLatin1(get()); }
    const char* operator()() const noexcept { return get(); }
};

inline constexpr FontFamilyToken DATA_FAMILY{};

constexpr int TITLE = 20;
constexpr int HEADER = 16;
constexpr int BODY = 16;
constexpr int DATA = 14;
constexpr int SMALL = 13;
constexpr int TINY = 12;

/// Runtime font size relative to the user-configured base size.
/// offset=0 → base (e.g. 14px), offset=+2 → 16px, offset=-2 → 12px.
/// Hard floor of 12px — nothing in the UI is ever rendered smaller than this.
inline int font_px(int offset = 0) {
    int v = ThemeManager::instance().tokens().font_size_base + offset;
    return v < 12 ? 12 : v;
}

/// CSS-ready string helper — use it in setStyleSheet() so font sizes scale
/// consistently when the user adjusts the base font size setting.
///
///   ui_px() — widget title bars, section headers (base-2, min 12)
///
/// At the default base (14px) it returns 12px — the app-wide minimum.
inline QString ui_px() {
    return QString::number(font_px(-2)) + "px";
}

/// font_px(offset) as text (no unit), for stylesheets assembled by concatenation:
///   "font-size:" + ui::fonts::px(-2) + "px;"
inline QString px(int offset = 0) {
    return QString::number(font_px(offset));
}

/// The user's font at `offset` px from the base size, for QPainter text and setFont().
inline QFont font(int offset = 0, int weight = QFont::Normal) {
    QFont f = ThemeManager::instance().current_font();
    f.setPixelSize(font_px(offset));
    f.setWeight(static_cast<QFont::Weight>(weight));
    return f;
}
} // namespace fonts

/// Returns "#16a34a" for positive values, "#dc2626" for negative.
QString change_color(double value);

/// QWidget::setStyleSheet() re-polishes the widget and its children even when
/// the string is identical. Paths that run on every live tick (a colour that
/// rarely flips) call this instead.
void set_style_if_changed(QWidget* w, const QString& style);

bool is_rtl();
void set_rtl(bool rtl);

} // namespace finterm::ui
