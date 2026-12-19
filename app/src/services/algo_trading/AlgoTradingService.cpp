// src/services/algo_trading/AlgoTradingService.cpp
#include "services/algo_trading/AlgoTradingService.h"

#include "core/config/AppPaths.h"
#include "core/events/EventBus.h"
#include "core/logging/Logger.h"
#include "python/PythonRunner.h"
#include "services/backtesting/BacktestingService.h"
#include "services/backtesting/BacktestingTypes.h"
#include "storage/sqlite/SqliteFiles.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

namespace finterm::services::algo {

// ── DB path helper ────────────────────────────────────────────────────────────
// True when the SQLite file at `path` holds the app's main tables (users'
// portfolios, settings) — i.e. it is a user database, never an algo store.
static bool looks_like_main_db(const QString& path) {
    const QString conn = QStringLiteral("algo_adopt_probe");
    bool main = true; // unreadable: treat as not ours
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(path);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if (db.open()) {
            QSqlQuery q(db);
            main = !q.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name IN "
                                          "('portfolios','settings','watchlists') LIMIT 1")) ||
                   q.next();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return main;
}

static QString algo_db_path() {
    const QString data = finterm::AppPaths::data();
    const QString path = data + "/algo_trading.db";
    // The algo scripts used to be handed data/fincept.db. Adopt it under its
    // own name — but only if it really is theirs: an old single-user main
    // database can also arrive at that name (main.cpp's legacy-location
    // migration), and that must never become the algo store.
    static bool adopted = false;
    if (!adopted) {
        adopted = true;
        const QString legacy = data + "/fincept.db";
        if (finterm::sqlite_files::unit_free(path) && QFileInfo::exists(legacy) &&
            QFileInfo::exists(data + "/auth.db") && !looks_like_main_db(legacy)) {
            const bool ok = finterm::sqlite_files::move_unit(legacy, path);
            LOG_INFO("AlgoTrading", ok ? QStringLiteral("Adopted data/fincept.db as algo_trading.db")
                                       : QStringLiteral("Could not rename data/fincept.db to algo_trading.db"));
        }
    }
    return path;
}

AlgoTradingService& AlgoTradingService::instance() {
    static AlgoTradingService inst;
    return inst;
}

AlgoTradingService::AlgoTradingService(QObject* parent) : QObject(parent) {}

void AlgoTradingService::run_python(const QString& script, const QStringList& args, const QString& context,
                                    std::function<void(const QJsonObject&)> done, bool job) {
    QPointer<AlgoTradingService> self = this;
    auto on_result = [self, context, done](python::PythonResult result) {
        if (!self)
            return;
        // The scripts print one JSON line, {success:false, error} with exit 1 for a refusal: show its reason,
        // not the runner's "exit code 1".
        const QJsonObject obj =
            QJsonDocument::fromJson(python::extract_json(result.output).toUtf8()).object();
        if (obj.value("success").toBool(false)) {
            done(obj);
            return;
        }
        QString msg = obj.value("error").toString();
        if (msg.isEmpty())
            msg = result.error.trimmed().isEmpty() ? tr("The script gave no answer.") : result.error.trimmed();
        LOG_WARN("AlgoTrading", QStringLiteral("%1 failed: %2").arg(context, msg.left(400)));
        emit self->error_occurred(context, msg);
    };
    auto& runner = python::PythonRunner::instance();
    if (job)
        runner.run_job(script, args, std::move(on_result), {}, 10 * 60 * 1000);
    else
        runner.run(script, args, std::move(on_result));
}

// ── Saved strategies ──────────────────────────────────────────────────────────

static QJsonObject strategy_json(const AlgoStrategy& strategy);

void AlgoTradingService::save_strategy(const AlgoStrategy& strategy) {
    const QJsonObject obj = strategy_json(strategy);
    const QString json = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    run_python("algo_trading/strategy_store.py", {"save", json, "--db", algo_db_path()}, "save_strategy",
               [this](const QJsonObject& reply) {
                   emit strategy_saved(reply.value("id").toString());
                   list_strategies(); // show the change at once
               });
}

