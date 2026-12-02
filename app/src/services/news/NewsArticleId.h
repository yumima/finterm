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
/// "Morning briefing", are different stories.
inline QString stable_article_id(const QString& link, const QString& headline, const QString& source, int64_t sort_ts) {
    const QString l = link.trimmed();
    const QString key = !l.isEmpty() ? l
                                     : source + QLatin1Char('\n') + headline.simplified().toLower() +
                                           QLatin1Char('\n') + QString::number(sort_ts);
    return QStringLiteral("n") +
           QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
}

} // namespace finterm::services
