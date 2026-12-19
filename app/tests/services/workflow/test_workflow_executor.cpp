// test_workflow_executor.cpp — the workflow engine's routing rules, run on the
// real WorkflowExecutor with scripted node types (no services, no network).
//
// The node registry is defined here: each test registers the node types it
// needs, so a node's behaviour is in view next to the graph that uses it.

#include "services/workflow/AuditLogger.h"
#include "services/workflow/ConfirmationService.h"
#include "services/workflow/ExpressionEngine.h"
#include "services/workflow/NodeRegistry.h"
#include "services/workflow/WorkflowExecutor.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPushButton>
#include <QtTest/QtTest>

using namespace finterm::workflow;
using Callback = std::function<void(bool, QJsonValue, QString)>;

// ── Test doubles: registry filled by the tests, audit log that records nothing ──
NodeRegistry& NodeRegistry::instance() {
    static NodeRegistry r;
    return r;
}
NodeRegistry::NodeRegistry() {}
void NodeRegistry::register_builtin_nodes() {}
void NodeRegistry::register_type(NodeTypeDef d) {
    registry_.insert(d.type_id, d);
}
const NodeTypeDef* NodeRegistry::find(const QString& t) const {
    auto it = registry_.constFind(t);
    return it == registry_.constEnd() ? nullptr : &*it;
}
AuditLogger::AuditLogger() {}
AuditLogger& AuditLogger::instance() {
    static AuditLogger a;
    return a;
}
void AuditLogger::log(AuditAction, const QString&, const QString&, const QString&, const QString&, const QJsonObject&,
                      bool) {}

namespace {

QStringList g_ran; // node ids in the order they executed

QJsonObject first_obj(const QVector<QJsonValue>& in) {
    return in.isEmpty() ? QJsonObject{} : in[0].toObject();
}

void reg(const QString& id, std::function<void(const QJsonObject&, const QVector<QJsonValue>&, Callback)> f) {
    NodeTypeDef d;
    d.type_id = id;
    d.execute = std::move(f);
    NodeRegistry::instance().register_type(d);
}

NodeDef node(const QString& id, const QString& type, bool disabled = false) {
    NodeDef n;
    n.id = id;
    n.type = type;
    n.disabled = disabled;
    return n;
}

EdgeDef edge(const QString& s, const QString& sp, const QString& t, const QString& tp = "input_0") {
    EdgeDef e;
    e.id = s + "->" + t;
    e.source_node = s;
    e.source_port = sp;
    e.target_node = t;
    e.target_port = tp;
    return e;
}

void spin_until(const std::function<bool()>& done, int ms = 5000) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QCoreApplication::processEvents();
}

// `during(ex)` runs once the workflow has started (to answer a dialog, press stop, …).
WorkflowExecutionResult run(const WorkflowDef& wf, const std::function<void(WorkflowExecutor&)>& during = {}) {
    g_ran.clear();
    WorkflowExecutor ex;
    bool done = false;
    WorkflowExecutionResult res;
    QObject::connect(&ex, &WorkflowExecutor::execution_finished, [&](const WorkflowExecutionResult& r) {
        res = r;
        done = true;
    });
    ex.execute(wf);
    if (during)
        during(ex);
    spin_until([&] { return done; });
    return res;
}

QMessageBox* open_question() {
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* b = qobject_cast<QMessageBox*>(w); b && b->isVisible())
            return b;
    return nullptr;
}

NodeDef named(const QString& id, const QString& type) {
    NodeDef d = node(id, type);
    d.name = id;
    d.parameters = QJsonObject{{"id", id}};
    return d;
}

// trigger → live order (asks the user, as Place Order does for a live account).
WorkflowDef live_order_workflow() {
    WorkflowDef wf;
    wf.id = "live";
    wf.nodes = {named("trig", "trigger"), named("order", "live_order")};
    wf.edges = {edge("trig", "output_main", "order")};
    return wf;
}

