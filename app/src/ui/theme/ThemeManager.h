#pragma once
#include "ui/theme/QssSlots.h"
#include "ui/theme/ThemeTokens.h"

#include <QColor>
#include <QFont>
#include <QObject>
#include <QString>

namespace finterm::ui {

/// Central theming singleton.
/// Owns the active ThemeTokens, builds the global QSS string, and notifies
/// all custom-painted widgets via theme_changed so they can re-render.
///
/// Usage:
///   ThemeManager::instance().apply_theme("Obsidian");
///   connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this, [...]);
class ThemeManager : public QObject {
    Q_OBJECT

  public:
    static ThemeManager& instance();

    /// The base font size a fresh profile uses, and the floor no text goes below.
    static constexpr int kDefaultFontPx = 14;
    static constexpr int kFloorFontPx = 12;

    /// finterm has one theme, Obsidian, and it is dark.
    bool is_dark() const { return true; }
    /// The user's font family (font size left to the caller).
    QFont current_font() const;
    /// The user's base font size in px.
    int font_size_px() const { return font_size_px_; }
    /// True while the theme_changed handlers run: a handler that would show widgets or ask
    /// for size hints waits for appearance_settled instead.
    bool notifying() const { return notifying_; }

    // ── Data-visualisation colours ──────────────────────────────────────────
    /// Categorical series colour `index` (wraps; negative indices fold). None is a direction hue.
    QColor chart_color(int index) const;
    static constexpr int kChartColorCount = 12;
    /// Diverging scale: t = -1 → negative, 0 → chart_neutral, +1 → positive (clamped; NaN = neutral),
    /// interpolated in OKLab.
    QColor diverging_color(double t) const;
    /// Sequential single-hue scale: t = 0 recedes into the surface, 1 is the strongest (clamped).
    QColor sequential_color(double t) const;
    /// Near-white or near-black ink, whichever has the higher WCAG contrast on `bg`
    /// (a translucent `bg` is composited over bg_surface first).
    QColor contrast_text_on(const QColor& bg) const;
    /// WCAG contrast ratio between two opaque colours (1..21).
    static double contrast_ratio(const QColor& a, const QColor& b);
    /// `color` mixed into the base background at `strength` (0..1): an opaque tinted fill.
    QColor tint_background(const QColor& color, double strength) const;
    /// A translucent white veil as a QSS "rgba(...)" string (hover washes, hairlines).
    QString overlay_rgba(double alpha) const;

    /// Apply theme (always Obsidian — single theme mode).
    /// Builds global QSS from tokens and calls qApp->setStyleSheet().
    /// Emits theme_changed(tokens) so custom painters can update.
    void apply_theme(const QString& name);

    /// Change content density: "Compact" (2px), "Default" (4px), "Comfortable" (8px).
    /// Adjusts padding token in global QSS and re-applies.
    void apply_density(const QString& density);

    /// Read access to the currently active token set.
    /// Custom painters call: QColor(ThemeManager::instance().tokens().accent)
    const ThemeTokens& tokens() const { return current_; }

    QString current_theme_name() const;
    static QStringList available_densities(); // single source of truth for density names

    /// Returns QSS that must be applied directly to the CDockManager widget
    /// to override ADS's internally loaded default.css / focus_highlighting.css.
    QString build_ads_qss() const;

    /// The application-wide QSS for the current tokens/font/density.
    QString build_global_qss() const;
    /// Same, with the template/value match report (for tests).
    QssSlotFill build_global_qss_fill() const;

  signals:
    /// Emitted after every successful apply_theme / apply_density call.
    /// Custom paintEvent widgets connect to this to invalidate caches and call update().
    void theme_changed(const finterm::ui::ThemeTokens& tokens);
    /// Emitted once per appearance change, after every theme_changed handler has run. Work
    /// that shows or hides widgets or asks for size hints belongs here.
    void appearance_settled();

  private:
    ThemeManager();

    void rebuild_and_apply();

    ThemeTokens current_;
    QString font_family_ = "Consolas";
    int font_size_px_ = 14;
    int density_pad_ = 4;        // px padding driven by density setting
    mutable QString cached_qss_; // last built QSS — skip rebuild if tokens unchanged
    bool notifying_ = false;     // inside emit theme_changed
};

} // namespace finterm::ui
