#include "services/news/NewsNlpService.h"

#include "core/logging/Logger.h"
#include "python/PythonRunner.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>

namespace finterm::services {

NewsNlpService& NewsNlpService::instance() {
    static NewsNlpService s;
    return s;
}

NewsNlpService::NewsNlpService() = default;

QJsonArray NewsNlpService::articles_to_json(const QVector<NewsArticle>& articles) const {
    QJsonArray arr;
    for (const auto& a : articles) {
        QJsonObject obj;
        obj["id"] = a.id;
        obj["headline"] = a.headline;
        obj["summary"] = a.summary;
        obj["source"] = a.source;
        obj["category"] = a.category;
        obj["region"] = a.region;
        obj["sort_ts"] = static_cast<qint64>(a.sort_ts);
        arr.append(obj);
    }
    return arr;
}

void NewsNlpService::geolocate_articles(const QVector<NewsArticle>& articles, GeoCallback cb) {
    auto json_str = QString::fromUtf8(QJsonDocument(articles_to_json(articles)).toJson(QJsonDocument::Compact));

    // No QPointer guard: nothing of the service is touched in the callback,
    // and the caller must always hear back (an MCP call waits on it).
    python::PythonRunner::instance().run(
        "news_geolocation.py", {"extract_and_geocode", json_str}, [cb](python::PythonResult result) {
            const QJsonObject answer = QJsonDocument::fromJson(python::extract_json(result.output).toUtf8()).object();
            if (!result.success || !answer.value("success").toBool()) {
                QString err = python::failure_message(result);
                if (err.isEmpty())
                    err = QStringLiteral("Unreadable geolocation answer");
                LOG_WARN("NewsNlpService", "Geolocation failed: " + err);
                cb(false, {}, err);
                return;
            }
            cb(true, answer, {});
        });
}

void NewsNlpService::translate_text(const QString& text, const QString& target_lang, TranslateCallback cb) {
    python::PythonRunner::instance().run(
        "translate_text.py", {"single", text, "auto", target_lang}, [cb](python::PythonResult result) {
            if (!result.success) {
                cb(false, {}, {});
                return;
            }
            auto doc = QJsonDocument::fromJson(result.output.toUtf8());
            auto obj = doc.object();
            cb(obj["success"].toBool(), obj["translated"].toString(), obj["detected_lang"].toString());
        });
}

} // namespace finterm::services
