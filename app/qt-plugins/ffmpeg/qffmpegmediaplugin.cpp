// Qt 6.8's FFmpeg multimedia plugin, relinked so Media Foundation is loaded
// on first use instead of at load time. Only Qt's webcam code calls MF;
// playback decodes through FFmpeg. With MF hard-imported, Windows N/KN
// (no Media Foundation) cannot load the plugin and nothing plays at all.
#include <QtMultimedia/private/qplatformmediaplugin_p.h>
#include <QtFFmpegMediaPluginImpl/private/qffmpegmediaintegration_p.h>

#include <windows.h>
#include <delayimp.h>

QT_BEGIN_NAMESPACE

class QFFmpegMediaPlugin : public QPlatformMediaPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformMediaPlugin_iid FILE "ffmpeg.json")

public:
    QPlatformMediaIntegration *create(const QString &name) override
    {
        if (name == u"ffmpeg")
            return new QFFmpegMediaIntegration;
        return nullptr;
    }
};

QT_END_NAMESPACE

// ── Media Foundation missing: fail the call, not the process ─────────────────
// Every MF entry point the plugin uses (MFCreateAttributes, MFEnumDeviceSources,
// MFCreateDeviceSource, MFCreateSourceReaderFromMediaSource,
// MFGetStrideForBitmapInfoHeader) returns an HRESULT, and Qt checks it. When
// the DLL is absent, the delay-load helper would raise an SEH exception; this
// hook answers with a function that returns E_NOTIMPL, so the camera list is
// simply empty. Extra arguments are harmless: the x64/ARM64 ABIs are
// caller-cleaned.
extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {
HRESULT WINAPI media_foundation_unavailable() { return E_NOTIMPL; }

bool is_media_foundation(const char *dll)
{
    return dll && (_stricmp(dll, "MF.dll") == 0 || _stricmp(dll, "MFPlat.dll") == 0
                   || _stricmp(dll, "MFReadWrite.dll") == 0);
}

FARPROC WINAPI on_delay_load_failure(unsigned notify, PDelayLoadInfo info)
{
    if (!info || !is_media_foundation(info->szDll))
        return nullptr; // not ours: the default (an exception) stands
    if (notify == dliFailLoadLib) // a module that has none of MF's exports,
        return reinterpret_cast<FARPROC>(&__ImageBase); // so each lookup lands below
    if (notify == dliFailGetProc)
        return reinterpret_cast<FARPROC>(&media_foundation_unavailable);
    return nullptr;
}
} // namespace

extern "C" const PfnDliHook __pfnDliFailureHook2 = on_delay_load_failure;

#include "qffmpegmediaplugin.moc"
