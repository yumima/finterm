// src/services/ai_quant_lab/AIQuantLabService.h
#pragma once
#include "python/PythonRunner.h"
#include "services/ai_quant_lab/AIQuantLabTypes.h"

#include <QHash>
#include <QJsonArray>
#include <QMap>
#include <QObject>
#include <QPointer>

#include <atomic>
#include <functional>
#include <memory>

namespace finterm::services::quant {

/// Singleton service for AI Quant Lab — dispatches to 18+ Python modules.
///
/// Request-scoped runs: while a RequestScope lives, every script the calls
/// below start is tagged with its request id and cancel token. A tagged run
/// answers through request_finished / request_failed only (never through
/// result_ready / error_occurred), so a reply reaches exactly the view that
/// asked for it, however late it arrives; raising the token stops the script
/// (queued: never spawned; running: killed). Untagged calls behave as before.
///
///   const quint64 id = AIQuantLabService::next_request_id();
///   auto cancel = std::make_shared<std::atomic<bool>>(false);
///   { AIQuantLabService::RequestScope scope(id, cancel); svc.gs_greeks(params); }
///   // later: request_finished(id, "gs_quant", "greeks", data)
class AIQuantLabService : public QObject {
    Q_OBJECT
  public:
    static AIQuantLabService& instance();

    /// A fresh, app-wide unique request id (never 0).
    static quint64 next_request_id();

    /// Tags the runs started on the GUI thread while it lives (see above).
    /// Scopes do not nest: an inner scope replaces the outer one until it ends.
    class RequestScope {
      public:
        RequestScope(quint64 request_id, std::shared_ptr<std::atomic<bool>> cancel);
        ~RequestScope();
        RequestScope(const RequestScope&) = delete;
        RequestScope& operator=(const RequestScope&) = delete;
        /// Scripts started (or answered from cache) under this scope so far.
        int dispatched() const;

      private:
        quint64 prev_id_ = 0;
        std::shared_ptr<std::atomic<bool>> prev_cancel_;
        int prev_dispatched_ = 0;
    };

    // ── Generic module execution ────────────────────────────────────────────
    /// Run any quant module by ID with JSON params
    void run_module(const QString& module_id, const QString& command, const QJsonObject& params);

    // ── Qlib core ───────────────────────────────────────────────────────────
    void run_backtest(const QJsonObject& params);

    // ── RL Trading ──────────────────────────────────────────────────────────
    void train_rl_agent(const QJsonObject& params);

    // ── GS Quant ────────────────────────────────────────────────────────────
    void gs_risk_metrics(const QJsonObject& params);
    void gs_portfolio_analytics(const QJsonObject& params);
    void gs_greeks(const QJsonObject& params);
    void gs_var_analysis(const QJsonObject& params);
    void gs_stress_test(const QJsonObject& params);
    void gs_backtest(const QJsonObject& params);
    void gs_statistics(const QJsonObject& params);
    void gs_component_var(const QJsonObject& params);

    // ── Functime ────────────────────────────────────────────────────────────
    void functime_forecast(const QJsonObject& params);
    void functime_anomaly_detection(const QJsonObject& params);
    void functime_seasonality(const QJsonObject& params);
    void functime_metrics(const QJsonObject& params);
    void functime_confidence_intervals(const QJsonObject& params);
    void functime_stationarity(const QJsonObject& params);

    // ── Statsmodels ─────────────────────────────────────────────────────────
    void sm_ols(const QJsonObject& params);
    void sm_arima(const QJsonObject& params);
    void sm_stationarity_tests(const QJsonObject& params);
    void sm_acf_pacf(const QJsonObject& params);
    void sm_granger_causality(const QJsonObject& params);
    void sm_descriptive(const QJsonObject& params);
    void sm_cointegration(const QJsonObject& params);
    void sm_rolling_ols(const QJsonObject& params);
    void sm_regime_switching(const QJsonObject& params);
    void sm_pca(const QJsonObject& params);
    void sm_decompose(const QJsonObject& params);

