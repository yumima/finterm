# Quant area overhaul — plan (Backtest, Algo, Nodes, Quant Lab, QuantLib)

Status: audits of Backtest, Algo, Nodes+QuantLib, upstream Fincept and pro-tool research are in; AI Quant Lab audit still running and will be folded into Phase 4. One fix already made (uncommitted): a workflow branch skipped by a safety check no longer places the order.

## Phase 1 — One engine (fixes Backtest + Algo, Q1)
- Import upstream's audited Python backtest layer (base/: contract v2, bar-by-bar simulator, next-open fills, costs, metrics with null-not-0) and its fixed provider evaluators; route its price loading through our yfinance daemon gate.
- Point the Backtesting screen at contract v2 request/result keys (root cause of "always SPY / no symbols"); drop FastTrade (not installed, dropped upstream); make Zipline either the real package or labelled as our engine.
- Algo builder runs on the same engine: backtest the strategy in the builder (not by name), honour start/end, show Python errors, fix BB/KC/DC/Aroon/Ichimoku field names, OR logic, indicator params, indicator-vs-indicator rules, trailing stop, costs.
- Scanner reads bars through the daemon instead of a table nothing fills; MY STRATEGIES gets open/edit/delete.
- Results view shared by both: equity vs buy-and-hold, drawdown, trades marked on price, monthly heatmap, trade list with dates.
- ctests: contract validator on every provider, one strategy reconciled across engines and against an independent pandas recompute.

## Phase 2 — Validation tools professionals expect (Q2)
- Walk-forward (rolling/anchored, stitched OOS), parameter sweep heatmap, Monte Carlo of trades, Deflated Sharpe + trial count, random-entry baseline — from upstream robustness/monte_carlo.
- Factor research page (alphalens-style IC, quantile spreads, turnover) on free Yahoo data, with survivorship-bias disclosure.
- Strategy library: ~30 rule strategies (adapted from upstream AlgoStrategyLibrary) as starting points.

## Phase 3 — Nodes
- Executor: honour target ports, disabled node = pass-through, evaluate expressions in every param, retry, real error text, live-order confirmation dialog wired (today it hangs forever), Deploy = scheduled runs or say "runs once".
- Implement or remove the ~20 NOT-IMPL nodes (backtest node calls the Phase 1 engine; screener node calls Screener); fix the 9 broken templates; http/hmac/rss bugs; first workflow ctests; check the upstream quit crash.

## Phase 4 — Quant Lab + QuantLib
- QuantLib rebuilt locally: QuantLib wheel (pinned) + upstream fixedIncome CLI; keep pricing, bonds/swaps, curves, vol models, calendars, risk, portfolio; drop physics/game-theory/regulatory modules.
- Quant Lab audit (24 modules): only ~6 work; there is no qlib data at all, and the BTEST module has look-ahead bias ($1M → $577M, Sharpe 4.25; 3.4× with a 1-day lag).
- Quant Lab, first: remove or hide BTEST until fixed (look-ahead), the fake meta ensemble, and the empty qlib group; fix risk parity, HRP, Black-Litterman, the date-based train/test split, and GS/CFA/HFT key mismatches.
- Quant Lab, then: import qlib_datasets (Yahoo → qlib format, through the daemon) so Factor Discovery, Model Library, Signals and Rolling have current US data; give Statsmodels/GluonTS/Functime/Fortitudo ticker-driven panels instead of a raw command box.
- Quant Lab, finally: cut duplicates of Backtest/Portfolio/QuantLib; one ctest runs every panel's exact JSON against its script (would have caught ~15 key mismatches).

## Phase 5 — Learning track (Q3)
- Gallery: 6–8 canonical strategies, each with "how it works" in plain words and one-click demo backtest.
- Strategy Replay: step/play bar by bar — indicator values, each rule true/false, order, fill with cost, position, equity — trades linked to chart markers.
- Labs with automatic checks: add costs, find the look-ahead bug, beat a random baseline, walk-forward, build a factor; then "build your own" with a validation checklist before paper trading.

## Q4 — Not asked yet, worth doing
- Paper trading of a backtested strategy on the same strategy object; survivorship/point-in-time warnings on every result; saved + comparable runs; export report (HTML/PDF); correct Docs pages (they list Backtrader/QuantConnect we don't have).

## Q5 — Tabs (proposal)
- Merge BACKTEST + ALGO into one STRATEGY tab (Build · Backtest · Validate · Scan · Learn), one engine.
- QUANTLIB moves next to Derivatives (pricing is a different job), off the top bar; QUANT LAB stays (research/ML); NODES and CODE stay as authoring tools.
- Net: 6 quant tabs become 4 (STRATEGY, QUANT LAB, NODES, CODE).

## Order (final)
- Phase 0 (now): commit the workflow safety fix; fix the Quant Lab BTEST look-ahead (shift signal 1 day, costs on) so no screen shows impossible returns.
- Then Phase 1 → Phase 3 executor safety (live-order hang, ports, disabled nodes) → Phase 2 → rest of Phase 3 → Phase 4 → Phase 5 → tab merge (Q5) last, once the merged screen exists.
- Each task: reproduce → fix → build → ctest → commit; one uncapped /code-review over the whole diff per phase; no release until you say.
