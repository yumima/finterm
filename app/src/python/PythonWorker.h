#pragma once

#include <QDeadlineTimer>
#include <QHash>
#include <QIODevice>
#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QVector>

#include <algorithm>
#include <functional>

namespace finterm::python {

/// Persistent yfinance worker — long-lived Python process running
/// `yfinance_data.py --daemon --socket <path>`. Avoids the 2–3 second
/// yfinance/pandas import cost that every `PythonRunner::run()` spawn pays.
///
/// IPC: Unix domain socket (QLocalSocket / AF_UNIX). The process stdin/stdout
/// is used only for the one-time ready handshake; all subsequent communication
/// flows through the socket, enabling concurrent requests without the
/// head-of-line blocking inherent in a pipe.
///
/// Daemon concurrency: ThreadPoolExecutor inside the Python daemon
/// (6 network workers + 2 compute workers). Multiple requests can be
/// in-flight simultaneously. Interactive requests (quote, info, historical,
/// compute_technicals, …) are sent to the daemon immediately. Background
/// batch actions (batch_all, batch_quotes, batch_sparklines) share one
/// background slot; at most one request per action waits behind it, and a
/// later submission merges into that one (lists unioned, every callback
/// answered — callers keep their own symbols). Nothing is dropped.
class PythonWorker : public QObject {
    Q_OBJECT
  public:
    using Callback = std::function<void(bool ok, QJsonObject result, QString error)>;

    /// Whether the worker has been built — asked at quit, so stopping it never
    /// builds it.
    static bool exists();
    static PythonWorker& instance();

    bool is_ready() const { return ready_; }

    /// Begin spawning the persistent yfinance daemon now. The first
    /// submit() would do this anyway, but calling it at app start lets
    /// the ~1–3 s yfinance/pandas import cost overlap with the GUI's
    /// first paint instead of stalling the dashboard's first refresh.
    /// Idempotent; no-op if already starting or running.
    void warm_up() { ensure_started(); }
    /// Start the daemon again — it reads its environment (the proxy) once,
    /// at launch. Asynchronous: the old one is asked to stop (killed after
    /// 3 s) and the new one launched when it has; requests in flight are
    /// answered as failed. A no-op after stop().
    void restart();

    void submit(const QString& action, const QJsonObject& payload, Callback cb, int timeout_ms = 0);

    static constexpr int kNetworkActionTimeoutMs = 10'000;
    static constexpr int kMaxMergedTimeoutMs = 20'000; // a merged background request's budget cap
    static constexpr int kBackgroundBackoffMs = 5'000; // pause after a failed background sweep
    /// A request's timeout counts from when a daemon worker starts it (its
    /// {"started"} frame), not while it waits behind other requests: a burst
    /// of lookups is our queue, not the source failing to answer. Until it
    /// starts it may wait this much longer — the daemon is wedged past that
    /// (bursts measured 6–8 s of queue; a wedged daemon fails within 30 s).
    static constexpr int kDaemonQueueMs = 20'000;
    static constexpr int kReadyTimeoutMs = 15'000;      ///< a relaunched daemon must say ready within this
    static constexpr int kFirstReadyTimeoutMs = 45'000; ///< a session's first start: cold imports
    /// The longest one request with `budget_ms` can hold its caller: budget +
    /// queue to start, then the budget again from its {"started"} frame, plus
    /// the wait for the daemon — a first start, or one relaunch of ours
    /// (restart(): ready, then the request sent again in full). A hub topic
    /// fed by such a request must outwait it.
    static constexpr int max_hold_ms(int budget_ms) {
        return 2 * budget_ms + kDaemonQueueMs +
               std::max(kFirstReadyTimeoutMs, kReadyTimeoutMs + 2 * budget_ms + kDaemonQueueMs);
    }
    /// The longest a background request (batch_all / batch_quotes /
    /// batch_sparklines) can hold its caller: the one slot's request and one
    /// queued of another action ahead of it, each maybe followed by the
    /// failure backoff, then its own — every budget capped at
    /// kMaxMergedTimeoutMs — plus the wait for the daemon: a first start, or
    /// one relaunch of ours (restart(): ready, then the request sent again).
    /// A hub topic fed by one must outwait this.
    static constexpr int kMaxBackgroundHoldMs =
        3 * (2 * kMaxMergedTimeoutMs + kDaemonQueueMs) + 2 * kBackgroundBackoffMs +
        std::max(kFirstReadyTimeoutMs, kReadyTimeoutMs + 2 * kMaxMergedTimeoutMs + kDaemonQueueMs); // 265 s

