#pragma once
// src/screens/algo_trading/PaperRules.h — the ALGO › PAPER rules that need no widgets (tested alone).

#include <QDate>
#include <QDateTime>
#include <QJsonObject>
#include <QString>

namespace finterm::screens {

/// The last US session whose daily bar is final at `now`: today's after 16:10 New York time on a weekday,
/// else the weekday before. Holidays are not known here; the engine then ends at the last bar there is.
QDate paper_last_closed_session(const QDateTime& now);

/// What the rules ask for at the next open, from the replay block of a run that ends at the last close.
enum class PaperNext { Unknown, Buy, Sell, Hold, Wait };
PaperNext paper_next_action(const QJsonObject& replay);

} // namespace finterm::screens
