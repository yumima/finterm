#pragma once
// A news story's id: from what the story is, not from when it was fetched.
// Bookmarks, read marks and the stored copy (news_articles) hang on it, so the
// same story must parse to the same id on every refresh and after a restart.

#include <QCryptographicHash>
#include <QString>

#include <cstdint>

namespace finterm::services {

/// The link is the story. An item without one is its outlet, headline and
/// publication time: two outlets' "Market update", or one outlet's daily
/// "Morning briefing", are different stories. Undated too, its text tells
/// one day's item from the next.
inline QString stable_article_id(const QString& link, const QString& headline, const QString& source, int64_t sort_ts,
                                 const QString& summary) {
    const QString l = link.trimmed();
    QString key = l;
    if (key.isEmpty()) {
        key =
            source + QLatin1Char('\n') + headline.simplified().toLower() + QLatin1Char('\n') + QString::number(sort_ts);
        if (sort_ts <= 0)
            key += QLatin1Char('\n') + summary.simplified();
    }
    return QStringLiteral("n") +
           QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
}

} // namespace finterm::services
