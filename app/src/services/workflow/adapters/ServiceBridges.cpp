#include "services/workflow/adapters/ServiceBridges.h"

#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "mcp/McpService.h"
#include "network/http/HttpClient.h"
#include "python/PythonRunner.h"
#include "services/markets/MarketDataService.h"
#include "services/news/NewsService.h"
#include "services/workflow/AuditLogger.h"
#include "services/workflow/ConfirmationService.h"
#include "services/workflow/NodeRegistry.h"
#include "trading/AccountManager.h"
#include "trading/ExchangeService.h"
#include "trading/OrderMatcher.h"
#include "trading/PaperTrading.h"
#include "trading/UnifiedTrading.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QTimeZone>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <atomic>
#include <optional>

using finterm::python::extract_json;
using finterm::python::PythonResult;
using finterm::python::PythonRunner;

namespace finterm::workflow {

// ── Market Data Bridge ─────────────────────────────────────────────────

void wire_market_data_bridges(NodeRegistry& registry) {
    // market.get_quote and market.get_historical already have real Python-backed
    // executors from MarketDataNodes.cpp — do NOT overwrite them.

    // Crypto Price — uses ExchangeService (Kraken public API, no key needed)
    auto* crypto_price_def = const_cast<NodeTypeDef*>(registry.find("market.get_crypto_price"));
    if (crypto_price_def) {
        crypto_price_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                       std::function<void(bool, QJsonValue, QString)> cb) {
            QString base = params.value("symbol").toString("BTC").toUpper();
            QString quote = params.value("quote").toString("USD").toUpper();
            QString symbol = base + "/" + quote; // Kraken format: BTC/USD

            (void)QtConcurrent::run([symbol, cb]() {
                auto& svc = trading::ExchangeService::instance();
                trading::TickerData t = svc.fetch_ticker(symbol);

                if (t.last <= 0.0) {
                    cb(false, {}, QString("No price data for %1").arg(symbol));
                    return;
                }

                QJsonObject out;
                out["symbol"] = symbol;
                out["price"] = t.last;
                out["bid"] = t.bid;
                out["ask"] = t.ask;
                out["high"] = t.high;
                out["low"] = t.low;
                out["change"] = t.change;
                out["change_pct"] = t.percentage;
                out["volume"] = t.base_volume;
                out["exchange"] = "kraken";
                out["timestamp"] = static_cast<qint64>(t.timestamp);
                cb(true, out, {});
                LOG_DEBUG("MarketBridge", QString("Crypto price fetched: %1 = %2").arg(symbol).arg(t.last));
            });
        };
    }

    // market.get_news already has a real executor from MarketDataNodes.cpp.
    // Remaining market nodes (depth, stats, fundamentals, economics) are wired
    // in MarketDataNodes.cpp directly — no stub overwrite needed here.

    LOG_INFO("ServiceBridges", "Market data bridges wired");
}

// ── Trading Bridge ─────────────────────────────────────────────────────

