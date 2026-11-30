// src/python/PythonSetupManager.cpp
//
// UV-first Python setup: download one binary, UV does the rest.
// Parallel venv creation + package installation.
#include "python/PythonSetupManager.h"

#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "core/util/AppLifecycle.h"
#include "core/util/HostCpu.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QHash>
#include <QMetaObject>
#include <QMutexLocker>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStorageInfo>
#include <QSysInfo>
#include <QThread>
#include <QtConcurrent>

#include <algorithm>
#include <atomic>
#include <chrono>

#ifdef Q_OS_UNIX
#    include <csignal>
#    include <unistd.h>
#endif

namespace finterm::python {

// A whole run_setup() gets kSetupBudget, not each command: every command
// waits at most for what is left of it. One command was bounded (30 min), but
// a run is many — the one-by-one pass alone is ~40 — so a uv that never
// finished (a lock held elsewhere, a stalled mirror) kept the setup, and the
// status bar's INSTALLING PYTHON PACKAGES…, going for hours. Past the budget
// the commands fail at once, the run fails, setup_complete is sent and the
// next start tries again. 0 = no run going (no limit).
namespace {
using SetupClock = std::chrono::steady_clock;
constexpr auto kSetupBudget = std::chrono::minutes(60);
std::atomic<SetupClock::rep> g_setup_deadline{0};

void start_setup_budget() {
    const auto d = (SetupClock::now() + kSetupBudget).time_since_epoch().count();
    // A second run gets its own hour; never shorten the first one's.
    auto cur = g_setup_deadline.load();
    while (cur < d && !g_setup_deadline.compare_exchange_weak(cur, d)) {
    }
}

/// Milliseconds a command may still take: 30 min at most, less near the end
/// of the budget, 0 once it's spent.
int command_timeout_ms() {
    constexpr int kCommandMax = 30 * 60 * 1000;
    const auto deadline = g_setup_deadline.load();
    if (deadline == 0)
        return kCommandMax;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(SetupClock::duration(deadline) -
                                                                            SetupClock::now().time_since_epoch())
                          .count();
    return static_cast<int>(std::clamp<long long>(left, 0, kCommandMax));
}

// Set by stop() (finterm quitting): see PythonSetupManager::stop.
std::atomic<bool> g_stopping{false};

/// Before every start of a setup process: no console window (Windows), and
/// what it starts in turn (uv's bytecode-compile workers, a build backend)
/// ends with it — its own process group, which wait_for kills as a whole
/// (POSIX), or the app's kill-on-close job, which ends them as finterm exits
/// (Windows).
void prepare(QProcess& proc) {
#ifdef Q_OS_WIN
    proc.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* cpa) {
        cpa->flags |= 0x08000000; // CREATE_NO_WINDOW
    });
    lifecycle::bind_to_app(&proc);
#else
    proc.setChildProcessModifier([]() { ::setpgid(0, 0); });
#endif
}

/// Unstoppable: a step that must not be left half done (see the xgboost swap).
enum class Stop { Stoppable, Unstoppable };

/// QProcess::waitForFinished(timeout_ms), but over at once when setup is
/// stopping (unless `stop` says otherwise): false when `proc` did not start
/// or finish in time, or setup stopped. A process still running then is
/// ended with what it started (see prepare) and reaped — no zombie, no uv
/// lock left held.
bool wait_for(QProcess& proc, int timeout_ms, Stop stop = Stop::Stoppable) {
    const QDeadlineTimer deadline(timeout_ms);
    while (stop == Stop::Unstoppable || !g_stopping.load()) {
        if (proc.waitForFinished(static_cast<int>(std::min<qint64>(deadline.remainingTime(), 200))))
            return true;
        if (proc.state() == QProcess::NotRunning || deadline.hasExpired())
            break;
    }
    if (proc.state() != QProcess::NotRunning) {
#ifdef Q_OS_UNIX
        ::kill(-static_cast<pid_t>(proc.processId()), SIGKILL); // its group (prepare)
#endif
        proc.kill();
        proc.waitForFinished(5000);
    }
    return false;
}
} // namespace

// At most this many packages that failed one by one are tried again.
static constexpr int kRetryAtMost = 5;
// A venv's marker when it is installed but for a few packages: never equal
// to a lock's hash, so the venv is "to be synced", not "ready" and not "new".
static constexpr const char* kIncompleteMarker = "incomplete";

// ─────────────────────────────────────────────────────────────────────────────
// Singleton
// ─────────────────────────────────────────────────────────────────────────────

PythonSetupManager& PythonSetupManager::instance() {
    static PythonSetupManager s;
    return s;
}

PythonSetupManager::PythonSetupManager(QObject* parent) : QObject(parent) {
    // Every run_setup() path ends in setup_complete (success or fail()).
    connect(this, &PythonSetupManager::setup_complete, this, [this](bool, const QString&) {
        if (runs_.load() > 0 && --runs_ == 0)
            g_setup_deadline = 0; // no run going: no limit
    });
}

// ─────────────────────────────────────────────────────────────────────────────
// Install directory — the data root (AppPaths::root)
// ─────────────────────────────────────────────────────────────────────────────

QString PythonSetupManager::install_dir() const {
    return finterm::AppPaths::root();
}

// ─────────────────────────────────────────────────────────────────────────────
// Paths
// ─────────────────────────────────────────────────────────────────────────────

QString PythonSetupManager::uv_path() const {
#ifdef _WIN32
    return install_dir() + "/uv/uv.exe";
#else
    return install_dir() + "/uv/uv";
#endif
}

QString PythonSetupManager::base_python_path() const {
    // Guard: this function may block up to 10s — must not be called from the UI thread.
    // Acceptable call sites: main() before exec(), background threads, QtConcurrent::run().
    Q_ASSERT(QCoreApplication::instance() == nullptr ||
             QThread::currentThread() != QCoreApplication::instance()->thread());

    // Return cached result if already resolved this session.
    if (!cached_python_path_.isEmpty())
        return cached_python_path_;

    // Resolve via `uv python find` — spawns a process, so we only do this once.
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("UV_PYTHON_INSTALL_DIR", install_dir() + "/python");
    proc.setProcessEnvironment(env);
    prepare(proc);
    proc.start(uv_path(), {"python", "find", kPythonVersion});
    if (wait_for(proc, 10000) && proc.exitCode() == 0) {
        cached_python_path_ = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        return cached_python_path_;
    }

    // Fallback: scan known install directory for the cpython-3.12 subdirectory.
#ifdef _WIN32
    QDir py_dir(install_dir() + "/python");
    auto entries = py_dir.entryList({"cpython-3.12*"}, QDir::Dirs);
    if (!entries.isEmpty()) {
        cached_python_path_ = py_dir.filePath(entries.first() + "/python.exe");
        return cached_python_path_;
    }
#else
    QDir py_dir(install_dir() + "/python");
    auto entries = py_dir.entryList({"cpython-3.12*"}, QDir::Dirs);
    if (!entries.isEmpty()) {
        cached_python_path_ = py_dir.filePath(entries.first() + "/bin/python3");
        return cached_python_path_;
    }
#endif
    return {};
}

QString PythonSetupManager::python_path(const QString& venv_name) const {
#ifdef _WIN32
    return install_dir() + "/" + venv_name + "/Scripts/python.exe";
#else
    return install_dir() + "/" + venv_name + "/bin/python3";
#endif
}

QString PythonSetupManager::openmp_dir(const QString& venv_name) const {
#ifdef Q_OS_MACOS
    const QString version = QString::fromLatin1(kPythonVersion).section(QLatin1Char('.'), 0, 1);
    const QString site = install_dir() + "/" + venv_name + "/lib/python" + version + "/site-packages";
    for (const QString& dir : {site + "/torch/lib", site + "/sklearn/.dylibs"})
        if (QFileInfo::exists(dir + "/libomp.dylib"))
            return dir;
#else
    Q_UNUSED(venv_name);
#endif
    return {};
}

void PythonSetupManager::openmp_environment(QProcessEnvironment& env, const QString& venv_name) const {
#ifdef Q_OS_MACOS
    // Whatever finterm set for another venv goes first (its OpenMP must
    // not load beside this one's); a path the user set stays.
    QStringList paths = env.value(QStringLiteral("DYLD_LIBRARY_PATH")).split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const QString& v : {QStringLiteral("venv-numpy1"), QStringLiteral("venv-numpy2")})
        paths.removeAll(openmp_dir(v));
    if (const QString dir = openmp_dir(venv_name); !dir.isEmpty())
        paths.prepend(dir);
    if (paths.isEmpty())
        env.remove(QStringLiteral("DYLD_LIBRARY_PATH"));
    else
        env.insert(QStringLiteral("DYLD_LIBRARY_PATH"), paths.join(QLatin1Char(':')));
#else
    Q_UNUSED(env);
    Q_UNUSED(venv_name);
#endif
}

