// src/python/PythonSetupManager.h
//
// First-run Python environment bootstrapping — UV-first approach.
//
// Flow:
//   1. Download UV standalone binary (~13MB) — single download, no pip/get-pip.py
//   2. uv python install 3.12                — UV handles Python download internally
//   3. uv venv venv-numpy1 + venv-numpy2     — PARALLEL venv creation
//   4. uv pip install requirements            — PARALLEL package install (UV is 10-100x faster than pip)
//
// Estimated setup time: 3-5 minutes.
#pragma once

#include <QMap>
#include <QMutex>
#include <QObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <atomic>

namespace finterm::python {

/// Status returned by check_status()
struct SetupStatus {
    bool uv_installed = false;
    bool python_installed = false;
    bool venv_numpy1_created = false; // venv directory and python exe exist
    bool venv_numpy2_created = false;
    bool venv_numpy1_ready = false; // venv created AND current requirements hash matches marker
    bool venv_numpy2_ready = false;
    bool needs_setup = true;
    bool needs_package_sync = false; // infra OK but ≥1 venv has a stale requirements hash
    QString python_version;
    QString install_dir;
};

/// Progress emitted during setup
struct SetupProgress {
    QString step;     // "uv", "python", "venv", "packages-numpy1", "packages-numpy2", "complete"
    int progress = 0; // 0-100 — default-initialized to prevent garbage reads
    QString message;
    bool is_error = false;
    bool partial = false; // the step ended, without some of its packages
};

class PythonSetupManager : public QObject {
    Q_OBJECT
  public:
    static PythonSetupManager& instance();

    /// Check current installation status (fast, synchronous)
    SetupStatus check_status() const;

    /// Run the full setup (async, emits progress signals)
    void run_setup();

    /// finterm is quitting: a run in progress stops — its command ended, no
    /// new one started — and none starts after. Its tasks are on Qt's global
    /// pool, which ~QCoreApplication waits for: a run left going kept the
    /// quit finterm alive, windowless, until its installs were done (a first
    /// setup: 10–20 min). Nothing it did not finish is marked ready, so the
    /// next start completes it. Once; any thread.
    void stop();

    /// Packages the last run_setup() could not install. Setup still succeeds
    /// without them, but runs again at the next start. Thread-safe.
    QStringList failed_packages() const;

    /// True from run_setup() until its setup_complete — while packages are
    /// still going in (a first run, or an update's package sync) and what
    /// they provide (yt-dlp, …) may not be there yet. Counts runs, so a
    /// second run_setup() keeps it true until both are done. Any thread.
    bool is_running() const { return runs_.load() > 0; }

    /// True while a run is installing venv-numpy2's packages (yt-dlp's
    /// venv) or is about to: what it installs isn't missing, it's on its way.
    /// False for a run that leaves venv-numpy2 alone. Any thread.
    bool installing_numpy2() const { return numpy2_runs_.load() > 0; }

    /// Get the install directory (the data root, AppPaths::root)
    QString install_dir() const;

    /// Get UV executable path
    QString uv_path() const;

    /// Get Python executable path for a given venv
    QString python_path(const QString& venv_name = "venv-numpy2") const;
    /// What a venv is installed from: the lock for this computer
    /// ("locks/requirements-numpy1-macos-x64.lock"), or the requirements file
    /// where no lock is made for the platform. Its hash is the venv's marker.
    QString package_spec(const QString& venv_name) const;
    /// "requirements-numpy1.txt" / "requirements-numpy2.txt".
    static QString requirements_for(const QString& venv_name);
    /// "linux-x64", "windows-x64", "macos-arm64", "macos-x64"; empty elsewhere.
    static QString lock_platform();

    /// macOS: the folder holding the OpenMP runtime (libomp.dylib) a venv
    /// already has — PyTorch's, else scikit-learn's. xgboost and lightgbm
    /// look for it only where Homebrew puts it (their LC_RPATH), so without
    /// this they don't load on a Mac without Homebrew. Its processes get it
    /// as DYLD_LIBRARY_PATH (openmp_environment), so every library asking
    /// for libomp.dylib in one process shares the one copy, as OpenMP
    /// requires. Empty elsewhere, or when the venv has none.
    QString openmp_dir(const QString& venv_name) const;
    /// Adds openmp_dir(venv_name) to `env`'s DYLD_LIBRARY_PATH (macOS), or
    /// takes finterm's away when the venv has none (another venv's copy must
    /// never load beside this one's).
    void openmp_environment(QProcessEnvironment& env, const QString& venv_name) const;

    /// Get the UV-managed Python executable (not venv)
    QString base_python_path() const;

  signals:
    void progress_changed(const SetupProgress& progress);
    void setup_complete(bool success, const QString& error);

  private:
    explicit PythonSetupManager(QObject* parent = nullptr);
    Q_DISABLE_COPY_MOVE(PythonSetupManager)

    void emit_progress(const QString& step, int pct, const QString& msg, bool err = false, bool partial = false);