namespace {

using NodeCallback = std::function<void(bool, QJsonValue, QString)>;

// Resolve the broker account a trading node acts on. An explicit
// `account_id` param wins; otherwise the node's `broker` param must match
// exactly one active account ("paper" = any account in paper mode with a
// paper portfolio). Ambiguity or absence is an error — never guess.
std::optional<trading::BrokerAccount> resolve_trading_account(const QJsonObject& params, QString* err) {
    auto& am = trading::AccountManager::instance();
    const QString account_id = params.value("account_id").toString().trimmed();
    if (!account_id.isEmpty()) {
        auto acct = am.get_account(account_id);
        if (acct.account_id.isEmpty()) {
            *err = "Account not found: " + account_id;
            return std::nullopt;
        }
        return acct;
    }

    const QString broker = params.value("broker").toString("paper");
    QVector<trading::BrokerAccount> matches;
    for (const auto& a : am.active_accounts()) {
        const bool ok = (broker == "paper") ? (a.trading_mode == "paper" && !a.paper_portfolio_id.isEmpty())
                                            : (a.broker_id == broker);
        if (ok)
            matches.append(a);
    }
    if (matches.isEmpty()) {
        *err = broker == "paper"
                   ? QString("No paper trading account configured — add one in Equity Trading → Accounts")
                   : QString("No active '%1' account configured — add one in Equity Trading → Accounts").arg(broker);
        return std::nullopt;
    }
    if (matches.size() > 1) {
        QStringList names;
        for (const auto& a : matches)
            names << QString("%1 (%2)").arg(a.display_name, a.account_id);
        *err =
            QString("Multiple '%1' accounts match (%2) — set 'account_id' to choose one").arg(broker, names.join(", "));
        return std::nullopt;
    }
    return matches.first();
}

QJsonValue opt_num(const std::optional<double>& v) {
    return v ? QJsonValue(*v) : QJsonValue(QJsonValue::Null);
}

QJsonObject pt_order_json(const trading::PtOrder& o) {
    return QJsonObject{{"order_id", o.id},
                       {"symbol", o.symbol},
                       {"side", o.side},
                       {"order_type", o.order_type},
                       {"quantity", o.quantity},
                       {"price", opt_num(o.price)},
                       {"stop_price", opt_num(o.stop_price)},
                       {"filled_qty", o.filled_qty},
                       {"avg_price", opt_num(o.avg_price)},
                       {"status", o.status},
                       {"created_at", o.created_at},
                       {"filled_at", o.filled_at ? QJsonValue(*o.filled_at) : QJsonValue(QJsonValue::Null)}};
}

std::optional<trading::PtOrder> find_pt_order(const QString& portfolio_id, const QString& order_id) {
    for (const auto& o : trading::pt_get_orders(portfolio_id))
        if (o.id == order_id)
            return o;
    return std::nullopt;
}

// Fetch a real last price for a paper market fill. Crypto pairs ("BTC/USD")
// come from the configured exchange; everything else from MarketDataService.
// cb(price, error) — price <= 0 means unavailable (error says why).
void fetch_fill_price(const QString& symbol, std::function<void(double, QString)> cb) {
    if (symbol.contains('/')) {
        (void)QtConcurrent::run([symbol, cb]() {
            auto& svc = trading::ExchangeService::instance();
            if (svc.get_exchange().isEmpty()) {
                cb(0.0, "No crypto exchange configured");
                return;
            }
            const auto t = svc.fetch_ticker(symbol);
            if (t.symbol.isEmpty() || !(t.last > 0.0))
                cb(0.0, QString("No market price available for %1").arg(symbol));
            else
                cb(t.last, {});
        });
        return;
    }
    services::MarketDataService::instance().fetch_quotes(
        {symbol}, [symbol, cb](bool ok, QVector<services::QuoteData> quotes, const QString& err) {
            for (const auto& q : quotes) {
                if (ok && q.symbol.compare(symbol, Qt::CaseInsensitive) == 0 && q.price > 0.0) {
                    cb(q.price, {});
                    return;
                }
            }
            cb(0.0, QString("No market price available for %1%2")
                        .arg(symbol, err.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(err)));
        });
}

// Route a confirmed order through UnifiedTrading (paper engine or live broker)
// and report the real outcome. Never fabricates an id or a status.
void route_order(const trading::BrokerAccount& acct, const trading::UnifiedOrder& order, const QJsonObject& params,
                 NodeCallback cb) {
    const bool paper = acct.trading_mode == "paper";
    QJsonObject base{{"symbol", order.symbol},
                     {"side", trading::order_side_str(order.side)},
                     {"order_type", trading::order_type_str(order.order_type)},
                     {"quantity", order.quantity},
                     {"broker", acct.broker_id},
                     {"account_id", acct.account_id},
                     {"mode", paper ? "paper" : "live"}};

    if (!paper) {
        const QString account_id = acct.account_id;
        (void)QtConcurrent::run([account_id, order, base, params, cb]() {
            // Broker network call off the GUI thread; result handled back on it
            // (the audit log writes to the main-thread SQLite connection).
            const auto r = trading::UnifiedTrading::instance().place_order(account_id, order);
            QMetaObject::invokeMethod(
                qApp,
                [r, order, base, params, cb]() {
                    if (!r.success || r.order_id.isEmpty()) {
                        cb(false, {}, r.message.isEmpty() ? QString("Broker rejected the order") : r.message);
                        return;
                    }
                    AuditLogger::instance().log(AuditAction::OrderPlaced, {}, {}, order.symbol,
                                                QString("%1 %2 x%3 order_id=%4")
                                                    .arg(base.value("side").toString(), order.symbol)
                                                    .arg(order.quantity)
                                                    .arg(r.order_id),
                                                params, false);
                    QJsonObject out = base;
                    out["order_id"] = r.order_id;
                    out["status"] = "accepted_by_broker";
                    if (!r.message.isEmpty())
                        out["broker_message"] = r.message;
                    cb(true, out, {});
                },
                Qt::QueuedConnection);
        });
        return;
    }

    auto place_paper = [acct, base, params, cb](trading::UnifiedOrder o) {
        auto r = trading::UnifiedTrading::instance().place_order(acct.account_id, o);
        if (!r.success || r.order_id.isEmpty()) {
            cb(false, {}, r.message.isEmpty() ? QString("Paper order failed") : r.message);
            return;
        }
        // Report the order exactly as the paper engine recorded it.
        auto rec = find_pt_order(acct.paper_portfolio_id, r.order_id);
        if (!rec) {
            cb(false, {}, QString("Paper order %1 placed but could not be read back").arg(r.order_id));
            return;
        }
        if (rec->status == "pending")
            trading::OrderMatcher::instance().add_order(*rec);
        AuditLogger::instance().log(AuditAction::OrderPlaced, {}, {}, o.symbol,
                                    QString("%1 %2 x%3 order_id=%4 (paper)")
                                        .arg(base.value("side").toString(), o.symbol)
                                        .arg(o.quantity)
                                        .arg(r.order_id),
                                    params, true);
        QJsonObject out = base;
        const QJsonObject recj = pt_order_json(*rec);
        for (auto it = recj.begin(); it != recj.end(); ++it)
            out[it.key()] = it.value();
        cb(true, out, {});
    };

    if (order.order_type != trading::OrderType::Market) {
        place_paper(order);
        return;
    }
    // Paper market orders fill at a real quote fetched now — never a placeholder.
    fetch_fill_price(order.symbol, [order, place_paper, cb](double px, const QString& err) {
        if (!(px > 0.0)) {
            cb(false, {}, err.isEmpty() ? QString("No market price available — cannot fill market order") : err);
            return;
        }
        auto o = order;
        o.price = px;
        // Hop to the main thread: the paper engine's DB access lives there.
        QMetaObject::invokeMethod(qApp, [place_paper, o]() { place_paper(o); }, Qt::QueuedConnection);
    });
}

} // namespace