// Shared UV env — applied to every `uv` invocation so download/install behaviour
// is consistent across platforms. See header for per-var rationale.
//
// Concurrency is clamped on both ends so the same defaults are safe on a 2-core
// / 4 GB netbook and a 32-core workstation:
//   - installs:  floor 2  (so single-core CPUs still parallelise I/O), ceiling 8
//                (more workers don't help — install is disk-bound — but they
//                 do consume RAM unpacking torch/catboost wheels in parallel).
//   - downloads: ceiling 8 too. UV's own default is 50; capping prevents a
//                slow / metered connection on a low-end machine from opening
//                dozens of TLS sockets at once.
QStringList PythonSetupManager::uv_env_extra() const {
    const QString root = install_dir();
    const int cores = QThread::idealThreadCount();
    const int installs = std::clamp(cores, 2, 8);
    const int downloads = std::clamp(cores * 2, 4, 8);
    return {
        "UV_PYTHON_INSTALL_DIR=" + root + "/python",
        "UV_CACHE_DIR=" + root + "/uv-cache",
        "UV_LINK_MODE=hardlink",
        "UV_COMPILE_BYTECODE=1",
        "UV_CONCURRENT_DOWNLOADS=" + QString::number(downloads),
        "UV_CONCURRENT_INSTALLS=" + QString::number(installs),
        "UV_HTTP_TIMEOUT=120",
    };
}

// ─────────────────────────────────────────────────────────────────────────────
// Marker / hash helpers
//
// The .packages_installed marker now stores the SHA-256 hex of the requirements
// file that was used for the last *successful* install.  A venv is "ready" only
// when this hash matches the current requirements file on disk.
//
// Old installs wrote "ok\n" — that never matches a 64-char hex string, so the
// first launch after updating to this code transparently migrates via the slow
// path (uv pip list check), then writes the real hash.
// ─────────────────────────────────────────────────────────────────────────────

static QString sentinel_path_for(const QString& install_dir) {
    return install_dir + "/.setup_complete";
}

static QString packages_marker_for(const QString& install_dir, const QString& venv_name) {
    return install_dir + "/" + venv_name + "/.packages_installed";
}

QString PythonSetupManager::read_marker_hash(const QString& venv_name) const {
    QFile f(packages_marker_for(install_dir(), venv_name));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).trimmed();
}

void PythonSetupManager::write_marker_hash(const QString& venv_name, const QString& req_hash) const {
    if (req_hash.isEmpty())
        return;
    QFile f(packages_marker_for(install_dir(), venv_name));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write((req_hash + "\n").toUtf8());
}

// ─────────────────────────────────────────────────────────────────────────────
// verify_packages_installed — slow-path cross-check via `uv pip list`
//
// Reads every package name from requirements_file, then asks UV what is
// actually installed in the venv.  Returns true only if every required package
// is present.  This runs on first launch, after marker deletion, or after a
// partial install — never on the fast path.
// ─────────────────────────────────────────────────────────────────────────────