static QVector<AlgoStrategy> parse_strategies(const QJsonArray& arr) {
    QVector<AlgoStrategy> strategies;
    strategies.reserve(arr.size());
    for (const auto& v : arr) {
        auto o = v.toObject();
        AlgoStrategy s;
        s.id = o["id"].toString();
        s.name = o["name"].toString();
        s.description = o["description"].toString();
        s.timeframe = o["timeframe"].toString("1d");
        s.entry_conditions = o["entry_conditions"].toArray();
        s.exit_conditions = o["exit_conditions"].toArray();
        s.entry_logic = o["entry_logic"].toString("AND");
        s.exit_logic = o["exit_logic"].toString("AND");
        s.stop_loss = o["stop_loss"].toDouble();
        s.take_profit = o["take_profit"].toDouble();
        s.trailing_stop = o["trailing_stop"].toDouble();
        s.created_at = o["created_at"].toString();
        s.updated_at = o["updated_at"].toString();
        strategies.append(s);
    }
    return strategies;
}

void AlgoTradingService::list_strategies() {
    run_python("algo_trading/strategy_store.py", {"list", "--db", algo_db_path()}, "list_strategies",
               [this](const QJsonObject& reply) { emit strategies_loaded(parse_strategies(reply["strategies"].toArray())); });
}

static QJsonObject strategy_json(const AlgoStrategy& strategy) {
    QJsonObject obj;
    obj["id"] = strategy.id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : strategy.id;
    obj["name"] = strategy.name;
    obj["description"] = strategy.description;
    obj["timeframe"] = strategy.timeframe;
    obj["entry_conditions"] = strategy.entry_conditions;
    obj["exit_conditions"] = strategy.exit_conditions;
    obj["entry_logic"] = strategy.entry_logic;
    obj["exit_logic"] = strategy.exit_logic;
    obj["stop_loss"] = strategy.stop_loss;
    obj["take_profit"] = strategy.take_profit;
    obj["trailing_stop"] = strategy.trailing_stop;
    return obj;
}

void AlgoTradingService::start_paper(const AlgoStrategy& strategy, const QString& symbol, const QString& cost_preset,
                                     double capital) {
    const QJsonObject p{{"strategy", strategy_json(strategy)},
                        {"symbol", symbol.trimmed().toUpper()},
                        {"costPreset", cost_preset},
                        {"capital", capital},
                        // New York's date: the paper trade's first close is that day's (or the next session's)
                        {"started", QDateTime::currentDateTime()
                                        .toTimeZone(QTimeZone("America/New_York"))
                                        .date()
                                        .toString(Qt::ISODate)}};
    run_python("algo_trading/strategy_store.py",
               {"paper_start", QString::fromUtf8(QJsonDocument(p).toJson(QJsonDocument::Compact)), "--db", algo_db_path()},
               "start_paper", [this](const QJsonObject& reply) {
                   emit paper_started(reply.value("id").toString());
                   list_paper();
               });
}

void AlgoTradingService::list_paper() {
    run_python("algo_trading/strategy_store.py", {"paper_list", "--db", algo_db_path()}, "list_paper",
               [this](const QJsonObject& reply) {
                   QVector<AlgoPaperTrade> out;
                   for (const QJsonValue& v : reply.value("paper").toArray()) {
                       const QJsonObject o = v.toObject();
                       AlgoPaperTrade t;
                       t.id = o.value("id").toString();
                       const QVector<AlgoStrategy> one = parse_strategies(QJsonArray{o.value("strategy")});
                       if (!one.isEmpty())
                           t.strategy = one.first();
                       t.symbol = o.value("symbol").toString();
                       t.cost_preset = o.value("costPreset").toString();
                       t.capital = o.value("capital").toDouble(100000);
                       t.started = QDate::fromString(o.value("started").toString(), Qt::ISODate);
                       t.problem = o.value("problem").toString();
                       out.append(t);
                   }
                   emit paper_loaded(out);
               });
}

void AlgoTradingService::stop_paper(const QString& id) {
    run_python("algo_trading/strategy_store.py", {"paper_stop", id, "--db", algo_db_path()}, "stop_paper",
               [this](const QJsonObject&) { list_paper(); });
}

