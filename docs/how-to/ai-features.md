# AI features — configure and use

finterm's AI surface runs on two runtimes side-by-side: **Anthropic
Claude** (via `claude-agent-sdk`) and **a local OpenAI-compatible
server** (Ollama, vLLM, llama.cpp, LM Studio, …). Pick whichever
fits the moment — there's no silent failover, you choose which one
is active.

## 1. Pick a runtime

### Anthropic (Claude)

1. Get an API key from <https://console.anthropic.com>.
2. **Settings → AI Config** → provider dropdown → **Anthropic**.
3. Paste the key.  It lands in the OS keychain — never on disk in
   plain text.
4. Set this as the active profile.

### Local (hearth)

[hearth](https://github.com/hanlexon/hearth) runs AI models on your own
computer. It is a program of its own: it installs, updates and removes
itself, and goes on running when finterm closes. finterm finds it, asks
once, and connects:

- **Settings → AI Config** shows what was found — running, stopped,
  without a model, too old or too new, or not installed — and what to do
  about it: **Connect**, **Start**, **Disconnect**.
- Until you connect, finterm sends hearth nothing but the question what
  it is. "No thanks" is remembered.
- Connected, hearth serves memory search and read-aloud whoever you chat
  with. It serves chat too if you choose it, or have no other provider.
- **Disconnect** gives the chat back to the provider it had before, or
  to none. hearth itself stays as it is.
- **Start hearth when finterm opens** is there for a hearth that does not
  start by itself at login.

Chat addresses hearth's `primary_chat` role; hearth picks the model.
Override the address with `FINTERM_ENGINE_BASE_URL` or the provider's
base URL in **Settings → AI Config**.

**Bare Ollama, LM Studio, vLLM, llama.cpp?** Use the provider **hearth**
with that server's base URL (Ollama `http://localhost:11434`, vLLM
`http://localhost:8000`, LM Studio `http://localhost:1234`, llama.cpp
`http://localhost:8080`), or hearth in front of it: hearth is what sizes
the context, and a bare server's default can cut a long chat short.

**Web search is off.** hearth can search the web inside a chat; finterm
tells it not to, because the chat can see your portfolio: what the
model searches for leaves your computer, and a page it reads could try
to make it send more. **Settings → AI Config → "Let AI chat search the
web"** turns it on for chats (agents and one-shot analyses never get
it). Figures found only on the web are still taken out of an answer.

### No silent failover

If the active runtime is down, finterm tells you in the chat
surface — it does not fall back to the other runtime.  Switching
is a one-click change in **Settings → AI Config**.

## 2. Where the AI lives

AI is a lens on whatever you're looking at, not a destination —
there is no standalone chat screen.

| Surface | Where | What it does |
|---|---|---|
| **Floating bubble** | bottom-right, any screen | The global assistant. Carries live market/news/portfolio tools; a destructive tool (e.g. `add_holding`) always stops on a confirmation dialog first. Voice in/out. |
| **FinGPT tab** | Equity Research → FinGPT | Everything AI about ONE stock: one *Run AI Analysis* click drives the **quant engine** (fundamentals + price → recommendation, direction, target, confidence) and the **FinGPT news engine** (weekly news windows → direction + band), labels each headline's sentiment, and records both forecasts to an immutable track record scored against real closes — per-engine hit rate and miss, so history says which engine to trust. The chat beside it knows the data block, the day's headlines and both engines' reads; its thread persists per symbol. |
| **Portfolio chat** | Portfolio → Insights → CHAT | Questions over your real holdings via the portfolio tools; thread persists per portfolio. |
| **News → Analyze** | News screen | Local one-shot article analysis (`news` role). |
| **AI tutor** | Knowledge screen | Explanations over the built-in knowledge base (`knowledge` role). |

### Bind a model per role

**Settings → AI Config → Roles** maps each surface to its own
model: chat on the bubble (`ai_chat`), everything per-stock
(`equity_research`), the portfolio chat (`portfolio`), news briefs
(`news`), the tutor (`knowledge`), quant lab commentary
(`ai_quant_lab`), inline completion (`completion`), and agent/team
defaults.  Unbound roles follow the active provider, so binding is
always an override, never a prerequisite — e.g. keep news on a fast
local model while `equity_research` runs on something stronger.

