// NavigationTools.cpp — Tab switching MCP tools (Qt port)

#include "mcp/tools/NavigationTools.h"

#include "app/DockScreenRouter.h"
#include "core/events/EventBus.h"
#include "core/logging/Logger.h"
#include "mcp/AsyncDispatch.h"

#include <QApplication>
#include <QPromise>
#include <QVariantMap>
#include <QWidget>

#include <algorithm>

namespace finterm::mcp::tools {

static constexpr const char* TAG = "NavTools";

struct TabEntry {
    const char* name;
    const char* display_name;
    int index;
};

// Indices must match DockScreenRouter screen IDs used in MainWindow
static const TabEntry TAB_MAP[] = {
    {"dashboard", "Dashboard", 0},
    {"markets", "Markets", 1},
    {"crypto_trading", "Crypto Trading", 2},
    {"news", "News", 3},
    {"watchlist", "Watchlist", 4},
    {"dbnomics", "DBnomics", 5},
    {"surface_analytics", "Surface Analytics", 6},
    {"notes", "Notes", 7},
    {"report_builder", "Report Builder", 8},
    {"profile", "Profile", 9},
    {"settings", "Settings", 10},
    {"about", "About", 11},
    {"agent_config", "Agent Studio", 14},
    {"economics", "Economics", 15},
    {"geopolitics", "Geopolitics", 16},
    {"quantlib", "QuantLib Suite", 17},
    {"algo_trading", "Strategy", 18},
    {"backtesting", "Backtesting", 19},
    {"node_editor", "Node Editor", 20},
    {"code_editor", "Code Editor", 21},
    {"ma_analytics", "M&A Analytics", 22},
    {"data_sources", "Data Sources", 23},
    {"gov_data", "Government Data", 24},
    {"docs", "Documentation", 26},
    {"futures", "Futures", 27},
};

static constexpr int TAB_COUNT = static_cast<int>(sizeof(TAB_MAP) / sizeof(TAB_MAP[0]));

static int find_tab_index(const QString& name) {
    QString lower = name.toLower();

    // Exact match on id
    for (int i = 0; i < TAB_COUNT; ++i) {
        if (lower == TAB_MAP[i].name)
            return TAB_MAP[i].index;
    }

    // Partial match on display name
    for (int i = 0; i < TAB_COUNT; ++i) {
        if (QString(TAB_MAP[i].display_name).toLower().contains(lower))
            return TAB_MAP[i].index;
    }

    // The name STRATEGY had before.
    if (QStringLiteral("algo trading").contains(lower))
        return find_tab_index(QStringLiteral("algo_trading"));

    return -1;
}

static QString find_tab_name(int idx) {
    for (int i = 0; i < TAB_COUNT; ++i) {
        if (TAB_MAP[i].index == idx)
            return TAB_MAP[i].name;
    }
    return {};
}

std::vector<ToolDef> get_navigation_tools() {
    std::vector<ToolDef> tools;

    // ── navigate_to_tab ─────────────────────────────────────────────────
    {
        ToolDef t;
        t.name = "navigate_to_tab";
        t.description = "Navigate to a specific terminal screen by name (e.g. dashboard, markets, news, "
                        "watchlist, portfolio, equity_research, screener, settings). Call list_tabs for every "
                        "screen available.";
        t.category = "navigation";
        t.input_schema.properties =
            QJsonObject{{"tab", QJsonObject{{"type", "string"}, {"description", "Screen name to navigate to"}}}};
        t.input_schema.required = {"tab"};
        t.handler = [](const QJsonObject& args) -> ToolResult {
            QString tab = args["tab"].toString();
            if (tab.isEmpty())
                return ToolResult::fail("Missing 'tab' parameter");

            int idx = find_tab_index(tab);
            if (idx < 0) {
                QString valid;
                for (int i = 0; i < TAB_COUNT; ++i) {
                    if (!valid.isEmpty())
                        valid += ", ";
                    valid += TAB_MAP[i].name;
                }
                return ToolResult::fail("Unknown tab '" + tab + "'. Valid tabs: " + valid);
            }

            // Publish event for listeners of nav.switch_screen
            EventBus::instance().publish("nav.switch_screen",
                                         QVariantMap{{"screen_id", find_tab_name(idx)}, {"tab_index", idx}});

            LOG_INFO(TAG, "Navigate to tab: " + tab);
            return ToolResult::ok("Navigated to " + tab, QJsonObject{{"tab_index", idx}, {"tab", tab}});
        };
        tools.push_back(std::move(t));
    }

    // ── list_tabs ───────────────────────────────────────────────────────
    {
        ToolDef t;
        t.name = "list_tabs";
        t.description = "List all available terminal screens with their names and indices.";
        t.category = "navigation";
        t.handler = [](const QJsonObject&) -> ToolResult {
            QJsonArray tabs;
            for (int i = 0; i < TAB_COUNT; ++i) {
                tabs.append(QJsonObject{
                    {"name", TAB_MAP[i].name}, {"display_name", TAB_MAP[i].display_name}, {"index", TAB_MAP[i].index}});
            }
            return ToolResult::ok_data(tabs);
        };
        tools.push_back(std::move(t));
    }

    // ── get_current_tab ─────────────────────────────────────────────────
    {
        ToolDef t;
        t.name = "get_current_tab";
        t.description = "Get the screen the user currently has active in the terminal (screen id and, "
                        "when it is a known tab, its display name).";
        t.category = "navigation";
        // Used to publish an event nothing answered and return "query sent" —
        // a success with no tab in it. Now reads the dock router's current
        // screen on the GUI thread (window that has focus, else the first).
        t.async_handler = [](const QJsonObject&, ToolContext ctx, std::shared_ptr<QPromise<ToolResult>> promise) {
            AsyncDispatch::callback_to_promise(qApp, std::move(ctx), promise, [](auto resolve) {
                QWidget* preferred = QApplication::activeWindow();
                QString screen_id;
                auto read_from = [&screen_id](QWidget* w) {
                    if (!w || !screen_id.isEmpty())
                        return;
                    for (auto* r : w->findChildren<finterm::DockScreenRouter*>()) {
                        screen_id = r->current_screen_id();
                        if (!screen_id.isEmpty())
                            return;
                    }
                };
                read_from(preferred);
                for (QWidget* w : QApplication::topLevelWidgets())
                    read_from(w);
                if (screen_id.isEmpty()) {
                    resolve(ToolResult::fail("No active screen could be determined."));
                    return;
                }
                QJsonObject out{{"screen_id", screen_id}};
                // The screen index is an id, not a position: the table has gaps
                // (12, 13, 25), so indexing the array with it reads past its end.
                const int idx = find_tab_index(screen_id);
                for (int i = 0; idx >= 0 && i < TAB_COUNT; ++i)
                    if (TAB_MAP[i].index == idx) {
                        out["display_name"] = TAB_MAP[i].display_name;
                        out["tab_index"] = TAB_MAP[i].index;
                        break;
                    }
                resolve(ToolResult::ok_data(out));
            });
        };
        tools.push_back(std::move(t));
    }

    return tools;
}

} // namespace finterm::mcp::tools
