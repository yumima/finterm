// src/services/algo_trading/AlgoTradingService.cpp
#include "services/algo_trading/AlgoTradingService.h"

#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "python/PythonRunner.h"
#include "storage/sqlite/SqliteFiles.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QSqlDatabase>
#include <QSqlQuery>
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
                                    std::function<void(bool, const QString&)> cb) {
    QPointer<AlgoTradingService> self = this;
    python::PythonRunner::instance().run(script, args, [self, context, cb](python::PythonResult result) {
        if (!self)
            return;
        cb(result.success, result.success ? result.output : result.error);
    });
}

// ── Strategy CRUD ─────────────────────────────────────────────────────────────
void AlgoTradingService::save_strategy(const AlgoStrategy& strategy) {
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

    auto json = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    run_python("algo_trading/backtest_engine.py", {"save_strategy", json, "--db", algo_db_path()}, "save_strategy",
               [this, obj](bool ok, const QString& out) {
                   if (!ok) {
                       emit error_occurred("save_strategy", out);
                       return;
                   }
                   list_strategies(); // show the change at once
                   emit strategy_saved(obj["id"].toString());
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
        s.timeframe = o["timeframe"].toString();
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
    // The strategies the user built and saved (algo_strategies in the algo DB).
    run_python("algo_trading/backtest_engine.py", {"list_strategies", "--db", algo_db_path()}, "list_strategies",
               [this](bool ok, const QString& out) {
                   if (!ok) {
                       emit error_occurred("list_strategies", out);
                       return;
                   }
                   const auto obj = QJsonDocument::fromJson(python::extract_json(out).toUtf8()).object();
                   // The script reports a DB failure as {success:false} with exit 0:
                   // an error, not an empty list.
                   if (!obj.value("success").toBool(false)) {
                       emit error_occurred("list_strategies", obj.value("error").toString(
                                                                  QStringLiteral("could not read saved strategies")));
                       return;
                   }
                   emit strategies_loaded(parse_strategies(obj["strategies"].toArray()));
               });
}

// ── Backtesting ───────────────────────────────────────────────────────────────
void AlgoTradingService::run_backtest(const QString& strategy_id, const QString& symbol, const QString& start_date,
                                      const QString& end_date, double capital) {
    QJsonObject params;
    params["strategy_id"] = strategy_id;
    params["symbol"] = symbol;
    params["start_date"] = start_date;
    params["end_date"] = end_date;
    params["initial_capital"] = capital;
    auto json = QJsonDocument(params).toJson(QJsonDocument::Compact);

    run_python("algo_trading/backtest_engine.py", {"run_backtest", json, "--db", algo_db_path()}, "backtest",
               [this](bool ok, const QString& out) {
                   if (!ok) {
                       emit error_occurred("backtest", out);
                       return;
                   }
                   auto doc = QJsonDocument::fromJson(python::extract_json(out).toUtf8());
                   emit backtest_result(doc.object());
               });
}

// ── Scanner ───────────────────────────────────────────────────────────────────
void AlgoTradingService::run_scan(const QJsonArray& conditions, const QStringList& symbols, const QString& timeframe,
                                  int lookback_days, const QString& logic) {
    QJsonObject params;
    params["conditions"] = conditions;
    params["symbols"] = QJsonArray::fromStringList(symbols);
    params["timeframe"] = timeframe;
    params["lookback_days"] = lookback_days;
    params["logic"] = logic;
    auto json = QJsonDocument(params).toJson(QJsonDocument::Compact);

    run_python("algo_trading/scanner_engine.py", {"scan", json, "--db", algo_db_path()}, "scan",
               [this](bool ok, const QString& out) {
                   if (!ok) {
                       emit error_occurred("scan", out);
                       return;
                   }
                   auto doc = QJsonDocument::fromJson(python::extract_json(out).toUtf8());
                   emit scan_result(doc.object());
               });
}

} // namespace finterm::services::algo
