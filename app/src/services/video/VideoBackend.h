// src/services/video/VideoBackend.h
#pragma once

#include <QLibrary>
#include <QString>

namespace finterm::services::video {

/// Why the native (QMediaPlayer) video path cannot play anything at all — as
/// opposed to a stream that failed, which the player's reconnect logic owns.
enum class NativeVideoUnavailable {
    None,                   ///< a backend loaded; playback can be attempted
    MediaFoundationMissing, ///< Windows without Media Foundation (N/KN editions)
    NoBackend,              ///< no Qt Multimedia backend loaded, cause unknown
};

/// Qt 6.8's stock Windows multimedia backends — ffmpegmediaplugin.dll and
/// windowsmediaplugin.dll — import MF.dll, MFPlat.dll and MFReadWrite.dll at
/// load time. Windows N and KN editions ship without Media Foundation unless
/// the Media Feature Pack is added, so there neither stock plugin loads,
/// QMediaPlayer::isAvailable() is false, and no frame is ever decoded.
/// Measured 2026-11-29 on Windows 11 Pro N: "No QtMultimedia backends found",
/// then the stream watchdog spent five reconnects on a player that could
/// never show a picture. finterm ships its own ffmpegmediaplugin.dll that
/// loads MF only on use (app/qt-plugins/ffmpeg), so this now names the cause
/// only when that plugin is missing. Always true off Windows.
inline bool media_foundation_present() {
#ifdef _WIN32
    QLibrary mfplat(QStringLiteral("mfplat"));
    const bool ok = mfplat.load();
    if (ok)
        mfplat.unload();
    return ok;
#else
    return true;
#endif
}

/// Pure classification, so it can be tested without the machine's DLLs.
inline NativeVideoUnavailable classify_native_video(bool backend_available, bool media_foundation) {
    if (backend_available)
        return NativeVideoUnavailable::None;
    return media_foundation ? NativeVideoUnavailable::NoBackend : NativeVideoUnavailable::MediaFoundationMissing;
}

/// What to tell the user — a cause they can act on, never "reconnecting".
/// Rich text: the Windows case carries a link that opens Optional features.
inline QString native_video_unavailable_message(NativeVideoUnavailable why) {
    switch (why) {
        case NativeVideoUnavailable::None:
            return {};
        case NativeVideoUnavailable::MediaFoundationMissing:
            return QStringLiteral("Video can't play: this Windows edition has no Media Foundation. "
                                  "<a href=\"ms-settings:optionalfeatures\">Add the Media Feature Pack</a> "
                                  "(Settings › System › Optional features), then restart finterm.");
        case NativeVideoUnavailable::NoBackend:
#if defined(Q_OS_LINUX)
            // A distro-packaged Qt brings its backends as separate packages;
            // the AppImage carries its own.
            return QStringLiteral("Video can't play: no Qt Multimedia backend could be loaded. Install your "
                                  "distribution's Qt 6 Multimedia FFmpeg plugin (or use the finterm AppImage, "
                                  "which carries its own).");
#else
            return QStringLiteral("Video can't play: no Qt Multimedia backend could be loaded. "
                                  "Reinstalling finterm restores its multimedia plugins.");
#endif
    }
    return {};
}

} // namespace finterm::services::video
