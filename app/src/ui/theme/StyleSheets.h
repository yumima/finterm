#pragma once
#include "ui/theme/Theme.h"

#include <QString>

namespace finterm::ui::styles {

QString section_header();

/// A row in a list or a side menu: no box, a hairline under it, a fill under the pointer, and amber
/// with an amber left edge when it is checked. `layout` is the row's own padding and font.
/// Boxes are for tabs, toggles and action buttons (docs/COLORS.md).
inline QString row_button(const QString& layout = QStringLiteral("padding:0 10px;"),
                          const QString& selector = QStringLiteral("QPushButton")) {
    return QString("%1 { background:transparent; border:none; border-bottom:1px solid %2; border-left:2px solid transparent;"
                   "  border-radius:0; color:%3; text-align:left; %4 }"
                   "%1:hover { background:%5; color:%6; }"
                   "%1:checked { background:%7; color:%8; border-left-color:%8; }")
        .arg(selector, colors::BORDER_DIM(), colors::TEXT_ACTION(), layout, colors::BG_ACTION_HOVER(),
             colors::TEXT_PRIMARY(), colors::ACCENT_BG(), colors::AMBER());
}

/// A small glyph button (close, refresh, configure): no box, a fill under the pointer. `hover` is
/// the glyph's colour under the pointer.
inline QString icon_button(const QString& hover, const QString& layout = QString()) {
    return QString("QPushButton { background:transparent; border:none; border-radius:3px; color:%1; padding:0; %2 }"
                   "QPushButton:hover { background:%3; color:%4; }")
        .arg(colors::TEXT_ACTION(), layout, colors::BG_ACTION_HOVER(), hover);
}

/// News screen global styles (applied once at NewsScreen level, cascades to children).
QString news_screen_styles();

/// Crypto trading screen global styles (applied once at CryptoTradingScreen level).
QString crypto_trading_styles();

/// Equity trading screen global styles (applied once at EquityTradingScreen level).
QString equity_trading_styles();

} // namespace finterm::ui::styles