void wire_trading_bridges(NodeRegistry& registry) {
    // Place Order — confirmation, then routed through UnifiedTrading to the
    // paper engine or the account's live broker. Output carries the real
    // order id / status; any failure is an error.
    auto* place_def = const_cast<NodeTypeDef*>(registry.find("trading.place_order"));
    if (place_def) {
        place_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&, NodeCallback cb) {
            const QString symbol = params.value("symbol").toString().trimmed().toUpper();
            const QString side = params.value("side").toString("buy").toLower();
            const QString type = params.value("order_type").toString("market").toLower();
            const double qty = params.value("quantity").toDouble(0);
            const double price = params.value("price").toDouble(0);

            if (symbol.isEmpty()) {
                cb(false, {}, "Place Order: 'symbol' is required");
                return;
            }
            if (side != "buy" && side != "sell") {
                cb(false, {}, "Place Order: side must be buy or sell");
                return;
            }
            if (!(qty > 0)) {
                cb(false, {}, "Place Order: quantity must be > 0");
                return;
            }

            trading::UnifiedOrder order;
            order.symbol = symbol;
            order.side = side == "buy" ? trading::OrderSide::Buy : trading::OrderSide::Sell;
            order.quantity = qty;
            if (type == "market") {
                order.order_type = trading::OrderType::Market;
            } else if (type == "limit") {
                if (!(price > 0)) {
                    cb(false, {}, "Place Order: limit orders need a limit price > 0");
                    return;
                }
                order.order_type = trading::OrderType::Limit;
                order.price = price;
            } else if (type == "stop") {
                if (!(price > 0)) {
                    cb(false, {}, "Place Order: stop orders need a stop price > 0 (set 'price')");
                    return;
                }
                order.order_type = trading::OrderType::StopLoss;
                order.stop_price = price;
            } else {
                // stop_limit needs both a stop and a limit price; this node only exposes one.
                cb(false, {}, QString("Place Order: order type '%1' is not supported by this node").arg(type));
                return;
            }

            QString err;
            auto acct = resolve_trading_account(params, &err);
            if (!acct) {
                cb(false, {}, "Place Order: " + err);
                return;
            }
            const bool paper = acct->trading_mode == "paper";

            ConfirmationRequest req;
            req.type = ConfirmationType::Trade;
            req.risk = paper ? RiskLevel::Low : RiskLevel::High;
            req.title = QString("%1 %2 x%3").arg(side.toUpper(), symbol).arg(qty);
            req.message =
                QString("Place %1 %2 order for %3 of %4 via %5 (%6)")
                    .arg(type, side, QString::number(qty), symbol, acct->display_name, paper ? "paper" : "LIVE");
            req.details = params;
            req.paper_trading = paper;

            const trading::BrokerAccount account = *acct;
            ConfirmationService::instance().request(req,
                                                    [cb, params, order, account](bool approved, const QString& notes) {
                                                        if (!approved) {
                                                            cb(false, {}, "Order rejected by user: " + notes);
                                                            return;
                                                        }
                                                        route_order(account, order, params, cb);
                                                    });
        };
    }

    // Cancel Order — paper engine or live broker via UnifiedTrading.
    if (auto* def = const_cast<NodeTypeDef*>(registry.find("trading.cancel_order"))) {
        def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs, NodeCallback cb) {
            QString order_id = params.value("order_id").toString().trimmed();
            if (order_id.isEmpty() && !inputs.isEmpty() && inputs[0].isObject())
                order_id = inputs[0].toObject().value("order_id").toString().trimmed();
            if (order_id.isEmpty()) {
                cb(false, {}, "Cancel Order: 'order_id' is required");
                return;
            }
            QString err;
            auto acct = resolve_trading_account(params, &err);
            if (!acct) {
                cb(false, {}, "Cancel Order: " + err);
                return;
            }
            auto finish = [cb, order_id, account = *acct](const trading::UnifiedOrderResponse& r) {
                if (!r.success) {
                    cb(false, {}, r.message.isEmpty() ? QString("Cancel failed") : r.message);
                    return;
                }
                cb(true,
                   QJsonObject{{"order_id", order_id},
                               {"status", "cancelled"},
                               {"account_id", account.account_id},
                               {"mode", account.trading_mode}},
                   {});
            };
            if (acct->trading_mode == "paper") {
                auto r = trading::UnifiedTrading::instance().cancel_order(acct->account_id, order_id);
                if (r.success)
                    trading::OrderMatcher::instance().remove_order(order_id);
                finish(r);
                return;
            }
            const QString account_id = acct->account_id;
            (void)QtConcurrent::run([account_id, order_id, finish]() {
                finish(trading::UnifiedTrading::instance().cancel_order(account_id, order_id));
            });
        };
    }

    // Modify Order — live brokers only (paper engine has no modify; UnifiedTrading errors).
    if (auto* def = const_cast<NodeTypeDef*>(registry.find("trading.modify_order"))) {
        def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&, NodeCallback cb) {
            const QString order_id = params.value("order_id").toString().trimmed();
            const double qty = params.value("quantity").toDouble(0);
            const double price = params.value("price").toDouble(0);
            if (order_id.isEmpty()) {
                cb(false, {}, "Modify Order: 'order_id' is required");
                return;
            }
            QJsonObject mods;
            if (qty > 0)
                mods["qty"] = qty;
            if (price > 0)
                mods["price"] = price;
            if (mods.isEmpty()) {
                cb(false, {}, "Modify Order: set a new quantity and/or price");
                return;
            }
            QString err;
            auto acct = resolve_trading_account(params, &err);
            if (!acct) {
                cb(false, {}, "Modify Order: " + err);
                return;
            }
            const QString account_id = acct->account_id;
            (void)QtConcurrent::run([account_id, order_id, mods, cb]() {
                auto r = trading::UnifiedTrading::instance().modify_order(account_id, order_id, mods);
                if (!r.success) {
                    cb(false, {}, r.message.isEmpty() ? QString("Modify failed") : r.message);
                    return;
                }
                QJsonObject out{{"order_id", order_id}, {"account_id", account_id}, {"modifications", mods}};
                if (!r.message.isEmpty())
                    out["broker_message"] = r.message;
                cb(true, out, {});
            });
        };
    }

    // Get Orders / Positions / Balance — real paper-engine reads. Live-broker
    // reads are not wired into workflows yet and fail explicitly.
    if (auto* def = const_cast<NodeTypeDef*>(registry.find("trading.get_orders"))) {
        def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&, NodeCallback cb) {
            QString err;
            auto acct = resolve_trading_account(params, &err);
            if (!acct) {
                cb(false, {}, "Get Orders: " + err);
                return;
            }
            if (acct->trading_mode != "paper") {
                cb(false, {}, "Get Orders: live broker orders are not implemented in workflows yet");
                return;
            }
            const QString status = params.value("status").toString("all");
            QVector<trading::PtOrder> orders;
            if (status == "open") {
                orders = trading::pt_get_orders(acct->paper_portfolio_id, "pending");
                orders += trading::pt_get_orders(acct->paper_portfolio_id, "partial");
            } else {
                orders = trading::pt_get_orders(acct->paper_portfolio_id, status == "all" ? QString() : status);
            }
            QJsonArray arr;
            for (const auto& o : orders)
                arr.append(pt_order_json(o));
            cb(true,
               QJsonObject{{"account_id", acct->account_id}, {"mode", "paper"}, {"count", arr.size()}, {"orders", arr}},
               {});
        };
    }

    if (auto* def = const_cast<NodeTypeDef*>(registry.find("trading.get_positions"))) {
        def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&, NodeCallback cb) {
            QString err;
            auto acct = resolve_trading_account(params, &err);
            if (!acct) {
                cb(false, {}, "Get Positions: " + err);
                return;
            }
            if (acct->trading_mode != "paper") {
                cb(false, {}, "Get Positions: live broker positions are not implemented in workflows yet");
                return;
            }
            QJsonArray arr;
            for (const auto& p : trading::pt_get_positions(acct->paper_portfolio_id)) {
                const bool priced = p.current_price > 0.0;
                arr.append(QJsonObject{{"symbol", p.symbol},
                                       {"side", p.side},
                                       {"quantity", p.quantity},
                                       {"entry_price", p.entry_price},
                                       {"current_price", priced ? QJsonValue(p.current_price) : QJsonValue()},
                                       {"unrealized_pnl", priced ? QJsonValue(p.unrealized_pnl) : QJsonValue()},
                                       {"realized_pnl", p.realized_pnl},
                                       {"leverage", p.leverage},
                                       {"opened_at", p.opened_at}});
            }
            cb(true,
               QJsonObject{
                   {"account_id", acct->account_id}, {"mode", "paper"}, {"count", arr.size()}, {"positions", arr}},
               {});
        };
    }

    if (auto* def = const_cast<NodeTypeDef*>(registry.find("trading.get_balance"))) {
        def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&, NodeCallback cb) {
            QString err;
            auto acct = resolve_trading_account(params, &err);
            if (!acct) {
                cb(false, {}, "Get Balance: " + err);
                return;
            }
            if (acct->trading_mode != "paper") {
                cb(false, {}, "Get Balance: live broker balance is not implemented in workflows yet");
                return;
            }
            try {
                const auto pf = trading::pt_get_portfolio(acct->paper_portfolio_id);
                cb(true,
                   QJsonObject{{"account_id", acct->account_id},
                               {"mode", "paper"},
                               {"balance", pf.balance},
                               {"initial_balance", pf.initial_balance},
                               {"currency", pf.currency}},
                   {});
            } catch (const std::exception& e) {
                cb(false, {}, QString("Get Balance: %1").arg(e.what()));
            }
        };
    }

    // get_holdings, close_position, bracket_order, trailing_stop, scale_in have
    // no real execution path yet — they fall to the "not implemented" error
    // fallback in wire_all_bridges (never a fake success).

    LOG_INFO("ServiceBridges", "Trading bridges wired");
}

