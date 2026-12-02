# finterm agents

The Python side of finterm's agents. `AgentService` (C++) runs
`finagent_core/main.py` with one JSON payload; see
`finagent_core/README.md`.

## Layout

| Folder | What it is |
|--------|------------|
| `finagent_core/` | The runtime: agent factory and loader, core agent (+ streaming), personas, SuperAgent routing, execution planner, number grounding, skills, runtimes (local / Anthropic / MCP bridge). Its own agent cards are in `finagent_core/configs/*.json`. |
| `TraderInvestorsAgent/` | Investor-persona agents (Buffett, Graham, …), defined in `configs/agent_definitions.json`. |
| `EconomicAgents/` | Economic-school agents, in `configs/agent_definitions.json`. |
| `GeopoliticsAgents/` | Geopolitics agents (Prisoners of Geography, Grand Chessboard, World Order), in `configs/agent_definitions.json`. |
| `hedgeFundAgents/` | The Renaissance Technologies team agent (`renaissance_technologies_hedge_fund_agent/`) and `configs/team_config.json`. |
| `deepagents/` | Deep Agent: planner with sub-agents (`cli.py` is the entry). |
| `rdagents/` | RD-Agent jobs: worker, finterm scenarios, MCP server, log viewer. |
| `evals/` | Eval harness (runner, fixtures, parity, traces) and its tests; `evals/conformance/` checks engine API conformance. |
| `ci/` | Nightly SDK eval and vendored-skills diff (see `ci/README.md`). |

Agents are discovered from the folders above by
`finagent_core/agent_loader.py` (`KNOWN_AGENT_DIRS`): each folder's
`configs/*.json`, then its top-level Python files.

## Tests

`ctest -R agent_suites` runs `finagent_core/tests`, `evals/tests` and
`evals/conformance` in the app's Python environment (skipped without
pytest/agno).
