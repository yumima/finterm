#pragma once
#include <QString>

namespace finterm::ui::styles {

QString section_header();

/// News screen global styles (applied once at NewsScreen level, cascades to children).
QString news_screen_styles();

/// Crypto trading screen global styles (applied once at CryptoTradingScreen level).
QString crypto_trading_styles();

/// Equity trading screen global styles (applied once at EquityTradingScreen level).
QString equity_trading_styles();

} // namespace finterm::ui::styles