    // ── Fortitudo ───────────────────────────────────────────────────────────
    void fort_portfolio_metrics(const QJsonObject& params);
    void fort_covariance_matrix(const QJsonObject& params);
    void fort_mean_variance_optimize(const QJsonObject& params);
    void fort_mean_cvar_optimize(const QJsonObject& params);
    void fort_efficient_frontier(const QJsonObject& params);
    void fort_exp_decay_probabilities(const QJsonObject& params);

    // ── GluonTS ─────────────────────────────────────────────────────────────
    void gluon_probabilistic_forecast(const QJsonObject& params);
    void gluon_quantile_forecast(const QJsonObject& params);
    void gluon_distribution_fit(const QJsonObject& params);
    void gluon_evaluate_forecast(const QJsonObject& params);
    void gluon_seasonal_naive(const QJsonObject& params);

    // ── Deep Agent (LangGraph multi-agent) ──────────────────────────────────
    /// Deep Agent: one research task (deepagents/cli.py), with the model of `config` or the
    /// app's agent profile, and finterm's own read-only tools.
    void run_deep_agent(const QJsonObject& params);
    /// The model an agent runs with: the profile given, else the "agent" profile, else the chat's.
    /// {} when none is set up.
    static QJsonObject llm_config(const QString& profile_id = {});

    // ── RD-Agent (autonomous factor/model research) ──────────────────────────
    // A job is a process of its own (rdagents/worker.py), kept here until it ends; one at a
    // time. The log viewer and the MCP server are processes kept the same way.
    void rd_agent_check_status();
    void rd_agent_start_factor_mining(const QJsonObject& params);
    void rd_agent_start_model_optimization(const QJsonObject& params);
    void rd_agent_start_quant_research(const QJsonObject& params);
    void rd_agent_get_discovered_factors(const QString& task_id);
    void rd_agent_list_tasks(const QString& status_filter = {});
    void rd_agent_stop_task(const QString& task_id);
    void rd_agent_resume_task(const QString& task_id, const QJsonObject& config = {});
    void rd_agent_start_ui();
    void rd_agent_start_mcp_server(int port = kMcpPort);
    void rd_agent_stop_mcp_server();
    void rd_agent_mcp_status();

    // ── Advanced ────────────────────────────────────────────────────────────
    void train_advanced_model(const QJsonObject& params);

    // ── Factor Discovery ────────────────────────────────────────────────────
    void factor_get_library();
    void factor_get_data(const QJsonObject& params);
    void factor_get_calendar(const QJsonObject& params);
    void factor_get_instruments();

    // ── Model Library ───────────────────────────────────────────────────────
    void model_list();
    void model_train(const QJsonObject& params);
    void model_backtest(const QJsonObject& params);
    void model_check_status();

    // ── Live Signals ────────────────────────────────────────────────────────
    void signals_get_data(const QJsonObject& params);
    void signals_get_factor_analysis(const QJsonObject& params);
    void signals_get_feature_importance(const QJsonObject& params);

    // ── HFT ─────────────────────────────────────────────────────────────────
    void hft_create_orderbook(const QJsonObject& params);
    void hft_snapshot(const QJsonObject& params);
    void hft_market_making_quotes(const QJsonObject& params);
    void hft_detect_toxic(const QJsonObject& params);
    void hft_execute_order(const QJsonObject& params);

    // ── Meta Learning ───────────────────────────────────────────────────────
    void meta_list_models();
    void meta_run_selection(const QJsonObject& params);
    void meta_create_ensemble(const QJsonObject& params);
    void meta_tune_hyperparameters(const QJsonObject& params);
    void meta_get_results();

    // ── Online Learning ─────────────────────────────────────────────────────
    void online_list_models();
    void online_create_model(const QJsonObject& params);
    void online_train(const QJsonObject& params);
    void online_predict(const QJsonObject& params);
    void online_performance(const QJsonObject& params);

    // ── Rolling Retraining ──────────────────────────────────────────────────
    void rolling_create_schedule(const QJsonObject& params);
    void rolling_execute_retrain(const QJsonObject& params);
    void rolling_list_schedules();
    void rolling_preview_tasks(const QJsonObject& params);
    void rolling_delete_schedule(const QJsonObject& params);