// ── Agent Bridge ───────────────────────────────────────────────────────

void wire_agent_bridges(NodeRegistry& /*registry*/) {
    // agent.run and agent.tool_picker have real executors from AgentNodes.cpp.
    // agent.single/agent.multi/agent.mediator are legacy stubs — leave their
    // executors to the fallback pass-through in wire_all_bridges if still null.
    LOG_INFO("ServiceBridges", "Agent bridges wired");
}

// ── Wire All ───────────────────────────────────────────────────────────

// ── HTTP for the HTTP Request / API Call nodes ─────────────────────────
//
// Their own request path: the method the node names (HttpClient has no PATCH and no headers on
// POST / PUT / DELETE), the node's headers, the status code, and a non-2xx answer as a failure.
// Only http(s): QNetworkAccessManager would also read file:// URLs.

namespace {

QJsonObject json_param(const QJsonValue& v) {
    if (v.isObject())
        return v.toObject();
    if (v.isString())
        return QJsonDocument::fromJson(v.toString().toUtf8()).object();
    return {};
}

void send_http(const QString& method_in, const QString& url, const QJsonObject& headers, const QJsonValue& body,
               int timeout_ms, int retries, std::function<void(bool, QJsonValue, QString)> cb) {
    const QString method = method_in.trimmed().toUpper();
    const QUrl qurl(url.trimmed());
    if (!qurl.isValid() || (qurl.scheme() != QLatin1String("http") && qurl.scheme() != QLatin1String("https"))) {
        cb(false, {}, QStringLiteral("URL must start with http:// or https:// (got %1)").arg(url));
        return;
    }
    static const QStringList methods = {"GET", "POST", "PUT", "PATCH", "DELETE"};
    if (!methods.contains(method)) {
        cb(false, {}, QStringLiteral("Unknown method %1").arg(method_in));
        return;
    }
    static QNetworkAccessManager* nam = new QNetworkAccessManager(QCoreApplication::instance());
    QNetworkRequest req(qurl);
    req.setTransferTimeout(std::clamp(timeout_ms, 1000, 300000));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("finterm/") + QCoreApplication::applicationVersion());
    QByteArray payload;
    const bool has_body = method != QLatin1String("GET") && method != QLatin1String("DELETE") && !body.isNull() &&
                          !body.isUndefined();
    if (has_body) {
        payload = body.isString() ? body.toString().toUtf8()
                                  : (body.isArray() ? QJsonDocument(body.toArray()) : QJsonDocument(body.toObject()))
                                        .toJson(QJsonDocument::Compact);
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    }
    for (auto it = headers.constBegin(); it != headers.constEnd(); ++it)
        req.setRawHeader(it.key().toUtf8(), it.value().toVariant().toString().toUtf8());
    QNetworkReply* reply = has_body ? nam->sendCustomRequest(req, method.toUtf8(), payload)
                                    : nam->sendCustomRequest(req, method.toUtf8());
    QObject::connect(reply, &QNetworkReply::finished, reply,
                     [reply, method, url, headers, body, timeout_ms, retries, cb = std::move(cb)]() mutable {
                         reply->deleteLater();
                         const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                         const QByteArray bytes = reply->readAll();
                         if (status == 0) { // no answer at all: the only case a retry cannot repeat an effect
                             if (retries > 0) {
                                 send_http(method, url, headers, body, timeout_ms, retries - 1, std::move(cb));
                                 return;
                             }
                             cb(false, {}, QStringLiteral("%1 %2: %3").arg(method, url, reply->errorString()));
                             return;
                         }
                         QJsonParseError pe{};
                         const QJsonDocument doc = QJsonDocument::fromJson(bytes, &pe);
                         const QJsonValue data = pe.error != QJsonParseError::NoError
                                                     ? QJsonValue(QString::fromUtf8(bytes.left(1 << 20)))
                                                     : (doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()));
                         if (status < 200 || status >= 300) {
                             cb(false, {},
                                QStringLiteral("%1 %2 answered HTTP %3: %4")
                                    .arg(method, url)
                                    .arg(status)
                                    .arg(QString::fromUtf8(bytes.left(300)).simplified()));
                             return;
                         }
                         cb(true,
                            QJsonObject{{"url", url}, {"method", method}, {"status_code", status}, {"data", data}}, {});
                     });
}

