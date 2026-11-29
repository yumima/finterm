#pragma once
// VideoTest.h — `finterm --videotest [report.json] [url]`: does this install
// play video?
//
// The TV tile plays a stream with QMediaPlayer into a QVideoSink (frames are
// drawn by finterm itself — VideoPlayerWidget.cpp), a live stream through the
// local relay (services/video/LiveHlsProxy). This plays a public HLS stream the
// same ways, for a few seconds each, and reports what arrived: frames, the
// first frame's format and whether it converts to an image (what the tile
// draws), the player's states and errors, and the Qt media backend in use. No
// window, no account. Exit code: 0 every way gave pictures · 5 one did not ·
// 6 the stream could not be fetched at all (the relay never got its playlist:
// the test stream's host, not this install).

#include "core/logging/Logger.h"
#include "services/video/LiveHlsProxy.h"

#include <QAudioOutput>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMediaPlayer>
#include <QPointer>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoSink>

#include <cstdio>
#include <functional>
#include <memory>

namespace finterm::videotest {

// Apple's sample stream, one rendition: a media playlist, as the relay is given
// for a live YouTube stream (a master playlist has no segments to keep).
inline constexpr const char* kDefaultUrl =
    "https://devstreaming-cdn.apple.com/videos/streaming/examples/bipbop_4x3/gear1/prog_index.m3u8";
inline constexpr int kPlayMs = 20000;

struct Trial {
    QString name;
    bool via_relay = false;
    bool with_audio = true;
};

inline int run(QCoreApplication& app, const QString& report_path, const QString& url_arg) {
    const QUrl url(url_arg.isEmpty() ? QString::fromLatin1(kDefaultUrl) : url_arg);
    auto say = [](const QString& line) {
        std::fprintf(stdout, "[videotest] %s\n", line.toUtf8().constData());
        std::fflush(stdout);
        LOG_INFO("VideoTest", line);
    };

    const QList<Trial> trials = {
        {QStringLiteral("direct"), false, true},
        {QStringLiteral("relay"), true, true},
        {QStringLiteral("relay, no audio output"), true, false},
    };
    auto results = std::make_shared<QJsonArray>();
    auto all_ok = std::make_shared<bool>(true);
    auto relay_fetched = std::make_shared<bool>(false);
    auto next = std::make_shared<std::function<void(int)>>();

    *next = [&app, url, trials, results, all_ok, relay_fetched, next, say, report_path](int i) {
        if (i >= trials.size()) {
            QJsonObject report{{"ok", *all_ok}, {"stream_fetched", *relay_fetched}, {"url", url.toString()},
                               {"trials", *results},
                               {"version", QCoreApplication::applicationVersion()}};
            const QByteArray json = QJsonDocument(report).toJson(QJsonDocument::Indented);
            if (!report_path.isEmpty()) {
                QFile f(report_path);
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                    f.write(json);
            }
            std::fprintf(stdout, "%s\n", json.constData());
            std::fflush(stdout);
            app.exit(*all_ok ? 0 : *relay_fetched ? 5 : 6);
            return;
        }
        const Trial t = trials.at(i);
        say(QStringLiteral("%1: %2").arg(t.name, url.toString()));

        auto* player = new QMediaPlayer(&app);
        auto* sink = new QVideoSink(player);
        player->setVideoSink(sink);
        if (t.with_audio) {
            auto* audio = new QAudioOutput(player);
            audio->setVolume(0.0f);
            player->setAudioOutput(audio);
        }
        auto r = std::make_shared<QJsonObject>();
        auto frames = std::make_shared<int>(0);
        auto events = std::make_shared<QJsonArray>();
        auto clock = std::make_shared<QElapsedTimer>();
        clock->start();
        auto note = [events, clock, say, name = t.name](const QString& e) {
            events->append(QStringLiteral("%1 ms %2").arg(clock->elapsed()).arg(e));
            say(QStringLiteral("  %1 · %2 ms %3").arg(name).arg(clock->elapsed()).arg(e));
        };

        QObject::connect(sink, &QVideoSink::videoFrameChanged, player, [r, frames, note](const QVideoFrame& f) {
            if (++*frames > 1)
                return;
            QVideoFrame copy = f;
            const QImage img = copy.toImage();
            (*r)["first_frame"] = QJsonObject{
                {"pixel_format", QVideoFrameFormat::pixelFormatToString(f.pixelFormat())},
                {"handle_type", f.handleType() == QVideoFrame::RhiTextureHandle ? "rhi texture" : "memory"},
                {"size", QStringLiteral("%1x%2").arg(f.width()).arg(f.height())},
                {"to_image", img.isNull() ? QStringLiteral("null") : QStringLiteral("%1x%2").arg(img.width()).arg(img.height())},
            };
            note(QStringLiteral("first frame: %1, %2, image %3")
                     .arg(QVideoFrameFormat::pixelFormatToString(f.pixelFormat()))
                     .arg(f.handleType() == QVideoFrame::RhiTextureHandle ? "rhi texture" : "memory")
                     .arg(img.isNull() ? "null" : "ok"));
        });
        QObject::connect(player, &QMediaPlayer::mediaStatusChanged, player,
                         [note](QMediaPlayer::MediaStatus s) { note("status " + QVariant::fromValue(s).toString()); });
        QObject::connect(player, &QMediaPlayer::playbackStateChanged, player,
                         [note](QMediaPlayer::PlaybackState s) { note("state " + QVariant::fromValue(s).toString()); });
        QObject::connect(player, &QMediaPlayer::errorOccurred, player,
                         [note](QMediaPlayer::Error, const QString& e) { note("error " + e); });

        // The relay outlives the player's teardown, as in the tile
        // (VideoPlayerWidget::stop_hls_proxy): the player closing its source
        // may still read from it, on this thread.
        auto relay = std::make_shared<QPointer<services::video::LiveHlsProxy>>();
        auto finished = std::make_shared<bool>(false);
        auto finish = [player, relay, r, frames, events, results, all_ok, next, i, t, say, finished]() {
            if (*finished)
                return;
            *finished = true;
            (*r)["trial"] = t.name;
            (*r)["frames"] = *frames;
            (*r)["position_ms"] = player->position();
            (*r)["error"] = player->errorString();
            (*r)["events"] = *events;
            (*r)["ok"] = *frames > 0;
            if (*frames == 0)
                *all_ok = false;
            say(QStringLiteral("%1: %2 frames, position %3 ms%4")
                    .arg(t.name)
                    .arg(*frames)
                    .arg(player->position())
                    .arg(player->errorString().isEmpty() ? QString() : ", error " + player->errorString()));
            results->append(*r);
            player->stop();
            player->setSource(QUrl());
            player->deleteLater();
            QTimer::singleShot(1500, qApp, [next, i, relay]() {
                if (*relay)
                    (*relay)->deleteLater();
                (*next)(i + 1);
            });
        };

        if (t.via_relay) {
            auto* proxy = new services::video::LiveHlsProxy(qApp);
            *relay = proxy;
            QObject::connect(proxy, &services::video::LiveHlsProxy::ready, player,
                             [player, proxy, note, relay_fetched, finish]() {
                note("relay ready: " + proxy->local_url().toString());
                *relay_fetched = true;
                player->setSource(proxy->local_url());
                player->play();
                QTimer::singleShot(kPlayMs, player, finish);
            });
            QObject::connect(proxy, &services::video::LiveHlsProxy::upstream_error, player,
                             [note](const QString& e) { note("relay error " + e); });
            if (!proxy->start(url))
                note("relay did not start: " + proxy->last_error());
        } else {
            player->setSource(url);
            player->play();
            QTimer::singleShot(kPlayMs, player, finish);
        }
        QTimer::singleShot(2 * kPlayMs, player, finish); // a relay that never got ready
    };

    say(QStringLiteral("backend: QT_MEDIA_BACKEND=%1").arg(qEnvironmentVariable("QT_MEDIA_BACKEND", "(default)")));
    QTimer::singleShot(0, &app, [next]() { (*next)(0); });
    return app.exec();
}

} // namespace finterm::videotest