    // Installation steps
    bool download_uv();
    bool install_python_via_uv();
    bool create_venv(const QString& venv_name);
    bool install_packages(const QString& venv_name, const QString& requirements_file);
    QString find_requirements_file(const QString& filename) const;

    // Helpers
    // Shared UV env vars applied to every uv invocation. Returns:
    //   UV_PYTHON_INSTALL_DIR   — keep Python under our install dir
    //   UV_CACHE_DIR            — wheels cached beside the app so reinstalls reuse them
    //   UV_LINK_MODE=hardlink   — hardlink wheels from cache → venv (no copy) when same FS
    //   UV_COMPILE_BYTECODE=1   — pay .pyc cost once at install, not at first import
    //   UV_CONCURRENT_DOWNLOADS / UV_CONCURRENT_INSTALLS — bump UV's defaults
    //   UV_HTTP_TIMEOUT=120     — tolerate slow CDN edges without failing the bulk pass
    QStringList uv_env_extra() const;

    // `unstoppable`: run to its end though finterm is quitting (stop()) — for
    // a step that must not be left half done.
    bool run_command(const QString& program, const QStringList& args, const QStringList& env_vars = {},
                     bool unstoppable = false) const;
    // Like run_command but captures stderr — used for per-package failure diagnosis.
    bool run_command_capture(const QString& program, const QStringList& args, const QStringList& env_vars,
                             QString& stderr_out) const;
    QString download_file(const QString& url, const QString& dest_path) const;

    // Two-pass resilient package install helpers
    QStringList read_packages_from_file(const QString& req_path) const;
    QStringList install_packages_individually(const QString& venv_name, const QStringList& packages,
                                              const QStringList& env_vars, const QString& step_key,
                                              const QStringList& extra_args = {});

    // Hash-based marker helpers — marker stores the SHA-256 of the requirements
    // file used for the last successful install; stale or absent → reinstall.
    QString compute_requirements_hash(const QString& filename) const;
    QString read_marker_hash(const QString& venv_name) const;
    void write_marker_hash(const QString& venv_name, const QString& req_hash) const;

    // Slow-path package verification via `uv pip list` — checks every package
    // in requirements_file is actually present in the given venv.
    bool verify_packages_installed(const QString& venv_name, const QString& requirements_file) const;

    // Pinned to an exact patch so `uv python install <ver>` resolves to the
    // same build on every machine. Previously set to "3.12" which let uv pick
    // the latest patch, producing non-reproducible installs and contributing
    // to confusion during crash triage (see issue #215).
    static constexpr const char* kPythonVersion = "3.12.7";
    static constexpr const char* kUvVersion = "0.7.12"; // with its hashes: download_uv()

  public:
    /// What a first setup takes, as the setup screen and the docs say it:
    /// both environments (bytecode compiled) and the download cache they
    /// share files with, measured by a full --selftest on Linux 2026-11-29:
    /// numpy1 2.7 GB, numpy2 5.2 GB, 7.9 GB in all; 17.5 minutes. The release
    /// self-tests print each system's figure.
    static constexpr const char* kSetupSizeText = "about 8 GB";
    static constexpr const char* kSetupTimeText = "10–20 minutes";
    /// The free space a setup run asks for: each missing environment, with
    /// room to unpack, and a package update (a new PyTorch is ~1 GB). A
    /// first setup: 10 GB — what the setup screen and the docs say.
    static constexpr qint64 kGiB = 1024LL * 1024 * 1024;
    static constexpr qint64 kNumpy1DiskNeeded = 7 * kGiB / 2; // 2.7 GB measured
    static constexpr qint64 kNumpy2DiskNeeded = 11 * kGiB / 2; // 5.2 GB measured
    static constexpr qint64 kSyncDiskNeeded = 1 * kGiB;
    /// What a first setup asks to have free (the three above), as said.
    static constexpr const char* kSetupFreeText = "10 GB";
    static_assert(kNumpy1DiskNeeded + kNumpy2DiskNeeded + kSyncDiskNeeded == 10 * kGiB,
                  "kSetupFreeText (and the README, the site, the release notes) say 10 GB");
    /// The free-space check: empty when `need` bytes are free, else what to tell the user.
    QString disk_space_problem(qint64 need) const;
    /// Where package_spec(venv) is on disk; empty when it isn't there.
    QString package_spec_path(const QString& venv_name) const { return find_requirements_file(package_spec(venv_name)); }

  private:

    std::atomic<int> runs_{0};        ///< run_setup() calls not yet complete
    std::atomic<int> numpy2_runs_{0}; ///< those still to install venv-numpy2

    mutable QMutex failed_mutex_; // both venvs install in parallel
    QStringList failed_packages_;
    QString install_error_; ///< why the first package of this run failed, in the tool's words

    // Session-lifetime caches — requirements files never change at runtime.
    mutable QString cached_python_path_;               // cleared after fresh Python install
    mutable QMap<QString, QString> cached_req_paths_;  // filename → resolved absolute path
    mutable QMap<QString, QString> cached_req_hashes_; // filename → SHA-256 hex
    mutable QMutex cache_mutex_;                       // both caches: the venvs install on two threads
};

} // namespace finterm::python