void fetch_bytes(const QString& url, std::function<void(bool, QByteArray, QString)> cb) {
    const QUrl qurl(url.trimmed());
    if (!qurl.isValid() || (qurl.scheme() != QLatin1String("http") && qurl.scheme() != QLatin1String("https"))) {
        cb(false, {}, QStringLiteral("URL must start with http:// or https:// (got %1)").arg(url));
        return;
    }
    static QNetworkAccessManager* nam = new QNetworkAccessManager(QCoreApplication::instance());
    QNetworkRequest req(qurl);
    req.setTransferTimeout(30000);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("finterm/") + QCoreApplication::applicationVersion());
    QNetworkReply* reply = nam->get(req);
    QObject::connect(reply, &QNetworkReply::finished, reply, [reply, url, cb = std::move(cb)]() {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status < 200 || status >= 300) {
            cb(false, {},
               status ? QStringLiteral("%1 answered HTTP %2").arg(url).arg(status)
                      : QStringLiteral("%1: %2").arg(url, reply->errorString()));
            return;
        }
        cb(true, reply->readAll(), {});
    });
}

QJsonValue request_body(const QJsonObject& params, const QVector<QJsonValue>& inputs) {
    const QJsonValue b = params.value("body");
    const QJsonObject o = json_param(b);
    if (!o.isEmpty())
        return o;
    if (b.isString() && !b.toString().trimmed().isEmpty() && !b.toString().trimmed().startsWith(QLatin1Char('{')))
        return b; // plain text
    return inputs.isEmpty() ? QJsonValue() : inputs[0];
}

} // namespace