## 3. Schedule recurring runs

Got a brief that should fire every day at 6:30am, or a catalyst
sweep that should run every 30 minutes during market hours?
Schedule it.

**Settings → Scheduler → Add**

| Field | Example |
|---|---|
| Agent ID | `market_researcher` |
| Skill | `morning-note` |
| Cron | `@daily 06:30` *or* `@every 30m` *or* `@every 4h` |
| Args | `{}` (JSON, optional) |

Cron grammar:

| Pattern | Fires |
|---|---|
| `@daily HH:MM` | Once a day at HH:MM (local time).  If the app was off at that minute, it fires when you reopen — same day. |
| `@every Nm` | Every N minutes (1–1440) |
| `@every Nh` | Every N hours (1–168) |

The scheduler runs whenever the app is open.  **Run now** forces
an immediate tick from the same screen.

## 4. Pick an agent

Named agents carry the task recipes (morning note, comps, DCF,
earnings walk, IC memo, …) as skills.  Dispatch one from **Agent
Studio** (its chat panel), from the **Workbench**, or on a timer
from §3.

Ten agents ship with finterm:

| Agent | What it does |
|---|---|
| `pitch_agent` | Long/short pitches grounded in comps + DCF + catalysts |
| `meeting_prep` | Client / IC / management briefing packs |
| `market_researcher` | Sector / theme overviews + morning notes |
| `earnings_reviewer` | Pre- and post-print analysis |
| `model_builder` | 3-statement / DCF / LBO models |
| `valuation_reviewer` | Critique someone else's model or comp set |
| `gl_reconciler` | GL-vs-custody break detection |
| `month_end_closer` | NAV + sign-off package |
| `statement_auditor` | 10-K / 10-Q internal-consistency audit |
| `kyc_screener` | Counterparty / name-match screening |

Agents are SQLite rows under `agent_configs` — edit the
`config_json` field directly to tweak system prompt, skills, or
tool allowlist.

## 5. Safety + observability

Open **Settings → AI System** (or **Workbench → System**).

### Today's spend

Top of the panel: total USD spent today across every agent, plus
a per-agent breakdown.  Sourced from `agent_traces.cost_usd`;
populated when the runtime reports cost (Anthropic does; local
runtimes vary).

### Per-agent daily cap

Edit an agent's `config_json` to add a budget:

```json
{
  "system_prompt": "…",
  "skills": [...],
  "allow_tools": [...],
  "budget": {
    "max_usd_per_day": 5.0
  }
}
```

Missing or zero `max_usd_per_day` = no cap.  When the cap is hit,
the next dispatch is refused *before* any LLM tokens are
consumed — the refusal reason names the cap.

### Recent dispatches table

Last 50 agent runs with status / latency / cost / source.  Click
**Refresh** to reload.

### Kill-switch

Some tools shouldn't run right now — say a paper-trade tool
that's broken on testnet, or a fetch tool that's hammering a
flaky endpoint.

**Disable tool** → enter the wire-form name (e.g. `int__get_news`
or `mcp-fetch__fetch`) → optional reason.  Disabled tools refuse
to dispatch system-wide, regardless of which agent or which
profile is calling.  Re-enable from the same panel.

The kill-switch wins over per-agent allowlists.  A tool a user
disabled stays disabled even for agents that have it in
`allow_tools`.

## 6. External MCP servers

Install community MCP servers to add tools beyond finterm's
built-in 32 families.

**Settings → MCP Servers** ships a 9-entry marketplace seed
(all disabled by default):

| Server | What it adds |
|---|---|
| `mcp-server-fetch` | Generic URL fetch |
| `mcp-server-filesystem` | Sandboxed file ops |
| `mcp-server-sqlite` | Local DB queries |
| `mcp-server-time` | Time / timezone helpers |
| `mcp-server-sequentialthinking` | Reasoning aid |
| `mcp-server-brave-search` | Web search (needs Brave key) |
| `mcp-server-playwright` | Browser automation |
| `yfinance-mcp` | Free quotes / fundamentals |
| `financial-datasets/mcp-server` | US fundamentals + news + crypto |

