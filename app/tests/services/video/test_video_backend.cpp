// tests/services/video/test_video_backend.cpp
//
// When no Qt Multimedia backend loads, the video player must say why instead
// of reconnecting. Windows N/KN without Media Foundation is the case that
// shipped: both Windows plugins import MFPlat.dll, so neither loads.

#include "services/video/VideoBackend.h"

#include <QCoreApplication>
#include <QMediaPlayer>
#include <QPluginLoader>
#include <QtTest/QtTest>

using namespace finterm::services::video;

class TestVideoBackend : public QObject {
    Q_OBJECT
  private slots:
    void available_backend_is_never_blocked() {
        QCOMPARE(classify_native_video(true, true), NativeVideoUnavailable::None);
        // A loaded backend wins even if the Media Foundation probe disagrees.
        QCOMPARE(classify_native_video(true, false), NativeVideoUnavailable::None);
        QVERIFY(native_video_unavailable_message(NativeVideoUnavailable::None).isEmpty());
    }

    void missing_media_foundation_is_named_with_the_fix() {
        QCOMPARE(classify_native_video(false, false), NativeVideoUnavailable::MediaFoundationMissing);
        const QString msg = native_video_unavailable_message(NativeVideoUnavailable::MediaFoundationMissing);
        QVERIFY(msg.contains(QLatin1String("Media Feature Pack")));
        QVERIFY(msg.contains(QLatin1String("ms-settings:optionalfeatures")));
        QVERIFY(!msg.contains(QLatin1String("reconnect"), Qt::CaseInsensitive));
    }

    void no_backend_for_another_reason() {
        QCOMPARE(classify_native_video(false, true), NativeVideoUnavailable::NoBackend);
        const QString msg = native_video_unavailable_message(NativeVideoUnavailable::NoBackend);
        QVERIFY(!msg.isEmpty());
        QVERIFY(!msg.contains(QLatin1String("Media Feature Pack")));
    }

#ifdef FINTERM_FFMPEG_PLUGIN
    // Before any QMediaPlayer exists: Qt picks its backend once per process,
    // from these paths only — finterm's plugin, never Qt's stock one.
    void initTestCase() { QCoreApplication::setLibraryPaths({QStringLiteral(FINTERM_QT_PLUGINS_DIR)}); }

    // The plugin finterm ships loads where Qt's stock one cannot: no Media
    // Foundation imported at load time (Windows N/KN has none).
    void finterm_plugin_loads_without_media_foundation_imports() {
        QPluginLoader loader(QStringLiteral(FINTERM_FFMPEG_PLUGIN));
        QCOMPARE(loader.metaData().value(QLatin1String("className")).toString(), QStringLiteral("QFFmpegMediaPlugin"));
        QVERIFY2(loader.load(), qPrintable(loader.errorString()));
    }

    // With it, QMediaPlayer has a backend on every Windows machine — on N/KN
    // too, where media_foundation_present() is false. This is the fix.
    void player_has_a_backend_with_or_without_media_foundation() {
        QMediaPlayer player;
        const bool mf = media_foundation_present();
        qInfo() << "media_foundation_present" << mf << "QMediaPlayer::isAvailable" << player.isAvailable();
        QVERIFY(player.isAvailable());
    }
#else
    // No finterm plugin in this build (not Windows): Media Foundation is a
    // Windows thing, so the probe must never report it missing here.
    void probe_reports_media_foundation_off_windows() {
#    ifndef _WIN32
        QVERIFY(media_foundation_present());
#    endif
        QMediaPlayer player;
        qInfo() << "QMediaPlayer::isAvailable" << player.isAvailable();
    }
#endif
};

QTEST_MAIN(TestVideoBackend)
#include "test_video_backend.moc"