static void wire_utility_bridges(NodeRegistry& registry) {
    // ── HTTP Request — via HttpClient ──────────────────────────────
    auto* http_def = const_cast<NodeTypeDef*>(registry.find("utility.http_request"));
    if (http_def && !http_def->execute) {
        http_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            const QString url = params.value("url").toString();
            if (url.isEmpty()) {
                cb(false, {}, "URL is required");
                return;
            }
            send_http(params.value("method").toString("GET"), url, json_param(params.value("headers")),
                      request_body(params, inputs), 30000, 0, std::move(cb));
        };
    }

    // ── Code node — via PythonRunner ──────────────────────────────
    auto* code_def = const_cast<NodeTypeDef*>(registry.find("utility.code"));
    if (code_def && !code_def->execute) {
        code_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            QString language = params.value("language").toString("python");
            QString code = params.value("code").toString();
            if (code.isEmpty()) {
                cb(false, {}, "Code is empty");
                return;
            }

            // Inject upstream input as a variable the script can access
            if (!inputs.isEmpty() && !inputs[0].isNull()) {
                QString input_json =
                    QString::fromUtf8(QJsonDocument(inputs[0].isObject() ? QJsonDocument(inputs[0].toObject())
                                                                         : QJsonDocument(inputs[0].toArray()))
                                          .toJson(QJsonDocument::Compact));
                // A JSON string is a Python string literal too. (Between quotes put round it
                // by hand, every escape in it was undone before json.loads saw it.)
                const QByteArray literal = QJsonDocument(QJsonArray{input_json}).toJson(QJsonDocument::Compact);
                code = QStringLiteral("import json\n_input = json.loads(") +
                       QString::fromUtf8(literal.mid(1, literal.size() - 2)) + QStringLiteral(")\n") + code;
            }

            // Append a JSON output wrapper if user doesn't print JSON themselves
            if (!code.contains("json.dumps") && !code.contains("print(")) {
                code += "\nimport json as _json\ntry:\n    print(_json.dumps({'result': result}))\nexcept NameError:\n "
                        "   print(_json.dumps({'executed': True}))\n";
            }

            PythonRunner::instance().run_user_code(code, [cb](const PythonResult& res) {
                if (!res.success) {
                    cb(false, {}, res.error.isEmpty() ? "Code execution failed" : res.error);
                    return;
                }
                QString json_str = extract_json(res.output).trimmed();
                if (!json_str.isEmpty()) {
                    auto doc = QJsonDocument::fromJson(json_str.toUtf8());
                    if (!doc.isNull()) {
                        cb(true, doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()), {});
                        return;
                    }
                }
                // Return raw output as text
                QJsonObject out;
                out["output"] = res.output;
                cb(true, out, {});
            });
        };
    }

    // ── Analytics nodes already have executors from AnalyticsNodes.cpp — skip

    // ── File operations — via Qt file I/O ─────────────────────────
    auto* file_def = const_cast<NodeTypeDef*>(registry.find("file.operations"));
    if (file_def && !file_def->execute) {
        file_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            QString operation = params.value("operation").toString("read");
            QString path = params.value("path").toString();
            if (path.isEmpty()) {
                cb(false, {}, "File path is required");
                return;
            }

            if (operation == "read") {
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                    cb(false, {}, QString("Cannot open file: %1").arg(file.errorString()));
                    return;
                }
                QJsonObject out;
                out["path"] = path;
                out["content"] = QString::fromUtf8(file.readAll());
                out["size"] = file.size();
                cb(true, out, {});
            } else if (operation == "write" || operation == "append") {
                QFile file(path);
                auto mode = QIODevice::WriteOnly | QIODevice::Text;
                if (operation == "append")
                    mode |= QIODevice::Append;
                if (!file.open(mode)) {
                    cb(false, {}, QString("Cannot open file for writing: %1").arg(file.errorString()));
                    return;
                }
                QString content;
                if (!inputs.isEmpty()) {
                    if (inputs[0].isString())
                        content = inputs[0].toString();
                    else
                        content =
                            QString::fromUtf8(QJsonDocument(inputs[0].isObject() ? QJsonDocument(inputs[0].toObject())
                                                                                 : QJsonDocument(inputs[0].toArray()))
                                                  .toJson(QJsonDocument::Indented));
                }
                file.write(content.toUtf8());
                QJsonObject out;
                out["path"] = path;
                out["operation"] = operation;
                out["bytes_written"] = content.toUtf8().size();
                cb(true, out, {});
            } else if (operation == "delete") {
                bool ok = QFile::remove(path);
                QJsonObject out;
                out["path"] = path;
                out["deleted"] = ok;
                cb(ok, out, ok ? QString{} : "Failed to delete file");
            } else if (operation == "exists") {
                QJsonObject out;
                out["path"] = path;
                out["exists"] = QFile::exists(path);
                cb(true, out, {});
            } else {
                cb(false, {}, "Unknown file operation: " + operation);
            }
        };
    }

    // ── File convert — export data as JSON/CSV ────────────────────
    auto* convert_def = const_cast<NodeTypeDef*>(registry.find("file.convert"));
    if (convert_def && !convert_def->execute) {
        convert_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                  std::function<void(bool, QJsonValue, QString)> cb) {
            QString format = params.value("format").toString("json");
            QString path = params.value("path").toString();
            if (path.isEmpty()) {
                cb(false, {}, "Output path is required");
                return;
            }
            if (inputs.isEmpty()) {
                cb(false, {}, "No input data to convert");
                return;
            }
            if (format != QLatin1String("json") && format != QLatin1String("csv")) {
                // xlsx / xml / pdf were offered and written as JSON under that name
                cb(false, {}, QStringLiteral("Convert writes json or csv, not %1").arg(format));
                return;
            }

            QFile file(path);
            if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                cb(false, {}, QString("Cannot open: %1").arg(file.errorString()));
                return;
            }

            if (format == "json") {
                QJsonDocument doc =
                    inputs[0].isObject() ? QJsonDocument(inputs[0].toObject()) : QJsonDocument(inputs[0].toArray());
                file.write(doc.toJson(QJsonDocument::Indented));
            } else if (format == "csv") {
                // Convert JSON array of objects to CSV
                QString csv;
                if (inputs[0].isArray()) {
                    QJsonArray arr = inputs[0].toArray();
                    if (!arr.isEmpty() && arr[0].isObject()) {
                        QStringList headers = arr[0].toObject().keys();
                        csv += headers.join(",") + "\n";
                        for (const QJsonValue& row : arr) {
                            QStringList vals;
                            for (const QString& h : headers) {
                                QJsonValue v = row.toObject().value(h);
                                // Missing/null cells stay empty — never written as a fake 0.
                                QString s;
                                if (v.isString())
                                    s = "\"" + v.toString().replace("\"", "\"\"") + "\"";
                                else if (v.isDouble())
                                    s = QString::number(v.toDouble(), 'g', 15);
                                else if (v.isBool())
                                    s = v.toBool() ? "true" : "false";
                                vals << s;
                            }
                            csv += vals.join(",") + "\n";
                        }
                    }
                }
                file.write(csv.toUtf8());
            } else {
                file.write(QString::fromUtf8(QJsonDocument(inputs[0].isObject() ? QJsonDocument(inputs[0].toObject())
                                                                                : QJsonDocument(inputs[0].toArray()))
                                                 .toJson(QJsonDocument::Compact))
                               .toUtf8());
            }
            file.close();

            QJsonObject out;
            out["path"] = path;
            out["format"] = format;
            out["size"] = QFileInfo(path).size();
            cb(true, out, {});
        };
    }

    // ── File binary — read/write raw bytes ────────────────────────
    auto* binary_def = const_cast<NodeTypeDef*>(registry.find("file.binary"));
    if (binary_def && !binary_def->execute) {
        binary_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                 std::function<void(bool, QJsonValue, QString)> cb) {
            QString op = params.value("operation").toString("read");
            QString path = params.value("path").toString();
            if (path.isEmpty()) {
                cb(false, {}, "File path is required");
                return;
            }

            if (op == "read") {
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly)) {
                    cb(false, {}, "Cannot open file: " + file.errorString());
                    return;
                }
                QByteArray data = file.readAll();
                QJsonObject out;
                out["path"] = path;
                out["size"] = data.size();
                out["base64"] = QString::fromLatin1(data.toBase64());
                cb(true, out, {});
            } else {
                // Only 'read' is implemented — never report a write that didn't happen.
                cb(false, {}, QString("File binary: operation '%1' is not implemented").arg(op));
            }
        };
    }

    // ── File compress — zip/gzip ──────────────────────────────────
    auto* compress_def = const_cast<NodeTypeDef*>(registry.find("file.compress"));
    if (compress_def && !compress_def->execute) {
        compress_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                   std::function<void(bool, QJsonValue, QString)> cb) {
            QString path = params.value("path").toString();
            if (path.isEmpty()) {
                cb(false, {}, "File path is required");
                return;
            }

            // Use qCompress for basic gzip-style compression
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                cb(false, {}, "Cannot open file: " + file.errorString());
                return;
            }
            QByteArray data = file.readAll();
            QByteArray compressed = qCompress(data);
            QString out_path = path + ".qz";
            QFile out_file(out_path);
            if (!out_file.open(QIODevice::WriteOnly)) {
                cb(false, {}, "Cannot write compressed file");
                return;
            }
            out_file.write(compressed);

            QJsonObject out;
            out["input_path"] = path;
            out["output_path"] = out_path;
            out["original_size"] = data.size();
            out["compressed_size"] = compressed.size();
            cb(true, out, {});
        };
    }

    // ── HTML Extract — regex-based extraction ─────────────────────
    auto* html_def = const_cast<NodeTypeDef*>(registry.find("format.html_extract"));
    if (html_def && !html_def->execute) {
        html_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            if (inputs.isEmpty()) {
                cb(false, {}, "No HTML input");
                return;
            }
            QString html;
            if (inputs[0].isString())
                html = inputs[0].toString();
            else if (inputs[0].isObject())
                html = inputs[0].toObject().value("content").toString(inputs[0].toObject().value("data").toString());
            if (html.isEmpty()) {
                cb(false, {}, "No HTML content found in input");
                return;
            }

            QString selector = params.value("selector").toString();
            QString attr = params.value("attribute").toString("text");

            // Basic tag extraction — match tags by element name from selector
            // e.g. selector "div" extracts all <div>...</div> content
            QString tag_name = selector.section('.', 0, 0).section('#', 0, 0).trimmed();
            if (tag_name.isEmpty())
                tag_name = "div";

            QRegularExpression re(QString("<%1[^>]*>(.*?)</%1>").arg(QRegularExpression::escape(tag_name)),
                                  QRegularExpression::DotMatchesEverythingOption);
            auto it = re.globalMatch(html);
            QJsonArray results;
            while (it.hasNext()) {
                auto m = it.next();
                results.append(m.captured(1).trimmed());
            }

            QJsonObject out;
            out["selector"] = selector;
            out["matches"] = results;
            out["count"] = results.size();
            cb(true, out, {});
        };
    }

    // ── RSS Read — fetch and parse RSS/Atom XML ───────────────────
    auto* rss_def = const_cast<NodeTypeDef*>(registry.find("utility.rss_read"));
    if (rss_def && !rss_def->execute) {
        rss_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                              std::function<void(bool, QJsonValue, QString)> cb) {
            const QString url = params.value("url").toString();
            if (url.isEmpty()) {
                cb(false, {}, "RSS URL is required");
                return;
            }
            const int limit = std::max(1, static_cast<int>(params.value("limit").toDouble(20)));
            fetch_bytes(url, [cb, url, limit](bool ok, const QByteArray& xml, const QString& err) {
                if (!ok) {
                    cb(false, {}, err);
                    return;
                }
                services::RSSFeed feed;
                feed.id = feed.name = feed.source = QUrl(url).host();
                feed.url = url;
                const QVector<services::NewsArticle> items = services::NewsService::parse_rss_xml(xml, feed);
                if (items.isEmpty()) {
                    cb(false, {}, QStringLiteral("%1 has no RSS or Atom items").arg(url));
                    return;
                }
                QJsonArray out;
                for (const services::NewsArticle& a : items) {
                    if (out.size() >= limit)
                        break;
                    out.append(QJsonObject{
                        {"title", a.headline},
                        {"link", a.link},
                        {"summary", a.summary},
                        // EVENT-STAMP: a story's publication instant, not a trading session
                        {"published", a.sort_ts > 0 ? QDateTime::fromSecsSinceEpoch(a.sort_ts, QTimeZone::UTC)
                                                          .toString(Qt::ISODate)
                                                    : QString()}});
                }
                cb(true, QJsonObject{{"url", url}, {"count", out.size()}, {"items", out}}, {});
            });
        };
    }

    // ── Database — a SQLite file the user names, read-only ─────────────
    // (It used QSqlDatabase::database(), a default connection the app never opens, so it always
    // failed; the app's own databases stay out of reach.)
    auto* db_def = const_cast<NodeTypeDef*>(registry.find("utility.database"));
    if (db_def && !db_def->execute) {
        db_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                             std::function<void(bool, QJsonValue, QString)> cb) {
            const QString query = params.value("query").toString().trimmed();
            const QString file = params.value("file").toString().trimmed();
            if (query.isEmpty()) {
                cb(false, {}, "SQL query is required");
                return;
            }
            const QFileInfo fi(file);
            if (file.isEmpty() || !fi.isFile()) {
                cb(false, {}, file.isEmpty() ? QStringLiteral("Choose a SQLite file") : QStringLiteral("No file %1").arg(file));
                return;
            }
            const QString path = fi.canonicalFilePath();
            const QString own = QFileInfo(AppPaths::root()).canonicalFilePath();
            if (!own.isEmpty() && (path == own || path.startsWith(own + QLatin1Char('/')))) {
                cb(false, {}, "The app's own databases are not readable from a workflow");
                return;
            }
            static std::atomic<int> seq{0};
            const QString conn = QStringLiteral("wf_db_%1").arg(++seq);
            QJsonArray rows;
            QString error;
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
                db.setDatabaseName(path);
                db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
                if (!db.open()) {
                    error = QStringLiteral("Cannot open %1: %2").arg(path, db.lastError().text());
                } else {
                    QSqlQuery q(db);
                    if (!q.exec(query)) {
                        error = QStringLiteral("SQL error: ") + q.lastError().text();
                    } else {
                        const QSqlRecord rec = q.record();
                        while (q.next() && rows.size() < 100000) {
                            QJsonObject row;
                            for (int c = 0; c < rec.count(); ++c) {
                                const QVariant v = q.value(c);
                                const int t = v.typeId();
                                row[rec.fieldName(c)] = v.isNull() ? QJsonValue()
                                                        : (t == QMetaType::Double || t == QMetaType::Int ||
                                                           t == QMetaType::LongLong)
                                                            ? QJsonValue(v.toDouble())
                                                            : QJsonValue(v.toString());
                            }
                            rows.append(row);
                        }
                    }
                    q.finish();
                }
                db.close();
            }
            QSqlDatabase::removeDatabase(conn);
            if (!error.isEmpty()) {
                cb(false, {}, error);
                return;
            }
            cb(true, QJsonObject{{"file", path}, {"query", query}, {"row_count", rows.size()}, {"rows", rows}}, {});
        };
    }

    // ── API Call — via HttpClient with auth ───────────────────────
    auto* api_def = const_cast<NodeTypeDef*>(registry.find("utility.api_call"));
    if (api_def && !api_def->execute) {
        api_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                              std::function<void(bool, QJsonValue, QString)> cb) {
            const QString url = params.value("url").toString();
            if (url.isEmpty()) {
                cb(false, {}, "URL is required");
                return;
            }
            QJsonObject headers = json_param(params.value("headers"));
            const QString auth = params.value("auth_type").toString("none");
            const QString value = params.value("auth_value").toString();
            if (auth != QLatin1String("none") && value.isEmpty()) {
                cb(false, {}, QStringLiteral("Auth type %1 needs an Auth Value").arg(auth));
                return;
            }
            if (auth == QLatin1String("bearer") || auth == QLatin1String("oauth2"))
                headers.insert("Authorization", QStringLiteral("Bearer ") + value);
            else if (auth == QLatin1String("api_key"))
                headers.insert("X-API-Key", value);
            else if (auth == QLatin1String("basic"))
                headers.insert("Authorization", QStringLiteral("Basic ") + QString::fromLatin1(value.toUtf8().toBase64()));
            send_http(params.value("method").toString("GET"), url, headers, request_body(params, inputs),
                      static_cast<int>(params.value("timeout_sec").toDouble(30) * 1000),
                      std::clamp(static_cast<int>(params.value("retry_count").toDouble(0)), 0, 5), std::move(cb));
        };
    }

    LOG_INFO("ServiceBridges", "Utility bridges wired");
}

