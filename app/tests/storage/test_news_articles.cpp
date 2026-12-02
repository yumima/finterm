// tests/storage/test_news_articles.cpp
//
// Bookmarks (SAVED) and read marks are columns on a stored story: from
// April to December 2026 nothing stored the fetched stories, so every
// bookmark failed with "Article not found" and read marks were lost on
// restart. NewsService stores each fetch with upsert_batch; this pins what
// that row makes possible, and that the 30-day prune keeps a bookmark.
//
// Runs the real repository and migrations against a temp SQLite file. The
// enum <-> string helpers live in NewsService.cpp (the whole news stack);
// they are given here in the same shape.

#include "storage/repositories/NewsArticleRepository.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QDateTime>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace finterm::services {
QString priority_string(Priority) {
    return QStringLiteral("ROUTINE");
}
QString sentiment_string(Sentiment) {
    return QStringLiteral("NEUTRAL");
}
QString impact_string(Impact) {
    return QStringLiteral("LOW");
}
QString threat_level_string(ThreatLevel) {
    return QStringLiteral("INFO");
}
Priority priority_from_string(const QString&) {
    return Priority::ROUTINE;
}
Sentiment sentiment_from_string(const QString&) {
    return Sentiment::NEUTRAL;
}
Impact impact_from_string(const QString&) {
    return Impact::LOW;
}
ThreatLevel threat_level_from_string(const QString&) {
    return ThreatLevel::INFO;
}
} // namespace finterm::services

using finterm::NewsArticleRepository;
using finterm::services::NewsArticle;

static NewsArticle story(const QString& id, int64_t ts) {
    NewsArticle a;
    a.id = id;
    a.headline = "Headline " + id;
    a.source = "Wire";
    a.link = "https://example.com/" + id;
    a.sort_ts = ts;
    return a;
}

class TestNewsArticles : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(dir_.isValid());
        finterm::register_migration_v013();
        auto opened = finterm::Database::instance().open(dir_.filePath(QStringLiteral("test.db")));
        QVERIFY2(opened.is_ok(), opened.is_err() ? opened.error().c_str() : "");
        auto& repo = NewsArticleRepository::instance();
        repo.ensure_seen_column();
        repo.ensure_saved_column();
    }

    void an_unstored_story_cannot_be_bookmarked() {
        QVERIFY(NewsArticleRepository::instance().toggle_saved("never-stored").is_err());
    }

    void a_stored_story_is_bookmarked_and_listed() {
        auto& repo = NewsArticleRepository::instance();
        const int64_t now = QDateTime::currentSecsSinceEpoch();
        QVERIFY(repo.upsert_batch({story("a", now), story("b", now)}).is_ok());
        QVERIFY(repo.upsert_batch({story("a", now)}).is_ok()); // the next refresh: no duplicate
        QCOMPARE(repo.count(), 2);

        auto t = repo.toggle_saved("a");
        QVERIFY(t.is_ok() && t.value());
        auto saved = repo.load_saved();
        QVERIFY(saved.is_ok());
        QCOMPARE(saved.value().size(), 1);
        QCOMPARE(saved.value().first().headline, QStringLiteral("Headline a"));
    }

    void a_read_mark_survives_a_restart() {
        auto& repo = NewsArticleRepository::instance();
        QVERIFY(repo.mark_seen("b").is_ok());
        auto seen = repo.load_seen_ids(0);
        QVERIFY(seen.is_ok());
        QVERIFY(seen.value().contains("b"));
    }

    void the_prune_keeps_a_bookmark() {
        auto& repo = NewsArticleRepository::instance();
        const int64_t old = QDateTime::currentSecsSinceEpoch() - 60LL * 86400;
        QVERIFY(repo.upsert_batch({story("old-kept", old), story("old-gone", old)}).is_ok());
        QVERIFY(repo.toggle_saved("old-kept").is_ok());
        QVERIFY(repo.prune_older_than(QDateTime::currentSecsSinceEpoch() - 30LL * 86400).is_ok());
        auto saved = repo.load_saved();
        QVERIFY(saved.is_ok());
        QStringList ids;
        for (const auto& a : saved.value())
            ids << a.id;
        QVERIFY(ids.contains("old-kept"));
        QCOMPARE(repo.count(), 3); // a, b, old-kept
    }

  private:
    QTemporaryDir dir_;
};

QTEST_GUILESS_MAIN(TestNewsArticles)
#include "test_news_articles.moc"
