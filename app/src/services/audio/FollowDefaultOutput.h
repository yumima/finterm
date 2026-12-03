// src/services/audio/FollowDefaultOutput.h
#pragma once

#include "core/logging/Logger.h"

#include <QAudioDevice>
#include <QAudioOutput>
#include <QMediaDevices>
#include <QMediaPlayer>
#include <QObject>
#include <QPointer>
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
/// (qdarwinaudiodevices.mm), so the signal alone moves it there.
///
/// The timer runs only while the player plays. Lives as a child of the output
/// it steers, so it goes with it; call after player->setAudioOutput(out).
class FollowDefaultOutput : public QObject {
  public:
    static void attach(QMediaPlayer* player, QAudioOutput* out) {
        if (player && out)
            new FollowDefaultOutput(player, out);
    }

  private:
    FollowDefaultOutput(QMediaPlayer* player, QAudioOutput* out) : QObject(out), player_(player), out_(out) {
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

    void sync() {
        const QAudioDevice def = QMediaDevices::defaultAudioOutput();
        if (def.isNull() || def.id() == out_->device().id())
            return;
        LOG_INFO("Audio", "Following the system default speaker: " + def.description());
        out_->setDevice(def);
        // As the TV player does: the FFmpeg backend can drop its output across
        // a source swap; re-attaching is a no-op when it is still attached.
        if (player_)
            player_->setAudioOutput(out_);
    }

    QPointer<QMediaPlayer> player_;
    QAudioOutput* out_;
    QTimer* poll_ = nullptr;
};

} // namespace finterm::services::audio
