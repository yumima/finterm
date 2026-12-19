// src/services/algo_trading/AlgoTradingService.h
#pragma once
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QObject>

#include <functional>

namespace finterm::services::algo {

/// ALGO's Python side: saved strategies (scripts/algo_trading/strategy_store.py) and the scanner
/// (scanner_engine.py). Both read rules with base/rules.py, the evaluator a backtest of them uses.
class AlgoTradingService : public QObject {
    Q_OBJECT
  public:
    static AlgoTradingService& instance();

    void save_strategy(const AlgoStrategy& strategy);
    void list_strategies();
    void delete_strategy(const QString& id);

    /// Paper trading: a frozen copy of `strategy` on `symbol` from today (paper_started, then paper_loaded).
    void start_paper(const AlgoStrategy& strategy, const QString& symbol, const QString& cost_preset, double capital);
    void list_paper();
    void stop_paper(const QString& id);

    /// The symbols whose latest `timeframe` bar meets `conditions` (joined by `logic`).
    /// Factor research (factor_research.py run): reply in factor_result, failure as error_occurred("factor").
    void run_factor(const QJsonObject& params);
    void run_scan(const QJsonArray& conditions, const QString& logic, const QStringList& symbols,
                  const QString& timeframe);

    /// Open BACKTEST with `strategy` as its rule set on `symbol` at the strategy's timeframe and stops, and run it.
    /// Empty when handed over; otherwise why not (nothing is sent).
    [[nodiscard]] static QString send_to_backtest(const AlgoStrategy& strategy, const QString& symbol);

    /// The strategy library, in file order (read once from the app's resources).
    static const QVector<AlgoTemplate>& library();

  signals:
    void strategy_saved(QString id);
    void strategy_deleted(QString id);
    void paper_started(QString id);
    void paper_loaded(QVector<finterm::services::algo::AlgoPaperTrade> trades);
    void strategies_loaded(QVector<finterm::services::algo::AlgoStrategy> strategies);
    void scan_result(QJsonObject data);
    void factor_result(QJsonObject data);
    /// context: save_strategy | list_strategies | delete_strategy | start_paper | list_paper | stop_paper | scan
    void error_occurred(QString context, QString message);

  private:
    explicit AlgoTradingService(QObject* parent = nullptr);
    Q_DISABLE_COPY(AlgoTradingService)

    /// Runs `script` and hands `done` its JSON reply when it reports success; otherwise error_occurred(context).
    /// `job`: minutes, not seconds (a scan fetching many symbols): the job lane and its deadline.
    void run_python(const QString& script, const QStringList& args, const QString& context,
                    std::function<void(const QJsonObject&)> done, bool job = false);
};

} // namespace finterm::services::algo
