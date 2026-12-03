// src/services/audio/FollowDefaultOutput.h
#pragma once

#include "core/logging/Logger.h"

#include <QAudioDevice>
#include <QAudioOutput>
#include <QMediaDevices>
#include <QMediaPlayer>
#include <QObject>
#include <QTimer>

namespace finterm::services::audio {

/// Keeps a QAudioOutput on the system's default speaker, also when that
/// default changes while it plays (a headset connects, the owner picks the
/// display's speaker in the system settings).
///
/// Qt does not do this itself: QAudioOutput(parent) resolves
/// QMediaDevices::defaultAudioOutput() once, in its constructor, and keeps
/// that device (qaudiooutput.cpp, Qt 6.8.3 and 6.10). PulseAudio emits no signal when only
/// the default moves and the device list stays the same, so the default is
/// re-read on a slow timer as well as on audioOutputsChanged. The dashboard
/// TV player does the same with its own picker (VideoPlayerWidget). On macOS
/// Qt listens for the default-device property and emits audioOutputsChanged
/// (qdarwinaudiodevices.mm), so the signal alone moves it there. On PulseAudio the device it
/// is given is named to the sound server (pa_stream_connect_playback), so the
/// server's own per-application memory does not override it.
///
/// The timer runs only while the player plays. Lives as a child of the output
/// it steers, so it goes with it; call after player->setAudioOutput(out).
class FollowDefaultOutput : public QObject {
  public:
    static void attach(QMediaPlayer* player, QAudioOutput* out) {
        if (player && out)
            new FollowDefaultOutput(player, out);
    }

    /// Move `out` to the current system default now. Call it before play() on
    /// an output that may have sat stopped or paused while the default moved:
    /// the PlayingState handler below fires only once the sink is already open.
    static void to_default(QAudioOutput* out) {
        if (!out)
            return;
        const QAudioDevice def = QMediaDevices::defaultAudioOutput();
        if (def.isNull() || def.id() == out->device().id())
            return;
        LOG_INFO("Audio", "Following the system default speaker: " + def.description());
        out->setDevice(def);
    }

  private:
    FollowDefaultOutput(QMediaPlayer* player, QAudioOutput* out) : QObject(out), out_(out) {
        auto* devices = new QMediaDevices(this);
        connect(devices, &QMediaDevices::audioOutputsChanged, this, &FollowDefaultOutput::sync);
        poll_ = new QTimer(this);
        poll_->setInterval(2000);
        connect(poll_, &QTimer::timeout, this, &FollowDefaultOutput::sync);
        connect(player, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState s) {
            if (s == QMediaPlayer::PlayingState) {
                sync(); // the default may have moved while it was stopped
                poll_->start();
            } else {
                poll_->stop();
            }
        });
        sync();
    }

    void sync() { to_default(out_); }

    QAudioOutput* out_;
    QTimer* poll_ = nullptr;
};

} // namespace finterm::services::audio