static void wire_mcp_bridges(NodeRegistry& registry) {
    auto* def = const_cast<NodeTypeDef*>(registry.find("mcp.tool_call"));
    if (!def)
        return;

    def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                      std::function<void(bool, QJsonValue, QString)> cb) {
        QString tool = params.value("tool").toString().trimmed();

        // If input is from a Tool Picker node it carries { "tool": "...", "args": {...} }
        // — use those values when the param isn't explicitly set.
        QJsonObject input_obj;
        if (!inputs.isEmpty() && inputs[0].isObject())
            input_obj = inputs[0].toObject();

        if (tool.isEmpty())
            tool = input_obj.value("tool").toString().trimmed();
        if (tool.isEmpty()) {
            cb(false, {}, "MCP Tool: no tool selected — set the 'Tool' param or connect a Tool Picker node");
            return;
        }

        // Args: prefer "args" sub-object from Tool Picker, else pass the whole input object
        QJsonObject args;
        if (input_obj.contains("args") && input_obj.value("args").isObject())
            args = input_obj.value("args").toObject();
        else if (!input_obj.contains("tool"))
            args = input_obj; // plain data input, not a Tool Picker output

        (void)QtConcurrent::run([tool, args, cb]() {
            auto& svc = mcp::McpService::instance();
            mcp::ToolResult result;

            // Support both "serverId__toolName" and bare tool name
            if (tool.contains("__")) {
                result = svc.execute_openai_function(tool, args);
            } else {
                result = svc.execute_tool(mcp::INTERNAL_SERVER_ID, tool, args);
            }

            if (!result.success) {
                cb(false, {}, result.error.isEmpty() ? "MCP tool failed" : result.error);
                return;
            }

            // Return the result data; wrap primitive values in an object
            QJsonValue out =
                result.data.isNull() || result.data.isUndefined() ? QJsonValue(result.to_json()) : result.data;
            cb(true, out, {});
            LOG_DEBUG("McpBridge", QString("Tool '%1' executed successfully").arg(tool));
        });
    };

    LOG_INFO("ServiceBridges", "MCP bridge wired");
}