// A parameter reads the data that arrives: "{{$input.qty}}" keeps the number's type, a text
// placeholder fills in, and a field the data lacks fails the node before it acts.
void check_params_read_what_arrives() {
    static QJsonObject seen;
    reg("signal", [](auto&, auto&, Callback cb) {
        cb(true, QJsonObject{{"symbol", "MSFT"}, {"qty", 7}, {"px", 412.5}}, {});
    });
    reg("order_spy", [](auto& p, auto&, Callback cb) {
        seen = p;
        g_ran << QStringLiteral("order");
        cb(true, QJsonObject{}, {});
    });
    WorkflowDef wf;
    wf.id = "params";
    NodeDef order = node("order", "order_spy");
    order.name = "Order";
    order.parameters = QJsonObject{{"symbol", "{{$input.symbol}}"},
                                   {"quantity", "={{ $input.qty }}"},
                                   {"note", "buy {{$input.qty}} {{$input.symbol}} at {{$input.px}}"},
                                   {"template", "Hello {{name}}"}};
    wf.nodes = {node("sig", "signal"), order};
    wf.edges = {edge("sig", "output_main", "order")};
    auto res = run(wf);
    QVERIFY2(res.success, qPrintable(res.error));
    QCOMPARE(seen.value("symbol").toString(), QStringLiteral("MSFT"));
    QVERIFY(seen.value("quantity").isDouble());
    QCOMPARE(seen.value("quantity").toDouble(), 7.0);
    QCOMPARE(seen.value("note").toString(), QStringLiteral("buy 7 MSFT at 412.5"));
    QCOMPARE(seen.value("template").toString(), QStringLiteral("Hello {{name}}")); // the node's own syntax

    order.parameters = QJsonObject{{"quantity", "{{$input.quantity}}"}};
    wf.nodes = {node("sig", "signal"), order};
    res = run(wf);
    QVERIFY(!res.success);
    QVERIFY2(!g_ran.contains("order"), "the order ran without its quantity");
    QVERIFY2(res.error.contains("quantity") && res.error.contains("it has:"), qPrintable(res.error));
    // A number parameter filled with text: "7" becomes 7, "seven" fails before the node runs.
    NodeTypeDef typed;
    typed.type_id = "typed_order";
    typed.parameters = {ParamDef{"quantity", "Quantity", "number", 1, {}, "", true}};
    typed.execute = [](auto& p, auto&, Callback cb) {
        seen = p;
        g_ran << QStringLiteral("order");
        cb(true, QJsonObject{}, {});
    };
    NodeRegistry::instance().register_type(typed);
    reg("text_signal", [](auto&, auto&, Callback cb) { cb(true, QJsonObject{{"qty", "7"}, {"bad", "seven"}}, {}); });
    NodeDef t = node("order", "typed_order");
    t.parameters = QJsonObject{{"quantity", "{{$input.qty}}"}};
    wf.nodes = {node("sig", "text_signal"), t};
    res = run(wf);
    QVERIFY2(res.success, qPrintable(res.error));
    QVERIFY(seen.value("quantity").isDouble());
    QCOMPARE(seen.value("quantity").toDouble(), 7.0);
    t.parameters = QJsonObject{{"quantity", "{{$input.bad}}"}};
    wf.nodes = {node("sig", "text_signal"), t};
    res = run(wf);
    QVERIFY(!res.success);
    QVERIFY2(!g_ran.contains("order"), "the order ran with a quantity that is not a number");
    QVERIFY2(res.error.contains("Quantity") && res.error.contains("seven"), qPrintable(res.error));
}