bool PythonSetupManager::verify_packages_installed(const QString& venv_name, const QString& requirements_file) const {
    QString req_path = find_requirements_file(requirements_file);
    if (req_path.isEmpty()) {
        LOG_WARN("PythonSetup",
                 QString("[%1] verify: requirements file not found: %2").arg(venv_name, requirements_file));
        return false;
    }

    QStringList expected = read_packages_from_file(req_path);
    if (expected.isEmpty())
        return false;

    // Run `uv pip list --python <venv_python>` — output is "name   version" per line.
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("UV_PYTHON_INSTALL_DIR", install_dir() + "/python");
    proc.setProcessEnvironment(env);
    prepare(proc);
    proc.start(uv_path(), {"pip", "list", "--python", python_path(venv_name)});
    // 90s — generous headroom for large venvs (300+ packages) on slow disks or
    // when Windows Defender is scanning the venv directory.  A false 30s timeout
    // previously marked a correctly-installed venv as broken, forcing a full reinstall.
    if (!wait_for(proc, 90000) || proc.exitCode() != 0) {
        LOG_WARN("PythonSetup", QString("[%1] verify: uv pip list failed or timed out").arg(venv_name));
        return false;
    }

    // Build a normalised set of installed package names.
    // PEP 503: canonical name = lowercase, replace [-_.] with a single '-'.
    // We normalise both sides to lowercase + replace '-'/'.' with '_' for
    // a simple consistent comparison.
    auto normalise = [](const QString& name) -> QString {
        QString n = name.toLower();
        n.replace('-', '_');
        n.replace('.', '_');
        return n;
    };

    QHash<QString, QString> installed; // name → version
    const QString output = QString::fromUtf8(proc.readAllStandardOutput());
    for (const QString& line : output.split('\n', Qt::SkipEmptyParts)) {
        const QStringList cols = line.split(' ', Qt::SkipEmptyParts);
        if (!cols.value(0).isEmpty())
            installed.insert(normalise(cols.value(0)), cols.value(1));
    }
    // From a lock, the version is part of it: a venv with every package at
    // other versions (made from the loose requirements) is not the lock's.
    const bool exact = req_path.endsWith(QLatin1String(".lock"));

    // Check each required package.  Strip version specifiers and extras before
    // comparing: "numpy>=1.26,<2.0" → "numpy", "scikit-learn>=1.4" → "scikit_learn".
    static const QRegularExpression kVersionRe(R"([><=!~\s\[].*)");
    QStringList missing;
    for (const QString& pkg : expected) {
        QString base = pkg;
        base.remove(kVersionRe);
        base = normalise(base.trimmed());
        if (base.isEmpty())
            continue;
        if (!installed.contains(base)) {
            missing << base;
        } else if (exact && pkg.contains(QLatin1String("=="))) {
            const QString want = pkg.section(QLatin1String("=="), 1).section(QLatin1Char(';'), 0, 0).trimmed();
            if (installed.value(base) != want)
                missing << base + " " + installed.value(base) + " (the lock has " + want + ")";
        }
    }

    if (!missing.isEmpty()) {
        LOG_WARN("PythonSetup", QString("[%1] verify: %2 package(s) missing: %3")
                                    .arg(venv_name)
                                    .arg(missing.size())
                                    .arg(missing.join(", ").left(400)));
        return false;
    }

    LOG_INFO("PythonSetup",
             QString("[%1] verify: all %2 required packages present").arg(venv_name).arg(expected.size()));
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// check_status (fast, synchronous)
// ─────────────────────────────────────────────────────────────────────────────

SetupStatus PythonSetupManager::check_status() const {
    SetupStatus status;
    status.install_dir = install_dir();

    LOG_INFO("PythonSetup", "=== check_status BEGIN === install_dir: " + status.install_dir);

    // ── File-existence checks (always fast) ───────────────────────────────────
    status.uv_installed = QFileInfo::exists(uv_path());
    status.venv_numpy1_created = QFileInfo::exists(python_path("venv-numpy1"));
    status.venv_numpy2_created = QFileInfo::exists(python_path("venv-numpy2"));

    LOG_INFO("PythonSetup", QString("Existence: uv=%1 (%2)  venv1_python=%3 (%4)  venv2_python=%5 (%6)")
                                .arg(status.uv_installed ? "YES" : "NO", uv_path())
                                .arg(status.venv_numpy1_created ? "YES" : "NO", python_path("venv-numpy1"))
                                .arg(status.venv_numpy2_created ? "YES" : "NO", python_path("venv-numpy2")));

    // ── Compute current requirements hashes ───────────────────────────────────
    // If a file is not found the hash is empty — treated as "not current",
    // which forces reinstall (correct) rather than silently skipping.
    const QString spec1 = package_spec("venv-numpy1");
    const QString spec2 = package_spec("venv-numpy2");
    const QString req_hash1 = compute_requirements_hash(spec1);
    const QString req_hash2 = compute_requirements_hash(spec2);

    LOG_INFO("PythonSetup", QString("Requirements hashes — numpy1: %1  numpy2: %2")
                                .arg(req_hash1.isEmpty() ? "(file not found)" : req_hash1.left(16) + "...")
                                .arg(req_hash2.isEmpty() ? "(file not found)" : req_hash2.left(16) + "..."));

    if (req_hash1.isEmpty())
        LOG_WARN("PythonSetup", spec1 + " NOT FOUND — find_requirements_file() returned empty. "
                                        "Check that resources/ folder is deployed beside the exe.");
    if (req_hash2.isEmpty())
        LOG_WARN("PythonSetup", spec2 + " NOT FOUND — find_requirements_file() returned empty. "
                                        "Check that resources/ folder is deployed beside the exe.");

    // A venv is "ready" only when its marker content equals the current hash.
    // Empty stored hash  → old "ok\n" marker or absent file → not current.
    // Empty req hash     → requirements file missing → not current (will fail at install).
    const QString stored1 = read_marker_hash("venv-numpy1");
    const QString stored2 = read_marker_hash("venv-numpy2");
    const bool pkg1_current = !req_hash1.isEmpty() && (stored1 == req_hash1);
    const bool pkg2_current = !req_hash2.isEmpty() && (stored2 == req_hash2);

    LOG_INFO("PythonSetup",
             QString("Markers — venv1 stored: %1  venv2 stored: %2  venv1_current: %3  venv2_current: %4")
                 .arg(stored1.isEmpty() ? "(absent)" : stored1.left(16) + "...")
                 .arg(stored2.isEmpty() ? "(absent)" : stored2.left(16) + "...")
                 .arg(pkg1_current ? "YES" : "NO")
                 .arg(pkg2_current ? "YES" : "NO"));

    status.venv_numpy1_ready = status.venv_numpy1_created && pkg1_current;
    status.venv_numpy2_ready = status.venv_numpy2_created && pkg2_current;

    const bool sentinel_exists = QFileInfo::exists(sentinel_path_for(install_dir()));
    LOG_INFO("PythonSetup",
             QString("Sentinel: %1 (%2)").arg(sentinel_exists ? "EXISTS" : "ABSENT", sentinel_path_for(install_dir())));

    // ── Fast path: sentinel + UV + both markers current ───────────────────────
    if (sentinel_exists && status.uv_installed && status.venv_numpy1_ready && status.venv_numpy2_ready) {
        status.python_installed = true;
        status.needs_setup = false;
        LOG_INFO("PythonSetup", "Fast-path OK — sentinel + both hash-markers current → needs_setup=false");
        return status;
    }

    // ── Package-sync sub-case: infra present but ≥1 venv hash is stale ────────
    // This sub-case is ONLY for a hash mismatch (requirements file updated after
    // a successful install).  A missing marker (stored1/stored2 empty) means the
    // packages were never installed at all — that is needs_setup=true, not sync.
    //
    // Guard: skip this sub-case if either venv has an empty marker AND its venv
    // directory exists — that indicates an incomplete/empty venv that needs a
    // full package install, not just a background sync.
    const bool venv1_marker_absent = stored1.isEmpty();
    const bool venv2_marker_absent = stored2.isEmpty();
    const bool venv1_needs_full_install = status.venv_numpy1_created && venv1_marker_absent;
    const bool venv2_needs_full_install = status.venv_numpy2_created && venv2_marker_absent;

    if (sentinel_exists && status.uv_installed && status.venv_numpy1_created && status.venv_numpy2_created &&
        !venv1_needs_full_install && !venv2_needs_full_install) {
        // Verify Python is present (cheap — just check the exe path).
        QString py = base_python_path();
        LOG_INFO("PythonSetup", QString("Sync-check: base python = %1  exists = %2")
                                    .arg(py.isEmpty() ? "(not found)" : py)
                                    .arg(QFileInfo::exists(py) ? "YES" : "NO"));
        if (!py.isEmpty() && QFileInfo::exists(py)) {
            status.python_installed = true;
            if (!pkg1_current || !pkg2_current) {
                status.needs_setup = false;
                status.needs_package_sync = true;
                LOG_INFO("PythonSetup", QString("Package-sync path: infra OK, hash stale — needs_sync=true "
                                                "(venv1_current=%1 venv2_current=%2)")
                                            .arg(pkg1_current ? "YES" : "NO")
                                            .arg(pkg2_current ? "YES" : "NO"));
                return status;
            }
        }
    } else if (venv1_needs_full_install || venv2_needs_full_install) {
        LOG_WARN("PythonSetup",
                 QString("Skipping sync sub-case — venv(s) have empty markers (packages never installed): "
                         "venv1_needs_full=%1  venv2_needs_full=%2")
                     .arg(venv1_needs_full_install ? "YES" : "NO")
                     .arg(venv2_needs_full_install ? "YES" : "NO"));
    }

    // ── Slow path: first run or broken install ────────────────────────────────
    LOG_INFO("PythonSetup", "Slow path: running full status check (sentinel/markers absent or stale)");

    // Check Python is working (blocking — only runs on first launch or after
    // partial install when no window is visible yet).
    if (status.uv_installed) {
        QString py = base_python_path();
        LOG_INFO("PythonSetup", QString("Python check: path=%1  exists=%2")
                                    .arg(py.isEmpty() ? "(not found)" : py)
                                    .arg(py.isEmpty() ? "N/A" : (QFileInfo::exists(py) ? "YES" : "NO")));
        if (!py.isEmpty() && QFileInfo::exists(py)) {
            QProcess proc;
            prepare(proc);
            proc.start(py, {"--version"});
            if (wait_for(proc, 5000) && proc.exitCode() == 0) {
                status.python_installed = true;
                status.python_version = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
                LOG_INFO("PythonSetup", "Python OK: " + status.python_version);
            } else {
                LOG_WARN("PythonSetup", QString("Python --version failed: exit=%1 stderr=%2")
                                            .arg(proc.exitCode())
                                            .arg(QString::fromUtf8(proc.readAllStandardError()).left(300)));
            }
        } else {
            LOG_WARN("PythonSetup", "Python not installed yet (UV present but python path missing)");
        }
    } else {
        LOG_WARN("PythonSetup", "UV not installed — skipping Python check");
    }

    // ── Slow-path package verification ────────────────────────────────────────
    // The marker is absent OR stale (hash mismatch).  Run `uv pip list` to
    // check whether every required package is actually present.  This covers:
    //   - First launch after updating the app (old "ok\n" marker)
    //   - Manual marker deletion
    //   - Partial install that failed to write the marker
    // If verification passes we write the current hash marker so future launches
    // use the fast path.  If it fails we leave needs_setup=true → full install.
    if (status.venv_numpy1_created && !pkg1_current) {
        LOG_INFO("PythonSetup", "venv-numpy1: marker stale/absent — running uv pip list verification");
        if (!req_hash1.isEmpty() && verify_packages_installed("venv-numpy1", spec1)) {
            write_marker_hash("venv-numpy1", req_hash1);
            status.venv_numpy1_ready = true;
            LOG_INFO("PythonSetup", "venv-numpy1: verification passed — marker written");
        } else {
            LOG_WARN("PythonSetup", QString("venv-numpy1: packages absent/incomplete/changed — needs install "
                                            "(req_hash_empty=%1)")
                                        .arg(req_hash1.isEmpty() ? "YES" : "NO"));
        }
    }

    if (status.venv_numpy2_created && !pkg2_current) {
        LOG_INFO("PythonSetup", "venv-numpy2: marker stale/absent — running uv pip list verification");
        if (!req_hash2.isEmpty() && verify_packages_installed("venv-numpy2", spec2)) {
            write_marker_hash("venv-numpy2", req_hash2);
            status.venv_numpy2_ready = true;
            LOG_INFO("PythonSetup", "venv-numpy2: verification passed — marker written");
        } else {
            LOG_WARN("PythonSetup", QString("venv-numpy2: packages absent/incomplete/changed — needs install "
                                            "(req_hash_empty=%1)")
                                        .arg(req_hash2.isEmpty() ? "YES" : "NO"));
        }
    }

    status.needs_setup =
        !status.uv_installed || !status.python_installed || !status.venv_numpy1_ready || !status.venv_numpy2_ready;

    LOG_INFO("PythonSetup", QString("=== check_status RESULT === uv=%1 py=%2 "
                                    "venv1_created=%3 venv1_ready=%4 "
                                    "venv2_created=%5 venv2_ready=%6 "
                                    "needs_setup=%7 needs_sync=%8")
                                .arg(status.uv_installed ? "YES" : "NO")
                                .arg(status.python_installed ? "YES" : "NO")
                                .arg(status.venv_numpy1_created ? "YES" : "NO")
                                .arg(status.venv_numpy1_ready ? "YES" : "NO")
                                .arg(status.venv_numpy2_created ? "YES" : "NO")
                                .arg(status.venv_numpy2_ready ? "YES" : "NO")
                                .arg(status.needs_setup ? "YES" : "NO")
                                .arg(status.needs_package_sync ? "YES" : "NO"));
    return status;
}

// ─────────────────────────────────────────────────────────────────────────────
// Run full setup (background thread)
// ─────────────────────────────────────────────────────────────────────────────

void PythonSetupManager::run_setup() {
    LOG_INFO("PythonSetup", "=== run_setup START ===");
    ++runs_;
    start_setup_budget();
    QPointer<PythonSetupManager> self = this;

    (void)QtConcurrent::run([self]() {
        if (!self)
            return;

        auto fail = [&](const QString& msg) {
            if (g_stopping.load()) // cut short, not failed (the signal below finds no event loop)
                LOG_INFO("PythonSetup", "run_setup stopped: finterm is quitting");
            else
                LOG_ERROR("PythonSetup", "run_setup FAILED: " + msg);
            QMetaObject::invokeMethod(
                self,
                [self, msg]() {
                    if (self)
                        emit self->setup_complete(false, msg);
                },
                Qt::QueuedConnection);
        };

        {
            QMutexLocker lock(&self->failed_mutex_);
            self->failed_packages_.clear();
            self->install_error_.clear();
        }

        LOG_INFO("PythonSetup", "run_setup: calling check_status...");
        auto status = self->check_status();
        // Cleared when this run's venv-numpy2 step is over — or the run ends
        // before it (every early return goes through here).
        const bool numpy2_due = !status.venv_numpy2_ready;
        if (numpy2_due)
            ++self->numpy2_runs_;
        struct Numpy2Done {
            QPointer<PythonSetupManager> m;
            bool armed;
            void release() {
                if (armed && m)
                    --m->numpy2_runs_;
                armed = false;
            }
            ~Numpy2Done() { release(); }
        } numpy2_done{self, numpy2_due};
        LOG_INFO("PythonSetup", QString("run_setup: status — uv=%1 py=%2 venv1_ready=%3 venv2_ready=%4")
                                    .arg(status.uv_installed ? "YES" : "NO")
                                    .arg(status.python_installed ? "YES" : "NO")
                                    .arg(status.venv_numpy1_ready ? "YES" : "NO")
                                    .arg(status.venv_numpy2_ready ? "YES" : "NO"));

        // ── Room for it, before anything is downloaded ────────────────────────
        // What is still to come: a whole environment, or a package update.
        {
            qint64 need = kSyncDiskNeeded;
            if (!status.venv_numpy1_created)
                need += kNumpy1DiskNeeded;
            if (!status.venv_numpy2_created)
                need += kNumpy2DiskNeeded;
            if (const QString problem = self->disk_space_problem(need); !problem.isEmpty()) {
                self->emit_progress("uv", 0, problem, true);
                fail(problem);
                return;
            }
        }

        // ── Step 1: Download UV standalone binary (~13MB) ────────────────────
        if (!status.uv_installed) {
            self->emit_progress("uv", 0, "Downloading UV package manager...");
            if (!self->download_uv()) {
                self->emit_progress("uv", 0, "Failed to download UV", true);
                fail("UV download failed");
                return;
            }
            self->emit_progress("uv", 100, "UV ready");
        } else {
            self->emit_progress("uv", 100, "UV already installed");
        }

        // ── Step 2: Install Python via UV ────────────────────────────────────
        if (!status.python_installed) {
            self->emit_progress("python", 0, "Installing Python 3.12 via UV...");
            if (!self->install_python_via_uv()) {
                self->emit_progress("python", 0, "Failed to install Python", true);
                fail("Python installation failed");
                return;
            }
            self->emit_progress("python", 100, "Python 3.12 installed");
        } else {
            self->emit_progress("python", 100, "Python already installed: " + status.python_version);
        }

        // ── Step 3: Create both venvs in PARALLEL ───────────────────────────
        // Use venv_NNN_created (python exe exists) to decide if venv creation
        // is needed — distinct from venv_NNN_ready (packages installed).
        bool need_venv1 = !status.venv_numpy1_created;
        bool need_venv2 = !status.venv_numpy2_created;

        if (need_venv1 || need_venv2) {
            self->emit_progress("venv", 0, "Creating virtual environments...");

            std::atomic<bool> v1_ok{!need_venv1}; // already OK if not needed
            std::atomic<bool> v2_ok{!need_venv2};

            QFuture<void> f1, f2;
            if (need_venv1) {
                f1 = QtConcurrent::run([self, &v1_ok]() { v1_ok = self && self->create_venv("venv-numpy1"); });
            }
            if (need_venv2) {
                f2 = QtConcurrent::run([self, &v2_ok]() { v2_ok = self && self->create_venv("venv-numpy2"); });
            }

            if (need_venv1)
                f1.waitForFinished();
            if (need_venv2)
                f2.waitForFinished();

            if (!v1_ok || !v2_ok) {
                self->emit_progress("venv", 0, "Failed to create virtual environments", true);
                fail("Venv creation failed");
                return;
            }
            self->emit_progress("venv", 100, "Virtual environments created");
        } else {
            self->emit_progress("venv", 100, "Virtual environments already ready");
        }

        // ── Step 4: Install packages in PARALLEL ────────────────────────────
        // Use venv_NNN_ready (packages marker exists) — not venv_NNN_created —
        // so we always install packages when only the venv dir exists but the
        // package-install marker is absent (e.g. network failed last time).
        bool need_pkg1 = !status.venv_numpy1_ready;
        bool need_pkg2 = !status.venv_numpy2_ready;

        std::atomic<bool> p1_ok{!need_pkg1};
        std::atomic<bool> p2_ok{!need_pkg2};

        if (need_pkg1) {
            self->emit_progress("packages-numpy1", 0, "Installing NumPy 1.x packages...");
        } else {
            self->emit_progress("packages-numpy1", 100, "NumPy 1.x packages ready");
        }
        if (need_pkg2) {
            self->emit_progress("packages-numpy2", 0, "Installing NumPy 2.x packages...");
        } else {
            self->emit_progress("packages-numpy2", 100, "NumPy 2.x packages ready");
        }

        // Run both package installations in parallel
        QFuture<void> pf1, pf2;
        if (need_pkg1) {
            pf1 = QtConcurrent::run([self, &p1_ok]() {
                p1_ok = self && self->install_packages("venv-numpy1", self->package_spec("venv-numpy1"));
                // On success install_packages has said how it went, failures included.
                if (self && !p1_ok)
                    self->emit_progress("packages-numpy1", 0, "NumPy 1.x package install failed", true);
            });
        }
        if (need_pkg2) {
            pf2 = QtConcurrent::run([self, &p2_ok]() {
                p2_ok = self && self->install_packages("venv-numpy2", self->package_spec("venv-numpy2"));
                // On success install_packages has said how it went, failures included.
                if (self && !p2_ok)
                    self->emit_progress("packages-numpy2", 0, "NumPy 2.x package install failed", true);
            });
        }

        if (need_pkg1)
            pf1.waitForFinished();
        if (need_pkg2)
            pf2.waitForFinished();
        numpy2_done.release(); // venv-numpy2 has what it will get from this run

        if (!p1_ok || !p2_ok) {
            QString why;
            {
                QMutexLocker lock(&self->failed_mutex_);
                why = self->install_error_;
            }
            fail(why.isEmpty() ? QStringLiteral("Package installation failed")
                               : QStringLiteral("Package installation failed (%1)").arg(why));
            return;
        }

        // ── Write sentinel so future launches skip the slow import checks ────
        // (Package markers already written with the requirements hash inside
        //  install_packages() — no separate hash-file step needed.)
        {
            QFile sentinel(sentinel_path_for(self->install_dir()));
            if (sentinel.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                sentinel.write("ok\n");
            }
        }

        // ── Done ────────────────────────────────────────────────────────────
        const QStringList missing = self->failed_packages();
        // The download cache keeps every version it ever fetched: what the
        // environments no longer use goes (uv's own prune; what they use is
        // shared with them through hard links and stays).
        if (missing.isEmpty() && !self->run_command(self->uv_path(), {"cache", "prune"}, self->uv_env_extra()))
            LOG_WARN("PythonSetup", "uv cache prune failed (the cache is only larger than it needs to be)");
        self->emit_progress("complete", 100,
                            missing.isEmpty() ? QStringLiteral("Setup complete! All environments ready.")
                                              : QString("Setup done without %1").arg(missing.join(", ").left(120)));
        QMetaObject::invokeMethod(
            self,
            [self]() {
                if (self)
                    emit self->setup_complete(true, {});
            },
            Qt::QueuedConnection);
    });
}

void PythonSetupManager::stop() {
    if (g_stopping.exchange(true) || runs_.load() == 0)
        return;
    LOG_INFO("PythonSetup", "finterm is quitting: setup stops (what is in place stays; the next start completes it)");
}

QStringList PythonSetupManager::failed_packages() const {
    QMutexLocker lock(&failed_mutex_);
    return failed_packages_;
}

// ─────────────────────────────────────────────────────────────────────────────
// Step 1: Download UV standalone binary
// ─────────────────────────────────────────────────────────────────────────────

bool PythonSetupManager::download_uv() {
    QString dir = install_dir() + "/uv";
    QDir().mkpath(dir);

    // Determine platform-specific archive
    QString target;
    QString ext;
#ifdef _WIN32
    target = "x86_64-pc-windows-msvc";
    ext = "zip";
#elif defined(__APPLE__)
    // The Mac's own processor, not this process's (Rosetta says x86_64):
    // uv, and with it Python and every package, then run natively.
    const QString arch = util::host_cpu_architecture();
    target = (arch == "arm64") ? "aarch64-apple-darwin" : "x86_64-apple-darwin";
    ext = "tar.gz";
#else
    const QString arch = util::host_cpu_architecture();
    target = (arch == "arm64") ? "aarch64-unknown-linux-musl" : "x86_64-unknown-linux-musl";
    ext = "tar.gz";
#endif

    // What the release publishes beside each archive, for kUvVersion. uv then
    // runs with the user's rights and installs everything else: it is not run
    // unless it is that file.
    static const QHash<QString, QString> kUvSha256 = {
        {"x86_64-pc-windows-msvc", "2cf29c8ffaa2549aa0f86927b2510008e8ca3dcd2100277d86faf437382a371b"},
        {"aarch64-apple-darwin", "189108cd026c25d40fb086eaaf320aac52c3f7aab63e185bac51305a1576fc7e"},
        {"x86_64-apple-darwin", "a338354420dba089218c05d4d585e4bcf174a65fe53260592b2af19ceec85835"},
        {"x86_64-unknown-linux-musl", "bb493f1e6ae426c06b5a103cb71aa60c678976d2377f0590644538658656c2a7"},
        {"aarch64-unknown-linux-musl", "0589f6d27bbbe2e205aa6fc25e4cd28ab97e984cdba20842de8d3a00714e13e9"},
    };

    QString archive_name = QString("uv-%1.%2").arg(target, ext);
    QString url = QString("https://github.com/astral-sh/uv/releases/download/%1/%2").arg(kUvVersion, archive_name);
    QString archive_path = dir + "/" + archive_name;

    LOG_INFO("PythonSetup", "Downloading UV from: " + url);
    emit_progress("uv", 20, "Downloading UV binary...");

    QString err = download_file(url, archive_path);
    if (!err.isEmpty()) {
        LOG_ERROR("PythonSetup", "UV download failed: " + err);
        return false;
    }

    QString got;
    {
        QFile archive(archive_path);
        QCryptographicHash h(QCryptographicHash::Sha256);
        if (archive.open(QIODevice::ReadOnly) && h.addData(&archive))
            got = QString::fromLatin1(h.result().toHex());
    }
    if (got.isEmpty() || got != kUvSha256.value(target)) {
        LOG_ERROR("PythonSetup", QString("UV download is not the published file (sha256 %1, expected %2) — removed")
                                     .arg(got.isEmpty() ? QStringLiteral("unreadable") : got, kUvSha256.value(target)));
        QFile::remove(archive_path);
        return false;
    }

    emit_progress("uv", 60, "Extracting UV...");

    // Extract — prefer tar.exe (ships with Windows 10 1803+, much faster than
    // PowerShell Expand-Archive). Fall back to PowerShell on older systems.
#ifdef _WIN32
    {
        QString unused;
        bool extracted = false;
        if (run_command_capture("tar.exe", {"--version"}, {}, unused)) {
            // tar on Windows accepts -xf for zip since Windows 10 build 17063
            extracted = run_command("tar.exe", {"-xf", archive_path, "-C", dir});
        }
        if (!extracted) {
            // Fallback: PowerShell Expand-Archive
            extracted =
                run_command("powershell",
                            {"-NoProfile", "-NonInteractive", "-Command",
                             QString("Expand-Archive -Path '%1' -DestinationPath '%2' -Force").arg(archive_path, dir)});
        }
        if (!extracted) {
            LOG_ERROR("PythonSetup", "Failed to extract UV archive");
            return false;
        }
    }
    // The zip contains uv.exe inside a subfolder — move it up if needed
    QString nested = dir + "/uv-" + target + "/uv.exe";
    if (QFileInfo::exists(nested) && !QFileInfo::exists(uv_path())) {
        QFile::rename(nested, uv_path());
        // Also move uvx.exe if present
        QString nested_uvx = dir + "/uv-" + target + "/uvx.exe";
        if (QFileInfo::exists(nested_uvx)) {
            QFile::rename(nested_uvx, dir + "/uvx.exe");
        }
    }
#else
    if (!run_command("tar", {"xzf", archive_path, "-C", dir, "--strip-components=1"})) {
        LOG_ERROR("PythonSetup", "Failed to extract UV");
        return false;
    }
    // Make executable
    run_command("chmod", {"+x", uv_path()});
#endif

    QFile::remove(archive_path);

    if (!QFileInfo::exists(uv_path())) {
        LOG_ERROR("PythonSetup", "UV binary not found after extraction: " + uv_path());
        return false;
    }

    // Verify
    emit_progress("uv", 80, "Verifying UV...");
    if (!run_command(uv_path(), {"--version"})) {
        LOG_ERROR("PythonSetup", "UV verification failed");
        return false;
    }

    LOG_INFO("PythonSetup", "UV installed at: " + uv_path());
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Step 2: Install Python via UV (replaces manual download + get-pip.py)
// ─────────────────────────────────────────────────────────────────────────────

bool PythonSetupManager::install_python_via_uv() {
    emit_progress("python", 20, "UV is downloading Python 3.12...");

    // Shared UV env (cache dir, hardlinks, bytecode compile, concurrency, timeout).
    QStringList env = uv_env_extra();

    if (!run_command(uv_path(), {"python", "install", kPythonVersion}, env)) {
        LOG_ERROR("PythonSetup", "uv python install failed");
        return false;
    }

    emit_progress("python", 80, "Verifying Python...");

    // Clear the cached path — Python was just installed so the previous
    // (empty or stale) cached value must not be returned by base_python_path().
    cached_python_path_.clear();

    // Verify
    QString py = base_python_path();
    if (py.isEmpty() || !QFileInfo::exists(py)) {
        LOG_ERROR("PythonSetup", "Python not found after UV install");
        return false;
    }

    LOG_INFO("PythonSetup", "Python installed at: " + py);
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Step 3: Create venv (can run in parallel)
// ─────────────────────────────────────────────────────────────────────────────

bool PythonSetupManager::create_venv(const QString& venv_name) {
    QString venv_path = install_dir() + "/" + venv_name;

    // If the directory exists but is not a valid venv (no pyvenv.cfg), remove it.
    // This happens when a previous setup run created the dir but failed before
    // UV could populate it — UV refuses to overwrite a non-venv directory.
    if (QFileInfo::exists(venv_path) && !QFileInfo::exists(venv_path + "/pyvenv.cfg")) {
        LOG_WARN("PythonSetup", QString("Removing stale non-venv dir: %1").arg(venv_path));
        QDir(venv_path).removeRecursively();
    }

    QStringList env = uv_env_extra();

    if (run_command(uv_path(), {"venv", venv_path, "--python", kPythonVersion}, env)) {
        LOG_INFO("PythonSetup", "Created venv: " + venv_name);
        return true;
    }

    LOG_ERROR("PythonSetup", "Failed to create venv: " + venv_name);
    return false;
}

// ─────────────────────────────────────────────────────────────────────────────
// Step 4: Install packages (can run in parallel, UV handles internal parallelism)
// ─────────────────────────────────────────────────────────────────────────────

bool PythonSetupManager::install_packages(const QString& venv_name, const QString& requirements_file) {
    // Derive step key first — needed for all emit_progress calls including early returns
    const QString step_key = venv_name.contains("numpy1") ? "packages-numpy1" : "packages-numpy2";

    LOG_INFO("PythonSetup", QString("install_packages: venv=%1  req_file=%2  venv_python=%3")
                                .arg(venv_name, requirements_file, python_path(venv_name)));

    QString req_path = find_requirements_file(requirements_file);
    if (req_path.isEmpty()) {
        QString exe_dir = QCoreApplication::applicationDirPath();
        LOG_ERROR("PythonSetup", QString("Requirements file not found: %1\n"
                                         "  exe_dir: %2\n"
                                         "  Expected: %2/resources/%1\n"
                                         "  The resources/ folder must be deployed beside the exe.\n"
                                         "  CMakeLists.txt POST_BUILD should copy resources/*.txt — rebuild to fix.")
                                     .arg(requirements_file, exe_dir));
        emit_progress(step_key, 0, QString("Setup file missing: %1 — reinstall the application").arg(requirements_file),
                      true);
        return false;
    }

    LOG_INFO("PythonSetup", QString("install_packages: resolved req_path=%1").arg(req_path));
    LOG_INFO("PythonSetup", QString("Installing packages into %1 from %2").arg(venv_name, req_path));

    const QString venv_python = python_path(venv_name);

    // Shared UV env + peewee build flags (peewee is a transitive dep that fails
    // to build its C extension under the embedded Python on some platforms).
    QStringList env = uv_env_extra();
    env << "PEEWEE_NO_SQLITE_EXTENSIONS=1" << "PEEWEE_NO_C_EXTENSION=1";
    // Linux: PyTorch's CPU build, from PyTorch's own index (the lock pins
    // its "+cpu" versions). Nothing in finterm uses a GPU, and the CUDA build
    // is about 3 GB more per environment.
    QStringList backend;
#ifdef Q_OS_LINUX
    backend << "--torch-backend" << "cpu";
    env << "UV_PREVIEW=1"; // --torch-backend is a preview option in uv 0.7
#endif


    // Linux: what PyTorch's CPU build replaced, removed once it is in place
    // (never before: a failed install would leave the CUDA build without
    // its libraries, and every torch import failing until the next run).
    // False when the venv was left without something the lock has (the
    // xgboost swap's reinstall failed): not ready, so the next start installs.
    const auto remove_cuda_leftovers = [&]() -> bool {
        bool whole = true;
#ifdef Q_OS_LINUX
        // Linux installs made before the locks had PyTorch's CUDA build: its
        // nvidia-*, cuda-* and triton packages (~3 GB). Removed — those that
        // nothing but them needs, so a GPU package the user added keeps what
        // it uses.
        if (req_path.endsWith(QLatin1String(".lock")) && QFileInfo::exists(venv_python)) {
            // The default xgboost (it pulls in NVIDIA's NCCL) beside the lock's
            // xgboost-cpu: both own the same files, so it goes, and xgboost-cpu
            // is put back whole — only now, once the install has worked.
            QFile lock(req_path);
            // Not begun once finterm is quitting, and once begun not stopped
            // (its commands run to their end): cut between xgboost going and
            // xgboost-cpu's record going, xgboost-cpu would read as installed
            // with its files gone, and no later start would put them back.
            if (lock.open(QIODevice::ReadOnly | QIODevice::Text) && lock.readAll().contains("\nxgboost-cpu==") &&
                !g_stopping.load()) {
                QProcess both;
                prepare(both);
                both.start(venv_python, {"-I", "-c",
                                         "import importlib.metadata as m; m.version('xgboost'); m.version('xgboost-cpu')"});
                const bool answered = wait_for(both, 30'000) && both.exitStatus() == QProcess::NormalExit;
                if (!answered && !g_stopping.load())
                    LOG_WARN("PythonSetup", QString("[%1] could not tell whether xgboost is beside xgboost-cpu").arg(venv_name));
                if (answered && both.exitCode() == 0) { // (non-zero: not both — nothing to do)
                    LOG_INFO("PythonSetup", QString("[%1] xgboost gives way to xgboost-cpu").arg(venv_name));
                    run_command(uv_path(), {"pip", "uninstall", "--python", venv_python, "xgboost"}, env, true);
                    if (!run_command(uv_path(),
                                     QStringList{"pip", "install", "--python", venv_python, "xgboost-cpu",
                                                 "--reinstall-package", "xgboost-cpu", "-c", req_path} + backend,
                                     env, true)) {
                        // Its record goes too (its files went with xgboost's):
                        // the next install then sees it missing, and puts it in.
                        LOG_WARN("PythonSetup", QString("[%1] xgboost-cpu could not be put back").arg(venv_name));
                        run_command(uv_path(), {"pip", "uninstall", "--python", venv_python, "xgboost-cpu"}, env, true);
                        whole = false;
                    }
                }
            }
            static const char* kLeftovers = R"PY(
import importlib.metadata as md, re, sys
norm = lambda n: re.sub(r"[-_.]+", "-", n).lower()
lock = {norm(m) for m in re.findall(r"^([A-Za-z0-9][A-Za-z0-9._-]*)==", open(sys.argv[1]).read(), re.M)}
dists = {norm(d.metadata["Name"] or ""): d for d in md.distributions()}
gone = {n for n in dists if (n.startswith(("nvidia-", "cuda-")) or n == "triton") and n not in lock}
gpu = {"torch", "torchvision", "torchaudio"} | gone
def needed_by(t):
        return {n for n, d in dists.items() for r in (d.requires or []) if norm(re.match(r"[A-Za-z0-9._-]+", r).group(0)) == t}
print("\n".join(sorted(n for n in gone if needed_by(n) <= gpu)))
)PY";
            QProcess probe;
            prepare(probe);
            probe.start(venv_python, {"-I", "-c", QString::fromUtf8(kLeftovers), req_path});
            if (wait_for(probe, 60'000) && probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0) {
                const QStringList leftovers =
                    QString::fromUtf8(probe.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts);
                if (!leftovers.isEmpty()) {
                    LOG_INFO("PythonSetup", QString("[%1] removing what the CPU build replaces: %2")
                                                .arg(venv_name, leftovers.join(", ")));
                    if (!run_command(uv_path(), QStringList{"pip", "uninstall", "--python", venv_python} + leftovers, env))
                        LOG_WARN("PythonSetup", QString("[%1] could not remove %2").arg(venv_name, leftovers.join(", ")));
                }
            } else {
                LOG_WARN("PythonSetup", QString("[%1] could not list the CUDA leftovers: %2")
                                            .arg(venv_name, QString::fromUtf8(probe.readAllStandardError()).left(300)));
            }
        }
#endif
        return whole;
    };

    // ── Pass 1: try installing everything at once (fast path) ────────────────
    // From the lock: every package at the version this release was tested
    // with. Installed into, never synced: packages the user added in
    // Settings › Python Env stay.
    LOG_INFO("PythonSetup", QString("[%1] Pass 1: bulk install from %2").arg(venv_name, requirements_file));
    // (0: at work, no figure — the tool reports none for this, the longest
    // step. It was sent as "5", and shown as 5% for its whole length.)
    emit_progress(step_key, 0, "Downloading and installing the packages — the longest step...");

    QString bulk_stderr;
    bool bulk_ok = run_command_capture(
        uv_path(), QStringList{"pip", "install", "--python", venv_python, "-r", req_path} + backend, env, bulk_stderr);

    if (bulk_ok) {
        LOG_INFO("PythonSetup", QString("[%1] Bulk install succeeded").arg(venv_name));
        if (!remove_cuda_leftovers()) {
            // Not marked ready: the next start installs again (behind the
            // open finterm — see kIncompleteMarker's other use below).
            write_marker_hash(venv_name, QString::fromLatin1(kIncompleteMarker));
            QMutexLocker lock(&failed_mutex_);
            if (!failed_packages_.contains(QStringLiteral("xgboost-cpu")))
                failed_packages_ << QStringLiteral("xgboost-cpu");
            emit_progress(step_key, 100, "Done — xgboost-cpu failed (will retry on next launch)", false, true);
            return true;
        }
        if (g_stopping.load())
            return false; // its clean-up cut short: not marked ready
        // Write the requirements hash as the marker — future check_status() calls
        // compare this hash against the current requirements file to detect changes.
        write_marker_hash(venv_name, compute_requirements_hash(requirements_file));
        emit_progress(step_key, 100, "All packages installed");
        return true;
    }

    if (g_stopping.load())
        return false; // cut short, not failed: nothing to go through one by one

    // ── Pass 2: bulk failed — install packages one-by-one, skip failures ────
    LOG_WARN("PythonSetup", QString("[%1] Bulk install failed — falling back to per-package install.\n"
                                    "  UV command: %2 pip install --python %3 -r %4\n"
                                    "  stderr (first 600 chars): %5")
                                .arg(venv_name, uv_path(), venv_python, req_path, bulk_stderr.left(600)));
    emit_progress(step_key, 10, "Bulk install failed — retrying package by package...");

    // One by one: the packages finterm asks for (the requirements file), each
    // held to the lock's versions (-c) where there is one — so a package that
    // can't be had leaves the rest as tested.
    const QString direct_path = find_requirements_file(requirements_for(venv_name));
    QStringList packages = read_packages_from_file(direct_path.isEmpty() ? req_path : direct_path);
    if (packages.isEmpty()) {
        LOG_ERROR("PythonSetup", "No packages parsed from: " + req_path);
        return false;
    }
    QStringList extra = backend;
    if (req_path.endsWith(QLatin1String(".lock"))) {
        // The lock's "--only-binary <pkg>" lines, as flags: they hold for the
        // unpinned retry too, so nothing compiled is built here.
        QFile lock(req_path);
        if (lock.open(QIODevice::ReadOnly | QIODevice::Text))
            for (const QString& line : QString::fromUtf8(lock.readAll()).split('\n'))
                if (line.startsWith(QLatin1String("--only-binary ")))
                    extra << "--only-binary" << line.section(QLatin1Char(' '), 1, 1).trimmed();
        extra << "-c" << req_path;
    }

    QStringList failed = install_packages_individually(venv_name, packages, env, step_key, extra);
    // A download that timed out once is not a package that cannot install. Many
    // failures are no network, and going through them all again would not help.
    if (!failed.isEmpty() && failed.size() <= kRetryAtMost) {
        LOG_WARN("PythonSetup", QString("[%1] retrying %2 package(s): %3")
                                    .arg(venv_name)
                                    .arg(failed.size())
                                    .arg(failed.join(", ").left(300)));
        failed = install_packages_individually(venv_name, failed, env, step_key, extra);
    }

    if (failed.isEmpty() && !remove_cuda_leftovers())
        failed << QStringLiteral("xgboost-cpu"); // not marked ready: the next start installs again
    if (g_stopping.load())
        return false; // not marked ready, and nothing said failed: it was cut short
    // More than a few is not "some packages are missing": the install is not
    // working. Setup has failed, and says so with Retry — it used to end as
    // "done without … and 130 more" and open finterm with nothing installed,
    // then show the whole setup again at every start (seen 2026-11-30).
    if (failed.size() > kRetryAtMost) {
        LOG_ERROR("PythonSetup", QString("[%1] %2 of %3 packages could not be installed: the install failed")
                                     .arg(venv_name)
                                     .arg(failed.size())
                                     .arg(packages.size()));
        return false;
    }
    if (failed.isEmpty()) {
        LOG_INFO("PythonSetup", QString("[%1] All packages installed individually").arg(venv_name));
        // Write the requirements hash as the marker — all packages installed.
        write_marker_hash(venv_name, compute_requirements_hash(requirements_file));
        emit_progress(step_key, 100, "All packages installed");
    } else {
        LOG_WARN("PythonSetup", QString("[%1] %2 package(s) failed: %3")
                                    .arg(venv_name)
                                    .arg(failed.size())
                                    .arg(failed.join(", ").left(300)));
        // Marked "incomplete" — not the lock's hash, so not ready; not absent
        // either. With no marker the next start was a first setup all over:
        // the whole setup screen at every start, for as long as one package
        // would not install (seen 2026-11-30). A marker that does not match
        // is what an update's package sync starts from: finterm opens, and
        // the packages are tried again behind it (the status bar says so).
        write_marker_hash(venv_name, QString::fromLatin1(kIncompleteMarker));
        {
            QMutexLocker lock(&failed_mutex_);
            for (const QString& pkg : std::as_const(failed)) // some are in both lists
                if (!failed_packages_.contains(pkg))
                    failed_packages_ << pkg;
        }
        emit_progress(step_key, 100,
                      QString("Done — %1 package(s) failed: %2 (will retry on next launch)")
                          .arg(failed.size())
                          .arg(failed.join(", ").left(120)),
                      false, true);
    }

    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Read packages from a requirements file, stripping comments and blank lines.
// Returns one entry per non-empty, non-comment line.
// ─────────────────────────────────────────────────────────────────────────────

QStringList PythonSetupManager::read_packages_from_file(const QString& req_path) const {
    QFile file(req_path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};

    QStringList packages;
    while (!file.atEnd()) {
        QString line = QString::fromUtf8(file.readLine()).trimmed();
        // Skip blank lines, comments, and pip options (-r, --extra-index-url, etc.)
        if (line.isEmpty() || line.startsWith('#') || line.startsWith('-'))
            continue;
        // Strip inline comments  e.g. "numpy>=1.26  # required by X"
        int comment_pos = line.indexOf('#');
        if (comment_pos > 0)
            line = line.left(comment_pos).trimmed();
        if (!line.isEmpty())
            packages << line;
    }
    return packages;
}

// ─────────────────────────────────────────────────────────────────────────────
// Install packages one by one, skipping any that fail.
// Returns the list of packages that failed (for logging).
// ─────────────────────────────────────────────────────────────────────────────

QStringList PythonSetupManager::install_packages_individually(const QString& venv_name, const QStringList& packages,
                                                              const QStringList& env_vars, const QString& step_key,
                                                              const QStringList& extra_args) {
    QString venv_python = python_path(venv_name);
    QStringList failed;
    int total = packages.size();

    for (int i = 0; i < total; ++i) {
        if (g_stopping.load()) {
            failed += packages.mid(i); // not tried: still to install
            break;
        }
        const QString& pkg = packages[i];
        // Never back: the retry of a few failures stays at the end of the bar.
        int pct = total <= kRetryAtMost ? 99 : 10 + static_cast<int>(90.0 * i / total);
        emit_progress(step_key, pct, QString("Installing %1/%2: %3").arg(i + 1).arg(total).arg(pkg));

        QString pkg_stderr;
        bool ok = run_command_capture(uv_path(), QStringList{"pip", "install", "--python", venv_python, pkg} + extra_args,
                                      env_vars, pkg_stderr);

        // Held to the lock (-c) and still not installable (a pinned version
        // withdrawn, or none for this computer): once more without it, said
        // so — one package off the lock rather than every one that needs it.
        const int c = extra_args.indexOf(QStringLiteral("-c"));
        if (!ok && c >= 0) {
            QStringList unpinned = extra_args;
            unpinned.remove(c, 2);
            LOG_WARN("PythonSetup", QString("[%1] %2 not installable at the lock's versions — trying unpinned: %3")
                                        .arg(venv_name, pkg, pkg_stderr.left(200)));
            ok = run_command_capture(uv_path(), QStringList{"pip", "install", "--python", venv_python, pkg} + unpinned,
                                     env_vars, pkg_stderr);
        }

        if (ok) {
            LOG_INFO("PythonSetup", QString("[%1] Installed: %2").arg(venv_name, pkg));
        } else {
            LOG_WARN("PythonSetup",
                     QString("[%1] Skipped (failed): %2 — %3").arg(venv_name, pkg, pkg_stderr.left(200)));
            failed << pkg;
            {
                // The first failure, in the tool's own words (its "error:" line).
                QMutexLocker lock(&failed_mutex_);
                if (install_error_.isEmpty()) {
                    const QStringList lines = pkg_stderr.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                    const qsizetype at = lines.indexOf(QRegularExpression(QStringLiteral("^\\s*error\\b.*")));
                    install_error_ = (at >= 0 ? lines.at(at) : lines.value(0)).trimmed().left(200);
                }
            }
            // Nothing installs at all: it is not these packages (no network,
            // a full disk). The rest is not tried one by one — each could
            // wait out its own timeout.
            if (failed.size() > kRetryAtMost && failed.size() == i + 1) {
                failed += packages.mid(i + 1);
                break;
            }
        }
    }

    return failed;
}

// ─────────────────────────────────────────────────────────────────────────────
// Find requirements file
// ─────────────────────────────────────────────────────────────────────────────

QString PythonSetupManager::disk_space_problem(qint64 need) const {
    QDir().mkpath(install_dir());
    const QStorageInfo disk(install_dir());
    if (!disk.isValid() || !disk.isReady())
        return {}; // can't tell: the install says if it runs out
    const qint64 free = disk.bytesAvailable();
    if (free >= need)
        return {};
    const auto gb = [](qint64 b) { return QString::number(double(b) / (1024.0 * 1024 * 1024), 'f', 1); };
    return QStringLiteral("Not enough disk space: finterm's Python tools need %1 GB free on the disk that holds %2, "
                          "and it has %3 GB. Free some space, then try again.")
        .arg(gb(need), QDir::toNativeSeparators(install_dir()), gb(free));
}

QString PythonSetupManager::requirements_for(const QString& venv_name) {
    return venv_name.contains(QLatin1String("numpy1")) ? QStringLiteral("requirements-numpy1.txt")
                                                       : QStringLiteral("requirements-numpy2.txt");
}

QString PythonSetupManager::lock_platform() {
    const QString cpu = util::host_cpu_architecture();
#if defined(Q_OS_WIN)
    Q_UNUSED(cpu); // x64 only is published: an ARM PC runs it, and its x64 uv and Python, emulated
    return QStringLiteral("windows-x64");
#elif defined(Q_OS_MACOS)
    return cpu == QLatin1String("arm64") ? QStringLiteral("macos-arm64") : QStringLiteral("macos-x64");
#elif defined(Q_OS_LINUX)
    return cpu == QLatin1String("x86_64") ? QStringLiteral("linux-x64") : QString();
#else
    return {};
#endif
}

QString PythonSetupManager::package_spec(const QString& venv_name) const {
    // The lock for this computer (tools/lock_python.py); the requirements file
    // itself on a platform no lock is made for.
    const QString txt = requirements_for(venv_name);
    const QString platform = lock_platform();
    if (!platform.isEmpty()) {
        const QString lock = QStringLiteral("locks/%1-%2.lock").arg(QFileInfo(txt).completeBaseName(), platform);
        if (!find_requirements_file(lock).isEmpty())
            return lock;
        // Once a start for each lock (asked several times a start).
        static QMutex warned_mutex;
        static QSet<QString> warned;
        QMutexLocker guard(&warned_mutex);
        if (!warned.contains(lock)) {
            warned.insert(lock);
            LOG_WARN("PythonSetup", "No " + lock + " beside the app: installing from " + txt + " unpinned");
        }
    }
    return txt;
}

QString PythonSetupManager::find_requirements_file(const QString& filename) const {
    // Return cached path — requirements files never move at runtime.
    // Both venvs install at once, on threads of their own: the caches are
    // read and written under one lock (held only for that).
    {
        QMutexLocker lock(&cache_mutex_);
        auto it = cached_req_paths_.find(filename);
        if (it != cached_req_paths_.end())
            return it.value();
    }
    const auto remember = [this, &filename](const QString& resolved) {
        QMutexLocker lock(&cache_mutex_);
        cached_req_paths_.insert(filename, resolved);
    };

    QString exe_dir = QCoreApplication::applicationDirPath();
    LOG_INFO("PythonSetup", "find_requirements_file: searching for " + filename + "  exe_dir=" + exe_dir);

    // Search relative to executable
    QStringList candidates = {
        exe_dir + "/resources/" + filename,
        exe_dir + "/../resources/" + filename,
        exe_dir + "/../../resources/" + filename,
    };

    // Walk up from exe to find project root (dev/build layout)
    QDir dir(exe_dir);
    while (dir.cdUp()) {
        QString c = dir.filePath("resources/" + filename);
        if (QFileInfo::exists(c)) {
            QString resolved = QDir::cleanPath(c);
            LOG_INFO("PythonSetup", "find_requirements_file found (walk-up): " + resolved);
            remember(resolved);
            return resolved;
        }
        if (dir.isRoot())
            break;
    }

    for (const auto& c : candidates) {
        LOG_DEBUG("PythonSetup",
                  "find_requirements_file candidate: " + c + (QFileInfo::exists(c) ? " [EXISTS]" : " [missing]"));
        if (QFileInfo::exists(c)) {
            QString resolved = QDir::cleanPath(c);
            LOG_INFO("PythonSetup", "find_requirements_file found (candidate): " + resolved);
            remember(resolved);
            return resolved;
        }
    }

    LOG_ERROR("PythonSetup", "find_requirements_file: " + filename +
                                 " NOT FOUND anywhere.\n"
                                 "  exe_dir=" +
                                 exe_dir +
                                 "\n"
                                 "  Tried: " +
                                 candidates.join(", ") +
                                 "\n"
                                 "  Fix: ensure the POST_BUILD CMake step copies resources/ beside the exe.");
    return {};
}

// ─────────────────────────────────────────────────────────────────────────────
// Internal: configure and run a QProcess synchronously (background threads only)
//
// Both run_command() and run_command_capture() delegate here.
// Returns true on exit-code 0; populates stderr_out (may be nullptr to discard).
// ─────────────────────────────────────────────────────────────────────────────

static bool run_process(const QString& program, const QStringList& args, const QStringList& env_vars,
                        QString* stderr_out, Stop stop = Stop::Stoppable) {
    if (stop == Stop::Stoppable && g_stopping.load()) { // (said once, by stop())
        if (stderr_out)
            *stderr_out = QStringLiteral("stopped: finterm is quitting");
        return false;
    }
    const int timeout_ms = command_timeout_ms();
    if (timeout_ms <= 0) {
        LOG_WARN("PythonSetup", QString("Not run, setup time limit reached: %1 %2").arg(program, args.join(' ')));
        if (stderr_out)
            *stderr_out = QStringLiteral("setup time limit reached");
        return false;
    }
    QProcess proc;

    if (!env_vars.isEmpty()) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        for (const auto& var : env_vars) {
            const int eq = var.indexOf('=');
            if (eq > 0)
                env.insert(var.left(eq), var.mid(eq + 1));
        }
        proc.setProcessEnvironment(env);
    }

    prepare(proc);
    QElapsedTimer ran;
    ran.start();
    proc.start(program, args);
    if (!wait_for(proc, timeout_ms, stop)) {
        QString why;
        if (proc.error() == QProcess::FailedToStart)
            why = QStringLiteral("could not start");
        else if (stop == Stop::Stoppable && g_stopping.load())
            why = QStringLiteral("stopped after %1 s: finterm is quitting").arg(ran.elapsed() / 1000);
        else
            why = QStringLiteral("timed out after %1 s, stopped").arg(ran.elapsed() / 1000);
        LOG_WARN("PythonSetup", QString("%1: %2 %3").arg(why, program, args.join(' ')));
        if (stderr_out)
            *stderr_out = why;
        return false;
    }

    if (stderr_out)
        *stderr_out = QString::fromUtf8(proc.readAllStandardError());

    return proc.exitCode() == 0;
}

// ─────────────────────────────────────────────────────────────────────────────
// Helper: run command (synchronous, used on background threads)
// ─────────────────────────────────────────────────────────────────────────────

bool PythonSetupManager::run_command(const QString& program, const QStringList& args, const QStringList& env_vars,
                                     bool unstoppable) const {
    if (!unstoppable && g_stopping.load())
        return false; // (said once, by stop())
    LOG_INFO("PythonSetup", QString("Running: %1 %2").arg(program, args.join(' ')));

    QString stderr_out;
    const bool ok =
        run_process(program, args, env_vars, &stderr_out, unstoppable ? Stop::Unstoppable : Stop::Stoppable);
    if (!ok && (unstoppable || !g_stopping.load())) { // (a stop is not a failure)
        LOG_ERROR("PythonSetup", QString("Command failed: %1\nStderr: %2").arg(program, stderr_out.left(500)));
    }
    return ok;
}

// ─────────────────────────────────────────────────────────────────────────────
// Helper: run command, capture stderr (used for per-package failure diagnosis)
// ─────────────────────────────────────────────────────────────────────────────

bool PythonSetupManager::run_command_capture(const QString& program, const QStringList& args,
                                             const QStringList& env_vars, QString& stderr_out) const {
    return run_process(program, args, env_vars, &stderr_out);
}

// ─────────────────────────────────────────────────────────────────────────────
// Helper: download file
// ─────────────────────────────────────────────────────────────────────────────

QString PythonSetupManager::download_file(const QString& url, const QString& dest_path) const {
#ifdef _WIN32
    // Windows 10 1803+ ships curl.exe in System32. Try it first — clear errors,
    // --retry support, and starts much faster than spawning PowerShell.
    bool downloaded = false;

    {
        // Probe for curl.exe availability (3-second timeout)
        QString unused;
        if (run_process("curl.exe", {"--version"}, {}, &unused)) {
            QString curl_err;
            downloaded = run_process("curl.exe",
                                     {"-L", "--fail", "--retry", "3", "--connect-timeout", "30", "-o", dest_path, url},
                                     {}, &curl_err);
            if (!downloaded)
                LOG_WARN("PythonSetup", "curl.exe failed, falling back to PowerShell: " + curl_err.left(300));
        }
    }

    if (!downloaded) {
        // Fallback: PowerShell Invoke-WebRequest
        QString ps_err;
        const QString ps_cmd =
            QString("[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; "
                    "Invoke-WebRequest -Uri '%1' -OutFile '%2' -UseBasicParsing")
                .arg(url, dest_path);
        if (!run_process("powershell", {"-NoProfile", "-NonInteractive", "-Command", ps_cmd}, {}, &ps_err)) {
            if (ps_err.isEmpty())
                ps_err = "unknown error (no stderr)";
            return "Download failed. Check your internet connection.\nDetail: " + ps_err.left(300);
        }
    }
#else
    // Verify curl is available before launching — gives a clear error
    // instead of a cryptic "failed to start" message.
    {
        QProcess which;
        prepare(which);
        which.start("which", {"curl"});
        if (!wait_for(which, 3000) || which.exitCode() != 0) {
            return "curl not found. Install it first:\n"
                   "  Ubuntu/Debian: sudo apt install curl\n"
                   "  Fedora/RHEL:   sudo dnf install curl\n"
                   "  macOS:         brew install curl  (or use system curl)";
        }
    }
    QProcess proc;
    prepare(proc);
    // --retry 3: automatic retry on transient network errors
    // --connect-timeout 30: fail fast if server unreachable
    proc.start("curl", {"-L", "--fail", "--retry", "3", "--connect-timeout", "30", "-o", dest_path, url});
    if (!wait_for(proc, 15 * 60 * 1000))
        return g_stopping.load() ? "Download stopped: finterm is quitting" : "Download timed out";
    if (proc.exitCode() != 0) {
        return "curl failed: " + QString::fromUtf8(proc.readAllStandardError()).left(200);
    }
#endif

    if (!QFileInfo::exists(dest_path)) {
        return "Downloaded file not found: " + dest_path;
    }
    return {};
}

// ─────────────────────────────────────────────────────────────────────────────
// Requirements hash tracking
// Detects when requirements files change across app versions so packages
// can be re-synced without a full reinstall.
// ─────────────────────────────────────────────────────────────────────────────

QString PythonSetupManager::compute_requirements_hash(const QString& filename) const {
    // Return cached hash — requirements files never change at runtime.
    {
        QMutexLocker lock(&cache_mutex_);
        auto it = cached_req_hashes_.find(filename);
        if (it != cached_req_hashes_.end())
            return it.value();
    }

    QString path = find_requirements_file(filename);
    if (path.isEmpty())
        return {};

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QByteArray content = file.readAll();
    QString hash = QString(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
    QMutexLocker lock(&cache_mutex_);
    cached_req_hashes_.insert(filename, hash);
    return hash;
}

// ─────────────────────────────────────────────────────────────────────────────
// Emit progress (thread-safe)
// ─────────────────────────────────────────────────────────────────────────────

void PythonSetupManager::emit_progress(const QString& step, int pct, const QString& msg, bool err, bool partial) {
    if (err && g_stopping.load())
        return; // a step cut short by the quit, not one that failed
    SetupProgress p{step, pct, msg, err, partial};
    LOG_INFO("PythonSetup", QString("[%1 %2%] %3").arg(step).arg(pct).arg(msg));
    QMetaObject::invokeMethod(this, [this, p]() { emit progress_changed(p); }, Qt::QueuedConnection);
}

} // namespace finterm::python
