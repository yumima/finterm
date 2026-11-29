// src/core/util/HostCpu.h
#pragma once

#include <QString>

namespace finterm::util {

/// The computer's own processor, as "arm64" or "x86_64" (or what
/// QSysInfo::currentCpuArchitecture() says elsewhere). On a Mac it is the
/// hardware, not this process: a process run under Rosetta 2 is told
/// "x86_64" by uname, and with it QSysInfo, so macOS asks the kernel
/// (hw.optional.arm64, which Rosetta does not hide).
/// What is downloaded for this computer (the Python runtime, its packages,
/// an update) follows this, so it runs natively whichever way finterm was
/// started.
QString host_cpu_architecture();

/// "Apple Silicon" / "Intel" on macOS; elsewhere the architecture itself.
QString host_cpu_label();

} // namespace finterm::util