// If / Else: a field the data lacks is an error, never 0 (the "RSI < 30 buys on no RSI" trap); an
// empty condition on a record is an error, not True.
void check_if_else_conditions() {
    bool r = false;
    const QJsonObject bar{{"rsi", 25.0}, {"close", "101.5"}, {"ok", true}};
    QVERIFY(ExpressionEngine::evaluate_condition("$input.rsi < 30", bar, &r).isEmpty() && r);
    QVERIFY(ExpressionEngine::evaluate_condition("={{$input.rsi >= 30}}", bar, &r).isEmpty() && !r);
    QVERIFY(ExpressionEngine::evaluate_condition("{{ rsi < 30 }}", bar, &r).isEmpty() && r);
    QVERIFY(ExpressionEngine::evaluate_condition("$input.close > 100", bar, &r).isEmpty() && r); // text number
    QVERIFY(ExpressionEngine::evaluate_condition("$input.ok", bar, &r).isEmpty() && r);
    r = true;
    const QString e = ExpressionEngine::evaluate_condition("$input.RSI < 30", bar, &r);
    QVERIFY2(e.contains("RSI") && e.contains("it has:"), qPrintable(e));
    QVERIFY(!ExpressionEngine::evaluate_condition("$input.rsi < thirty", bar, &r).isEmpty());
    QVERIFY(!ExpressionEngine::evaluate_condition("$input.missing", bar, &r).isEmpty());
    QVERIFY(!ExpressionEngine::evaluate_condition("", bar, &r).isEmpty());
    QVERIFY(ExpressionEngine::evaluate_condition("", QJsonValue(0.0), &r).isEmpty() && !r);

    // Rows (Historical Data, Technical Indicators): the latest bar is $input.last, or -1.
    const QJsonArray rows{QJsonObject{{"rsi", 55.0}}, QJsonObject{{"rsi", 28.0}}};
    QVERIFY(ExpressionEngine::evaluate_condition("$input.last.rsi < 30", rows, &r).isEmpty() && r);
    QVERIFY(ExpressionEngine::evaluate_condition("$input.-2.rsi < 30", rows, &r).isEmpty() && !r);
    QVERIFY(ExpressionEngine::evaluate_condition("$input.0.rsi > 50", rows, &r).isEmpty() && r);
    const QString past = ExpressionEngine::evaluate_condition("$input.5.rsi < 30", rows, &r);
    QVERIFY2(past.contains("2 rows"), qPrintable(past));
    QString err;
    const QJsonObject p = ExpressionEngine::resolve_params(QJsonObject{{"q", "{{$input.last.rsi}}"}}, rows, &err);
    QVERIFY2(err.isEmpty(), qPrintable(err));
    QCOMPARE(p.value("q").toDouble(), 28.0);
}

} // namespace

