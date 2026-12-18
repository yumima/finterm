// test_workflow_executor.cpp — the workflow engine's routing rules, run on the
// real WorkflowExecutor with scripted node types (no services, no network).
//
// The node registry is defined here: each test registers the node types it
// needs, so a node's behaviour is in view next to the graph that uses it.

#include "services/workflow/AuditLogger.h"
#include "services/workflow/NodeRegistry.h"
#include "services/workflow/WorkflowExecutor.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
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

WorkflowExecutionResult run(const WorkflowDef& wf) {
    g_ran.clear();
    WorkflowExecutor ex;
    bool done = false;
    WorkflowExecutionResult res;
    QObject::connect(&ex, &WorkflowExecutor::execution_finished, [&](const WorkflowExecutionResult& r) {
        res = r;
        done = true;
    });
    ex.execute(wf);
    QElapsedTimer t;
    t.start();
    while (!done && t.elapsed() < 5000)
        QCoreApplication::processEvents();
    return res;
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
};

QTEST_MAIN(TestWorkflowExecutor)
#include "test_workflow_executor.moc"
