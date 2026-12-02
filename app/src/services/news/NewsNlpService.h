#pragma once
#include "services/news/NewsService.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

namespace finterm::services {

// ── Service ─────────────────────────────────────────────────────────────────

class NewsNlpService : public QObject {
    Q_OBJECT
  public:
    /// `answer` is the script's whole answer (geolocated_articles, unique_locations,
    /// coverage). Always called once; on failure `error` says why.
    using GeoCallback = std::function<void(bool ok, QJsonObject answer, QString error)>;
    using TranslateCallback = std::function<void(bool, QString translated, QString detected_lang)>;

    static NewsNlpService& instance();

    /// Geolocate articles — extract locations and return coordinates. The one
    /// runner of news_geolocation.py; an article needs an id and a headline
    /// (summary optional). GeopoliticsService geolocates headlines through it.
    void geolocate_articles(const QVector<NewsArticle>& articles, GeoCallback cb);

    /// Translate text to target language.
    void translate_text(const QString& text, const QString& target_lang, TranslateCallback cb);

  private:
    NewsNlpService();

    QJsonArray articles_to_json(const QVector<NewsArticle>& articles) const;
};

} // namespace finterm::services