    /// The daemon sends an action's {"error": …} as ok:false WITH its body
    /// (yfinance_data._reply_for). The body says whether it was a refusal
    /// ("transient"); a failure without a body (timeout, no daemon) is one.
    static bool reply_is_transient(bool ok, const QJsonObject& result) {
        return result.contains(QStringLiteral("error")) ? result.value(QStringLiteral("transient")).toBool() : !ok;
    }
    static constexpr int kComputeActionTimeoutMs = 30'000;

    void stop();

  signals:
    /// The daemon's socket connected — first start or a restart. Push-style
    /// state the daemon held (stream subscriptions) is gone and must be re-sent.
    void daemon_connected();
    /// An unsolicited frame {"event": <name>, …} — today only "ticks", the
    /// price stream (yfinance_data._QuoteStreamer).
    void event_frame(const QString& event, const QJsonObject& frame);

  private:
    PythonWorker();
    ~PythonWorker() override;

    // Declare Pending before any method that uses it.
    struct Pending {
        QString action;
        QJsonObject payload;
        Callback cb;
        QVector<Callback> also; // callers merged into this background request
        QTimer* deadline = nullptr;
        int budget_ms = 0;    // the caller's timeout, run from the daemon's "started"
        bool started = false; // a daemon worker took it up
    };

    void ensure_started();
    void launch_process();
    void on_process_finished(int exit_code, QProcess::ExitStatus status);
    void on_process_error(QProcess::ProcessError err);
    void on_ready_read();                             // stdout: ready handshake only
    void on_socket_data();                            // socket: all response frames
    void try_drain_frames();                          // parse frames from socket_buf_
    void dispatch_queued();                           // called after socket connects
    void on_background_complete(bool failed = false); // send next queued background action (backs off after a failure)
    void send_to_daemon(int id, Pending p);
    void fail_all_pending(const QString& reason);

    static bool is_background_action(const QString& action);
    /// Union of two background payloads (list fields merged, others newest).
    static QJsonObject merge_background_payload(const QJsonObject& a, const QJsonObject& b);
    static void answer(Pending& p, bool ok, const QJsonObject& result, const QString& err);
    QTimer* make_deadline(int id, const QString& action, int timeout_ms);

    QProcess* proc_ = nullptr;
    /// The connection to the daemon: a QLocalSocket (Unix domain socket) or,
    /// on Windows, a QTcpSocket to loopback — see use_tcp_.
    QIODevice* socket_ = nullptr;
    bool restarting_ = false; ///< restart() asked the daemon to stop; relaunch on its exit
    QString socket_path_;
    /// Loopback TCP instead of a Unix domain socket. Always on Windows, where
    /// Python has no AF_UNIX; FINTERM_DAEMON_TCP=1 forces it elsewhere so the
    /// Windows path can be exercised on Linux.
    bool use_tcp_ = false;
    QString tcp_token_; ///< sent as the first frame; the daemon serves no one else
    bool socket_connected() const;
    void socket_close();
    bool ready_ = false;
    bool shutting_down_ = false;
    int restart_count_ = 0;
    static constexpr int kMaxRestarts = 5;
    bool stopped_ = false;

    QHash<int, Pending> in_flight_;
    QDeadlineTimer bg_backoff_{0}; // no background sends until it expires (monotonic)
    QVector<QPair<int, Pending>> queue_;
    int next_id_ = 1;

    QByteArray read_buf_;   // stdout handshake buffer
    QByteArray socket_buf_; // socket response buffer

    QTimer ready_watchdog_;
};

} // namespace finterm::python
