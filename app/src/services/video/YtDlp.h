// src/services/video/YtDlp.h
#pragma once
#include "core/config/AppPaths.h"
#include "python/PythonSetupManager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

namespace finterm::services::video {

/// The yt-dlp finterm's Python environment installs (requirements-numpy2.txt)
/// — the one Settings › Python Env upgrades.
inline QString ytdlp_venv_program() {
#ifdef _WIN32
    return finterm::AppPaths::root() + "/venv-numpy2/Scripts/yt-dlp.exe";
#else
    return finterm::AppPaths::root() + "/venv-numpy2/bin/yt-dlp";
#endif
}

/// The yt-dlp to run: a copy next to the binary (a build may put one there),
/// else the one finterm's own Python environment installs (requirements-
/// numpy2.txt — what a release relies on), else one on PATH; empty if none
/// exists. Shared by the dashboard video player and the earnings-call audio
/// player.
inline QString ytdlp_program() {
#ifdef _WIN32
    const QString exe_name = "yt-dlp.exe";
#else
    const QString exe_name = "yt-dlp";
#endif
    const QString exe_dir = QCoreApplication::applicationDirPath();
    for (const QString& candidate : {QDir(exe_dir).filePath(exe_name), QDir(exe_dir).filePath("tools/" + exe_name),
                                     QDir(exe_dir).filePath("bin/" + exe_name),
                                     QDir(exe_dir).filePath("../tools/" + exe_name)}) {
        if (QFileInfo::exists(candidate))
            return QDir::cleanPath(candidate);
    }
    const QString in_venv = ytdlp_venv_program();
    if (QFileInfo::exists(in_venv))
        return QDir::cleanPath(in_venv);
    return QStandardPaths::findExecutable("yt-dlp");
}

/// Why there is no yt-dlp, said to the user. While Python setup runs it is on
/// its way: an update that adds it to requirements-numpy2.txt syncs the
/// packages in the background for minutes after the app is up (4.2.3: 6½
/// minutes), and "Install Missing" then sent people to fix what was
/// already being fixed.
inline QString ytdlp_missing_message() {
    if (finterm::python::PythonSetupManager::instance().installing_numpy2())
        return QStringLiteral("yt-dlp is still being installed (Python setup is running) — try again in a few "
                              "minutes.");
    return QStringLiteral("yt-dlp is missing: Settings › Python Env › Install Missing adds it (or install yt-dlp on "
                          "your PATH).");
}

/// The arguments for resolving `url` to a direct stream URL (`-g`) with the
/// format chain `format`. One place for the flags both players depend on:
///   --js-runtimes node: yt-dlp 2025+ needs a JS runtime for YouTube.
///   player_client=default,mweb,android_vr: since late 2026 yt-dlp's default
///   clients return a live stream as separate video-only and audio-only HLS
///   formats (the visionos client) — no format with both, so every `best`
///   term failed: "Requested format is not available" (Bloomberg live,
///   2026-11-28, yt-dlp 2026.08.19 and 2026.11.23, with and without a JS
///   runtime). The players take one URL, so they need a muxed one: mweb and
///   android_vr still return the muxed live HLS formats 91–96, and need no JS
///   runtime. `default` first keeps yt-dlp's own clients for everything else.
inline QStringList ytdlp_resolve_args(const QString& format, const QString& url) {
    return {"-f",
            format,
            "--no-playlist",
            "--quiet",
            "--js-runtimes",
            "node",
            "--extractor-args",
            "youtube:player_client=default,mweb,android_vr",
            "-g",
            url};
}

/// What to add to a failed resolve's message when the yt-dlp in use is
/// finterm's own (the one Settings › Python Env upgrades): said as a
/// possibility — the error itself says what happened — and "" otherwise.
inline QString ytdlp_update_hint() {
    if (QDir::cleanPath(ytdlp_program()) != QDir::cleanPath(ytdlp_venv_program()))
        return {};
    return QStringLiteral("If this keeps happening, YouTube may have changed: update yt-dlp in Settings › Python Env "
                          "› Upgrade.");
}

/// Answers that mean the stream isn't on yet (or no more), not a failure.
inline bool ytdlp_not_live(const QString& err) {
    for (const char* sign : {"will begin in", "not currently live", "is offline", "not live", "Premieres in",
                             "live event will begin"})
        if (err.contains(QLatin1String(sign), Qt::CaseInsensitive))
            return true;
    return false;
}

/// The line(s) of yt-dlp's stderr that say why it failed. Its stderr opens
/// with boilerplate — a version-age nag, an update hint, a JS-runtime notice —
/// and the actual ERROR is underneath; warnings only as a fallback.
inline QString ytdlp_error(const QByteArray& stderr_bytes) {
    const QStringList lines = QString::fromUtf8(stderr_bytes).split(QLatin1Char('\n'));
    QStringList errors, warnings;
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith(QLatin1String("ERROR"), Qt::CaseInsensitive)) {
            errors << line;
        } else if (line.startsWith(QLatin1String("WARNING"), Qt::CaseInsensitive)) {
            if (!line.contains(QLatin1String("is older than"), Qt::CaseInsensitive) &&
                !line.contains(QLatin1String("To suppress this warning"), Qt::CaseInsensitive))
                warnings << line;
        } else if (errors.isEmpty() && warnings.isEmpty()) {
            warnings << line; // continuation of an unlabelled traceback / usage message
        }
    }
    const QStringList& pick = !errors.isEmpty() ? errors : warnings;
    return pick.isEmpty() ? QString() : pick.join(QLatin1String(" · "));
}

} // namespace finterm::services::video