    // ── Feature Engineering ─────────────────────────────────────────────────
    void feature_compute(const QJsonObject& params);
    void feature_select_by_ic(const QJsonObject& params);
    void feature_evaluate_expression(const QJsonObject& params);

    // ── Portfolio Optimization ──────────────────────────────────────────────
    void portopt_run(const QString& method, const QJsonObject& params);

    // ── Factor Evaluation ───────────────────────────────────────────────────
    void evaluation_ic(const QJsonObject& params);
    void evaluation_report(const QJsonObject& params);
    void evaluation_risk_metrics(const QJsonObject& params);

    // ── Strategy Builder ────────────────────────────────────────────────────
    void strategy_create(const QString& type, const QJsonObject& params);
    void strategy_portfolio_metrics(const QJsonObject& params);

    // ── Data Processors ─────────────────────────────────────────────────────
    void dataproc_list_processors();
    void dataproc_create_pipeline(const QJsonObject& params);
    void dataproc_process_data(const QJsonObject& params);

    // ── Quant Reporting ─────────────────────────────────────────────────────
    void reporting_ic_analysis(const QJsonObject& params);
    void reporting_model_performance(const QJsonObject& params);
    void reporting_cumulative_returns(const QJsonObject& params);
    void reporting_risk_report(const QJsonObject& params);
    void reporting_factor_quantiles(const QJsonObject& params);

  signals:
    void result_ready(QString module_id, QString command, QJsonObject data);
    void error_occurred(QString module_id, QString message);
    /// Reply of a tagged run (RequestScope). `data` is the script's JSON object.
    void request_finished(quint64 request_id, QString module_id, QString command, QJsonObject data);
    /// A tagged run failed (process error, script error envelope, cancelled, timed out).
    void request_failed(quint64 request_id, QString module_id, QString message);
    /// A local qlib dataset was built, updated or downloaded (tagged or not):
    /// every dataset bar reads the list again.
    void datasets_changed(QString module_id, QString command, QJsonObject data);
    /// Emitted during a streaming training run (currently: rl_trading/train).
    void training_progress(QString module_id, int step, int total, double reward_mean, double loss);
    void training_log(QString module_id, QString line, bool is_stderr);
    /// A process this service kept (the log viewer, the MCP server) has ended.
    void service_stopped(QString command);

  private:
    explicit AIQuantLabService(QObject* parent = nullptr);
    Q_DISABLE_COPY(AIQuantLabService)

    void run_python(const QString& script, const QStringList& args, const QString& module_id, const QString& command);
    void run_python_cached(const QString& script, const QStringList& args, const QString& module_id,
                           const QString& command, int ttl_sec);

    /// The request the next run belongs to (0 = untagged), and its cancel token; counts the dispatch.
    struct Tag {
        quint64 id = 0;
        std::shared_ptr<std::atomic<bool>> cancel;
    };
    Tag take_tag();
    /// Completion of a run: tagged → request_finished / request_failed, else result_ready / error_occurred.
    void emit_done(const Tag& tag, const QString& module_id, const QString& command, const QJsonObject& data);
    void emit_failed(const Tag& tag, const QString& module_id, const QString& message);

    quint64 scope_id_ = 0;                          ///< RequestScope in force (GUI thread)
    std::shared_ptr<std::atomic<bool>> scope_cancel_;
    int scope_dispatched_ = 0;

    void start_rd_job(const QString& command, const QString& type, QJsonObject params);
    bool running_service(const QString& command);
    void start_service(const QString& command, const QString& script, const QStringList& args,
                       std::function<void()> on_stopped);

    static constexpr int kListTtlSec = 5 * 60;
    static constexpr int kMcpPort = 18765;

    struct Service {
        quint64 handle = 0;
        QJsonObject answer; // what it said when it was ready
        bool stopping = false;
    };
    QMap<QString, quint64> rd_jobs_;   // task id -> its process
    QHash<QString, Service> services_; // by the command that starts it
    QHash<QString, QString> script_map_;
};

} // namespace finterm::services::quant
