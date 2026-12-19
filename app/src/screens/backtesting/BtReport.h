#pragma once
// src/screens/backtesting/BtReport.h
//
// The report of one backtest: a page to keep or send — what was tested, the OVERVIEW snapshot (the same rows
// the screen shows), equity against the benchmark with the drawdown, calendar years, the deepest drawdowns,
// the trades, the costs, every assumption and where the data came from, and the engine's warnings on top.
// One HTML builder serves the web page (charts inlined) and the PDF (charts as document resources).

#include "services/backtesting/BacktestResultModel.h"

#include <QImage>
#include <QString>

#include <functional>

namespace finterm::screens::bt {

/// Where a chart goes: returns the src for its <img> (a data: URL for a web page, a resource name for a PDF).
using BtReportImageSink = std::function<QString(const QString& id, const QImage& image)>;

/// At most this many trades are listed; the Trades CSV has every one.
constexpr int kBtReportMaxTrades = 200;

/// The report's HTML: `width` px wide, charts drawn at `dpr` and handed to `sink`.
QString bt_report_html(const services::backtest::BtRun& run, int width, qreal dpr, const BtReportImageSink& sink);
/// Writes the report as a self-contained web page; false when the file cannot be written.
bool bt_write_report_html(const services::backtest::BtRun& run, const QString& path);
/// Writes the report as an A4 PDF; the page count, 0 when the file cannot be written.
int bt_write_report_pdf(const services::backtest::BtRun& run, const QString& path);

} // namespace finterm::screens::bt
