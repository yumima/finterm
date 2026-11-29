// src/core/util/HostCpu.cpp
#include "core/util/HostCpu.h"

#include <QSysInfo>

#ifdef Q_OS_MACOS
#    include <sys/sysctl.h>
#    include <sys/types.h>
#endif

namespace finterm::util {

QString host_cpu_architecture() {
#ifdef Q_OS_MACOS
    // 1 on Apple Silicon, also inside Rosetta; absent on an Intel Mac.
    int arm64 = 0;
    size_t size = sizeof(arm64);
    if (sysctlbyname("hw.optional.arm64", &arm64, &size, nullptr, 0) == 0 && arm64 == 1)
        return QStringLiteral("arm64");
    return QStringLiteral("x86_64");
#else
    // Linux: the kernel's machine name. Windows: GetNativeSystemInfo, which
    // tells an x64 program emulated on an ARM PC "x64" — the build it can
    // run, and the only Windows build published.
    const QString arch = QSysInfo::currentCpuArchitecture();
    if (arch == QLatin1String("aarch64"))
        return QStringLiteral("arm64");
    return arch;
#endif
}

QString host_cpu_label() {
#ifdef Q_OS_MACOS
    return host_cpu_architecture() == QLatin1String("arm64") ? QStringLiteral("Apple Silicon") : QStringLiteral("Intel");
#else
    return host_cpu_architecture();
#endif
}

} // namespace finterm::util
