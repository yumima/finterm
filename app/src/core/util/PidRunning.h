// src/core/util/PidRunning.h
#pragma once

#include <QtGlobal>

#ifdef Q_OS_WIN
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#else
#    include <csignal>
#    include <sys/types.h>
#endif

namespace finterm::util {

/// True while the process `pid` exists (has not exited). Windows: a handle
/// that can wait on it, not yet signalled; elsewhere: kill(pid, 0).
inline bool pid_running(qint64 pid) {
    if (pid <= 0)
        return false;
#ifdef Q_OS_WIN
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
    if (!h)
        return false;
    const bool running = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return running;
#else
    return ::kill(pid_t(pid), 0) == 0;
#endif
}

} // namespace finterm::util