void wire_all_bridges(NodeRegistry& registry) {
    wire_mcp_bridges(registry);
    wire_market_data_bridges(registry);
    wire_trading_bridges(registry);
    wire_agent_bridges(registry);
    wire_utility_bridges(registry);

    // Wire any remaining nullptr executors with a loud failure
    int wired_count = 0;
    QStringList missing;
    for (const auto& def : registry.all()) {
        if (!def.execute) {
            auto* mutable_def = const_cast<NodeTypeDef*>(registry.find(def.type_id));
            if (mutable_def) {
                // No real implementation exists for this node. Fail loudly rather
                // than pass inputs through as a fake success (a "cancelled" order
                // or "generated" PDF that never happened).
                mutable_def->execute = [type_id = def.type_id](const QJsonObject&, const QVector<QJsonValue>&,
                                                               std::function<void(bool, QJsonValue, QString)> cb) {
                    cb(false, {}, QString("Node '%1' is not implemented").arg(type_id));
                };
                wired_count++;
                missing << def.type_id;
            }
        }
    }

    missing.sort();
    // Retired: nodes that never did what they said (a trigger with no event source, a loop that
    // passed the data through once, an order type with no execution path). Kept registered so a
    // saved workflow still shows them and stops there with the reason; hidden from the palette.
    const QString use_manual = QStringLiteral("Use Manual Trigger, Price Alert or News Event.");
    const QList<QPair<QString, QString>> retired = {
        {"trigger.schedule", "Schedules are not run: a workflow runs when you press RUN. Use Manual Trigger."},
        {"trigger.webhook", "No webhook server is wired, so it never fires. " + use_manual},
        {"trigger.cron_market", "No market-hours schedule is wired, so it never fires. " + use_manual},
        {"trigger.portfolio_drift", "No portfolio watch is wired, so it never fires. " + use_manual},
        {"trigger.market_event", "No market-event source is wired, so it never fires. " + use_manual},
        {"control.loop", "It passed the data through once instead of looping."},
        {"control.error_handler", "A failure stops the run before it is reached: use Continue on Fail on the node."},
        {"control.execute_workflow", "Running another workflow from a node is not built."},
        {"transform.reshape", "Not built."},
        {"transform.resample", "It passed the data through unchanged."},
        {"format.xml", "It passed the data through unchanged."},
        {"utility.cache_node", "With a key it returned an earlier run's data in place of what arrived."},
        {"file.pdf_generate", "Not built: use EXPORT in the screens."},
        {"file.image_chart", "Not built: use EXPORT in the screens."},
        {"trading.get_holdings", "Use Get Positions."},
        {"trading.close_position", "No order path is built for it: use Place Order (opposite side)."},
        {"trading.bracket_order", "No order path is built for it: use Place Order and the safety nodes."},
        {"trading.trailing_stop", "No order path is built for it: use Place Order and the safety nodes."},
        {"trading.scale_in", "No order path is built for it: use Place Order."},
        {"analytics.backtest", "Backtests run in BACKTEST (ALGO strategies too, with optimise and walk-forward)."},
        {"analytics.correlation_matrix", "Not built."},
        {"analytics.factor_model", "Not built here: ALGO › FACTORS measures a factor."},
        {"analytics.pairs_trading", "Not built."},
        {"market.screener", "Not built here: use the SCREENER tab."},
    };
    for (const auto& [id, reason] : retired) {
        auto* def = const_cast<NodeTypeDef*>(registry.find(id));
        if (!def)
            continue;
        def->retired = reason;
        def->description = QStringLiteral("Retired: ") + reason;
        def->execute = [name = def->display_name, reason](const QJsonObject&, const QVector<QJsonValue>&,
                                                          std::function<void(bool, QJsonValue, QString)> cb) {
            cb(false, {}, QStringLiteral("%1 is retired: %2").arg(name, reason));
        };
    }

    LOG_INFO("ServiceBridges", QString("All bridges wired (%1 not-implemented fallbacks: %2)")
                                   .arg(wired_count)
                                   .arg(missing.join(QStringLiteral(", "))));
}

} // namespace finterm::workflow
