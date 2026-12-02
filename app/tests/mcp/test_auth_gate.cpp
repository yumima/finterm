// The confirmation a destructive tool asks for: only "Yes" runs it.
// Dismissing the prompt (Cancel/Esc, the dialog's default) is a no.

#include "mcp/McpProvider.h"

#include <QCoreApplication>
#include <QTest>

using namespace finterm::mcp;

class TestAuthGate : public QObject {
    Q_OBJECT

    int runs_ = 0;

    ToolResult call_with(const ElicitResponse& answer) {
        ToolContext ctx;
        ctx.on_elicit = [answer](const ElicitRequest&) { return answer; };
        auto f = McpProvider::instance().call_tool_async("gate_probe_delete", {}, ctx);
        f.waitForFinished();
        return f.result();
    }

  private slots:
    void initTestCase() {
        ToolDef t;
        t.name = "gate_probe_delete";
        t.description = "test tool";
        t.is_destructive = true;
        t.handler = [this](const QJsonObject&) {
            ++runs_;
            return ToolResult::ok("ran");
        };
        McpProvider::instance().register_tools({t});
    }
    void init() { runs_ = 0; }

    void yes_runs_the_tool() {
        ElicitResponse a;
        a.value = true;
        QVERIFY(call_with(a).success);
        QCOMPARE(runs_, 1);
    }
    void no_denies() {
        ElicitResponse a;
        a.value = false;
        QVERIFY(!call_with(a).success);
        QCOMPARE(runs_, 0);
    }
    void dismissing_the_prompt_denies() {
        ElicitResponse a;
        a.declined = true;
        QVERIFY(!call_with(a).success);
        QCOMPARE(runs_, 0);
    }
    void no_prompt_surface_stays_advisory() {
        // No one to ask (headless runtime): a lesser-required destructive
        // tool runs with an advisory log, as before.
        ElicitResponse a;
        a.error = "no elicitation surface mounted";
        QVERIFY(call_with(a).success);
        QCOMPARE(runs_, 1);
    }
};

QTEST_GUILESS_MAIN(TestAuthGate)
#include "test_auth_gate.moc"
