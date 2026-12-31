#pragma once
#include <array>

namespace finterm::ui {

/// All color, font, and spacing tokens for a single theme preset.
/// Custom painters and QSS builders read from this struct — no hardcoded hex anywhere else.
struct ThemeTokens {
    // --- Identity ---
    const char* name;

    // --- Backgrounds (darkest → lightest) ---
    const char* bg_base;    // deepest background (#080808 in Obsidian)
    const char* bg_surface; // card / panel surface
    const char* bg_raised;  // slightly elevated surfaces (headers, toolbars)
    const char* bg_hover;   // hover state background

    // --- Borders ---
    const char* border_dim;    // hairline, barely visible
    const char* border_med;    // standard separator
    const char* border_bright; // active / focused border

    // --- Anything to click has a box: this outline and fill (docs/COLORS.md) ---
    const char* border_action;   // outline, 3:1 against every background
    const char* bg_action;       // fill
    const char* bg_action_hover; // fill under the mouse

    // --- Text hierarchy ---
    const char* text_primary;   // body / data text
    const char* text_secondary; // labels, captions
    const char* text_tertiary;  // disabled, placeholder
    const char* text_dim;       // near-invisible muted text
    const char* text_action;    // a tab, menu entry or button that can be clicked and is not selected
    const char* text_nav;       // a tab of the main top bar, which has no box

    // --- Accent (theme-defining color) ---
    const char* accent;         // primary highlight (amber/green/blue/orange)
    const char* accent_dim;     // dimmed accent for backgrounds / fills
    const char* accent_hover;   // filled accent button under the mouse
    const char* text_on_accent; // text color when accent is the background

    // --- Interactive chrome (close buttons, toolbar icons) ---
    const char* icon_dim;   // muted icon/button color (close, menu, detach)
    const char* icon_hover; // icon color on hover

    // --- Functional (semantic, consistent meaning across all themes) ---
    const char* positive;     // gain / success / buy
    const char* positive_dim; // dimmed positive for borders
    const char* negative;     // loss / error / sell
    const char* negative_dim; // dimmed negative for borders
    const char* warning;      // caution
    const char* info;         // informational
    const char* cyan;         // secondary highlight / links

    // --- Tinted backgrounds (subtle fills for buy/sell/accent areas) ---
    const char* accent_bg;   // translucent accent background
    const char* positive_bg; // translucent positive background
    const char* negative_bg; // translucent negative background

    // --- Table ---
    const char* row_alt; // alternating row background

    // --- Font ---
    const char* font_family; // CSS font-family string
    int font_size_base;      // default body/data size in px (e.g. 14)

    // --- Chart color palette (6 series colors for multi-line/bar charts) ---
    std::array<const char*, 6> chart_colors;

    // --- Status (not price direction): connected / failed, passed / error ---
    const char* success;
    const char* danger;

    // --- Data-visualisation scales (ThemeManager::chart_color / diverging_color / sequential_color) ---
    std::array<const char*, 12> chart_palette; // categorical; no green or red (those mean direction)
    const char* chart_neutral;                 // diverging-scale midpoint / "no change" fill
    const char* seq_low;                       // sequential scale, t = 0 (recedes into the surface)
    const char* seq_high;                      // sequential scale, t = 1
};

// ---------------------------------------------------------------------------
// Built-in theme preset — defined in ThemeManager.cpp
// ---------------------------------------------------------------------------
extern const ThemeTokens THEME_OBSIDIAN;

} // namespace finterm::ui