Enable a server → start it → its tools appear under
**Tools** in the same screen.

### Auth on external servers

| Scheme | Where the value lives |
|---|---|
| `bearer` / `api_key` | OS keychain under `mcp.auth.<server_id>` |
| `oauth` (client_credentials) | OS keychain under `mcp.oauth.<server_id>.*` |
| `oauth` (authorization_code) | not yet implemented — see [plans/ai-stack.md §10](../../plans/ai-stack.md#10-open-work) |

OAuth client_credentials supports Dynamic Client Registration
(RFC 7591) — if the server advertises a registration endpoint,
finterm registers automatically the first time it connects.

## 7. Voice

**Settings → Voice**:

- **Whisper** (default, free, local) — uses `faster-whisper`
  with the `medium` model out of the box; `large-v3` opt-in.  No
  outbound traffic.
- **Deepgram** (paid, opt-in) — needs a Deepgram API key.

What either needs comes with first-time setup. Whisper's model is downloaded at
the first use (`medium`: about 1.5 GB). On macOS the system asks once whether
finterm may use the microphone.

Tap the mic icon in the chat composer to dictate.

## 8. What works on which runtime

Both runtimes share the same slash surface, agents, skills, MCP
tools, and safety primitives.  Where they differ — Files API,
citations, computer use, sub-agents, SDK-native memory vs the
local MemoryTools — is laid out in the **[capability matrix
table](capabilities.md)** generated from the same source the C++
gating layer reads.

Source of truth:
[`app/resources/ai/capabilities.json`](../../app/resources/ai/capabilities.json).
When a runtime adds a capability, change the JSON, re-run
`app/scripts/gen_capabilities_doc.py`, commit both — UI
gating + docs update together.

## 9. Configure once vs configure-per-agent

Most settings are global (LLM Config, voice, MCP server
enablement, kill-switch).  A few are per-agent (system prompt,
skills, allow_tools, budget).  Per-agent settings live in
`agent_configs.config_json` — edit via SQLite browser or wait for
the **Workbench → Agents** editor port.

## 10. Multi-agent teams

A **team** is a named group of agents that run together on one
query: a **coordinator** plus N **members**.  Members each
contribute their lens (sector, quant, macro, earnings, …);
the coordinator synthesises a unified answer.

### Create a team

**Workbench → Teams → New team**.  A modal opens with:

- **ID** — kebab-case slug used by the dispatch handle (immutable
  after create).
- **Name** — display label.  Unique across teams (the slash
  dispatch resolves teams by name).
- **Coordinator** — dropdown of every agent in `agent_configs`.
  Runs after the members and synthesises.
- **Mode** — agno's coordination mode, read by
  `TeamModule.from_config`:
  - `coordinate` — leader routes work to members, synthesises a
    single answer (default; closest fit for "members weigh in,
    coordinator merges").
  - `route` — leader picks the best member, returns its answer
    verbatim (no synthesis).
  - `collaborate` — members work the problem together; the leader
    merges contributions (looser coordination).
- **Members** — checked agents weigh in.  The coordinator can
  also appear as a member; agno treats `leader_index=0` as the
  leader of the group.

### Dispatch a team

From the chat composer:

```
/team morning-note-team summarise what changed overnight for my watchlist
```

The slash handler resolves the team by name, builds the agno
`team_config` (coordinator prepended to members, `mode="coordinate"`,
`leader_index=0`), and dispatches via `AgentService::run_team` →
Python `run_team` action.  Trace / budget / kill-switch / feedback
all apply — a team turn writes one `agent_traces` row like any other
dispatch.

### Edit / delete

Workbench → Teams → select a row → **Edit** or **Delete**.
Delete cascades to `team_members` rows; agent_configs themselves
are untouched.

## 11. Inline completion (off by default)

IDE-style ghost-text suggestions in the chat composer.  After ~450ms
idle, finterm sends the preceding text to the active LLM and
displays the continuation inline (grayed italic).  **Tab** accepts;
any other key dismisses.

### Enable

Off by default — the latency is API-bound until a fast local model
lands.  To turn it on:

1. **Settings → AI Config** — make sure a profile is configured.
2. From a SQLite browser (no UI surface yet), set:

   ```sql
   INSERT INTO settings (key, value, category)
   VALUES ('inline_completion.enabled', 'true', 'ai')
   ON CONFLICT(key) DO UPDATE SET value = excluded.value;
   ```

3. Restart finterm; the controller installs on the composer's
   QPlainTextEdit at construction.

### Behavior

- ~450 ms debounce so casual typing doesn't ping the model.
- 8-character minimum prefix so the model has something to ride
  on.
- 50-entry LRU cache keyed on the prefix → suggestion mapping —
  re-typing the same prefix after a dismiss returns the cached
  suggestion instantly.
- Suppressed while you have a text selection (drag / shift-arrow)
  — same UX as Cursor / Copilot.
- API-bound latency: an Anthropic round-trip lands a suggestion
  in ~1-3 s.  This will feel native once Engine M1 ships a fast
  local model.

## 12. Audit pillar: tool-call timeline

When a slash dispatch finishes, the trace dialog (**Settings → AI
System → double-click a row**) shows a **Tool calls** table
between the Config and Feedback rows.  Each row: index, tool name,
duration, result preview (red foreground for errors).  Source:
v036 `agent_traces.tool_calls_json`, populated from agno's
`RunOutput.tools` in the Python runtime.

Combined with the existing trace columns (latency, tokens, cost,
status) and the per-turn feedback verdict (right / wrong /
unsure), you get a complete per-dispatch audit record: what was
asked, what the agent called, what came back, what the user
thought of it.

Anthropic SDK runs don't surface tool calls yet (no clean way to
introspect that loop today); those traces render without the
Tool calls table.

## 13. Artefact lineage

The Workbench Artefacts panel (**Settings → Artefacts**) shows
typed slash output — comps tables, models, memos, reports.  Each
row has a **Lineage…** button that opens a modal listing every
artefact in the re-run chain, newest first.  The currently-selected
row is highlighted; predecessors (typically `status='superseded'`)
trail beneath.

Lineage is resolved in two layers:

1. **Explicit chain** (preferred, v039+).  Re-run dispatches set
   `supersedes_id` on the freshly-emitted artefact via the
   dispatch-finish callback — no model cooperation needed.  The
   lineage walker follows pointers backward and forward across the
   chain, handling branched re-runs (multiple successors of the
   same predecessor) correctly.
2. **Identity-based fallback** (legacy rows).  Artefacts emitted
   before v039 don't carry `supersedes_id`; the walker groups
   them by `(source_agent_id, source_skill, source_args_json)` and
   orders by `created_at` DESC.  Standalone artefacts (no
   source_skill) return just themselves.

## 14. Vendor skill drift review

**Settings → Skill diffs.**  Pair to the nightly CI PR-comment flow
(commit `853c1e95`) — runs `vendor_skills_diff.py` from inside the
app against a local clone of
[`anthropics/financial-services`](https://github.com/anthropics/financial-services)
and surfaces the drift in an inbox-style table.

1. Configure the upstream path (persists to SettingsRepository).
2. **Run diff** — spawns the script asynchronously; the table
   populates with diverged + new-upstream rows.
3. **View diff** — side-by-side `QPlainTextEdit` of local vs
   upstream `SKILL.md`.
4. **Accept upstream** — keeps upstream's file as your own copy, under
   your profile's data (`user/skills/…`), gated behind a
   `QMessageBox` confirm.  App updates leave it alone and it wins over
   the shipped one; delete it to go back.  "Propose SKILL.md fix" keeps
   its result the same way.  The skill must be one this installation
   ships and the upstream path must lie under the configured root, so a
   tampered JSON report can't read or write elsewhere.

`new_upstream` rows surface for awareness; per-row actions are
disabled because the script doesn't carry a target path for skills
that don't exist locally yet.

## 15. Acceptance checks before relying on a new setup

Run through `app/tests/ui/acceptance_checklist.md` after
any LLM-Config / MCP-Servers / Voice change.  It's a 14-item
manual list (A1–A4 local-only, B1–B5 Anthropic, C1–C7 always-on,
S1–S4 safety spot-checks).  Sign-off template at the bottom.