void AlgoTradingService::delete_strategy(const QString& id) {
    run_python("algo_trading/strategy_store.py", {"delete", id, "--db", algo_db_path()}, "delete_strategy",
               [this](const QJsonObject& reply) {
                   emit strategy_deleted(reply.value("id").toString());
                   list_strategies();
               });
}

// ── Scanner ───────────────────────────────────────────────────────────────────

void AlgoTradingService::run_scan(const QJsonArray& conditions, const QString& logic, const QStringList& symbols,
                                  const QString& timeframe) {
    QJsonObject params;
    params["conditions"] = conditions;
    params["logic"] = logic;
    params["symbols"] = QJsonArray::fromStringList(symbols);
    params["timeframe"] = timeframe;
    const QString json = QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact));
    run_python("algo_trading/scanner_engine.py", {"scan", json}, "scan",
               [this](const QJsonObject& reply) { emit scan_result(reply); }, /*job=*/true);
}

// ── Strategy library ──────────────────────────────────────────────────────────

const QVector<AlgoTemplate>& AlgoTradingService::library() {
    static const QVector<AlgoTemplate> lib = [] {
        QVector<AlgoTemplate> out;
        QFile f(QStringLiteral(":/algo/strategy_library.json"));
        if (!f.open(QIODevice::ReadOnly)) {
            LOG_WARN("AlgoTrading", "strategy library resource missing");
            return out;
        }
        const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).object().value("strategies").toArray();
        for (const QJsonValue& v : arr) {
            const QJsonObject o = v.toObject();
            AlgoTemplate t;
            t.id = o.value("id").toString();
            t.category = o.value("category").toString();
            AlgoStrategy& s = t.strategy;
            s.name = o.value("name").toString();
            s.description = o.value("note").toString();
            s.timeframe = o.value("timeframe").toString(QStringLiteral("1d"));
            s.entry_conditions = o.value("entry").toArray();
            s.exit_conditions = o.value("exit").toArray();
            s.entry_logic = o.value("entryLogic").toString(QStringLiteral("AND"));
            s.exit_logic = o.value("exitLogic").toString(QStringLiteral("AND"));
            s.stop_loss = o.value("stopLossPct").toDouble();
            s.take_profit = o.value("takeProfitPct").toDouble();
            s.trailing_stop = o.value("trailingStopPct").toDouble();
            const QJsonObject learn = o.value("learn").toObject();
            t.learn_order = learn.value("order").toInt();
            t.learn_idea = learn.value("idea").toString();
            t.learn_wins = learn.value("wins").toString();
            t.learn_loses = learn.value("loses").toString();
            t.learn_watch = learn.value("watch").toString();
            out.append(t);
        }
        return out;
    }();
    return lib;
}

// ── Factor research ───────────────────────────────────────────────────────────

void AlgoTradingService::run_factor(const QJsonObject& params) {
    const QString json = QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact));
    run_python("algo_trading/factor_research.py", {"run", json}, "factor",
               [this](const QJsonObject& reply) { emit factor_result(reply); }, /*job=*/true);
}

// ── BACKTEST hand-off ─────────────────────────────────────────────────────────

QString AlgoTradingService::send_to_backtest(const AlgoStrategy& strategy, const QString& symbol) {
    // BACKTEST ignores an interval its list lacks and would run on whatever bars it had.
    if (const QString p = algo_timeframe_problem(strategy.timeframe); !p.isEmpty())
        return p;
    QJsonObject config;
    config["symbols"] = QJsonArray{symbol.trimmed().toUpper()};
    config["interval"] = strategy.timeframe.isEmpty() ? QStringLiteral("1d") : strategy.timeframe;
    config["strategy"] = QJsonObject{{"id", QLatin1String(backtest::kRulesStrategyId)},
                                     {"params", QJsonObject{{"rules", algo_rule_set(strategy)}}}};
    config["stopLossPct"] = strategy.stop_loss;
    config["takeProfitPct"] = strategy.take_profit;
    config["trailingStopPct"] = strategy.trailing_stop;
    config["autoRun"] = true;
    backtest::BacktestingService::instance().set_pending_portfolio_config(config);
    EventBus::instance().publish("nav.switch_screen", QVariantMap{{"screen_id", "backtesting"}});
    return {};
}

} // namespace finterm::services::algo