class TestWorkflowExecutor : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        // Each node logs its own id; behaviour comes from its type.
        reg("trigger", [](auto& p, auto&, Callback cb) {
            g_ran << p.value("id").toString();
            cb(true, QJsonObject{{"triggered", true}}, {});
        });
        reg("market_closed", [](auto& p, auto& in, Callback cb) {
            g_ran << p.value("id").toString();
            QJsonObject o = first_obj(in);
            o["_branch"] = "false";
            cb(true, o, {});
        });
        // A fail-closed safety check: passes only when the order has a quantity.
        reg("check", [](auto& p, auto& in, Callback cb) {
            g_ran << p.value("id").toString();
            QJsonObject o = first_obj(in);
            o["_branch"] = o.contains("quantity") ? "true" : "false";
            cb(true, o, {});
        });
        reg("pass", [](auto& p, auto& in, Callback cb) {
            g_ran << p.value("id").toString();
            cb(true, in.isEmpty() ? QJsonValue{} : in[0], {});
        });
        reg("fail", [](auto& p, auto&, Callback cb) {
            g_ran << p.value("id").toString();
            cb(false, {}, "limit exceeded");
        });
        // The Place Order shape for a live account: ask, and "place" (log "placed:<id>") only on a Yes.
        reg("live_order", [](auto& p, auto&, Callback cb) {
            const QString id = p.value("id").toString();
            ConfirmationRequest req;
            req.type = ConfirmationType::Trade;
            req.risk = RiskLevel::High;
            req.title = "BUY SPY x1";
            req.message = "Place market buy order for 1 of SPY (LIVE)";
            req.paper_trading = false;
            ConfirmationService::instance().request(req, [cb, id](bool yes, const QString& notes) {
                if (!yes) {
                    cb(false, {}, "Order rejected by user: " + notes);
                    return;
                }
                g_ran << "placed:" + id;
                cb(true, QJsonObject{{"order_id", "1"}}, {});
            });
        });
    }

    void cleanup() { QVERIFY(ConfirmationService::instance().pending_ids().isEmpty()); }

    // A live order asks the user: the run waits on the answer, and a Yes places it.
    // (Nothing used to show the question: the run waited for ever.)
    void live_order_asks_and_yes_places_it() {
        bool asked = false;
        const auto res = run(live_order_workflow(), [&](WorkflowExecutor&) {
            spin_until([] { return open_question() != nullptr; });
            QMessageBox* box = open_question();
            asked = box != nullptr;
            if (box) {
                QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
                box->button(QMessageBox::Yes)->click();
            }
        });
        QVERIFY(asked);
        QVERIFY2(res.success, qPrintable(res.error));
        QVERIFY(g_ran.contains("placed:order"));
    }

    void live_order_no_or_closing_the_dialog_does_not_place_it() {
        for (const bool close_window : {false, true}) {
            const auto res = run(live_order_workflow(), [&](WorkflowExecutor&) {
                spin_until([] { return open_question() != nullptr; });
                QMessageBox* box = open_question();
                QVERIFY(box);
                if (close_window)
                    box->reject(); // Esc / the window's close button
                else
                    box->button(QMessageBox::No)->click();
            });
            QVERIFY(!res.success);
            QVERIFY(!g_ran.contains("placed:order"));
            QVERIFY2(res.error.startsWith("order: Order rejected by user"), qPrintable(res.error));
        }
    }

    // STOP while the question is open: the order fails at once and the question goes away.
    void stop_while_asking_denies_the_order() {
        const auto res = run(live_order_workflow(), [&](WorkflowExecutor& ex) {
            spin_until([] { return open_question() != nullptr; });
            QVERIFY(open_question());
            ex.stop();
        });
        QVERIFY(!res.success);
        QVERIFY(!g_ran.contains("placed:order"));
        spin_until([] { return open_question() == nullptr; }, 1000);
        QVERIFY(!open_question());
    }

    // Another branch fails while the order is waiting: the run is over, so the order is not placed.
    void a_failed_branch_denies_a_waiting_order() {
        WorkflowDef wf = live_order_workflow();
        wf.nodes << named("risk", "fail");
        wf.edges << edge("trig", "output_main", "risk");
        const auto res = run(wf);
        QVERIFY(!res.success);
        QVERIFY(!g_ran.contains("placed:order"));
        QVERIFY(!open_question() || (spin_until([] { return open_question() == nullptr; }, 1000), !open_question()));
    }

    // The run's error is the failing node's own reason, not "Execution stopped".
    void a_failure_reports_the_node_and_its_reason() {
        WorkflowDef wf;
        wf.id = "fails";
        wf.nodes = {named("trig", "trigger"), named("Risk check", "fail"), named("after", "pass")};
        wf.edges = {edge("trig", "output_main", "Risk check"), edge("Risk check", "output_main", "after")};
        const auto res = run(wf);
        QVERIFY(!res.success);
        QCOMPARE(res.error, QStringLiteral("Risk check: limit exceeded"));
        QVERIFY(!g_ran.contains("after"));
    }

    // The Pre-Trade Compliance shape with the market closed: the "open" branch
    // is skipped, so nothing below it — the risk checks and the ORDER — may run.
    void skipped_branch_does_not_reach_the_order() {
        WorkflowDef wf;
        wf.id = "pretrade";
        auto n = [](const QString& id, const QString& type) {
            NodeDef d = node(id, type);
            d.parameters = QJsonObject{{"id", id}};
            return d;
        };
        wf.nodes = {n("trig", "trigger"), n("hours", "market_closed"), n("risk", "check"), n("size", "check"),
                    n("order", "pass"),   n("rejected", "pass")};
        wf.edges = {edge("trig", "output_main", "hours"), edge("hours", "output_open", "risk"),
                    edge("hours", "output_closed", "rejected"), edge("risk", "output_pass", "size"),
                    edge("size", "output_pass", "order")};
        const auto res = run(wf);
        QVERIFY(res.success);
        QVERIFY2(!g_ran.contains("order"), qPrintable("ran: " + g_ran.join(",")));
        QVERIFY2(!g_ran.contains("size"), qPrintable("ran: " + g_ran.join(",")));
        QVERIFY(g_ran.contains("rejected"));
    }

    void params_read_what_arrives() { check_params_read_what_arrives(); }
    void if_else_never_reads_a_missing_field_as_zero() { check_if_else_conditions(); }
};

QTEST_MAIN(TestWorkflowExecutor)
#include "test_workflow_executor.moc"
