# Quant area overhaul — plan (Backtest, Algo, Nodes, Quant Lab, QuantLib)

Status: audits of Backtest, Algo, Nodes+QuantLib, upstream Fincept and pro-tool research are in; AI Quant Lab audit still running and will be folded into Phase 4. One fix already made (uncommitted): a workflow branch skipped by a safety check no longer places the order.

## Phase 1 — One engine (fixes Backtest + Algo, Q1)
- Import upstream's audited Python backtest layer (base/: contract v2, bar-by-bar simulator, next-open fills, costs, metrics with null-not-0) and its fixed provider evaluators; route its price loading through our yfinance daemon gate.
- Point the Backtesting screen at contract v2 request/result keys (root cause of "always SPY / no symbols"); drop FastTrade (not installed, dropped upstream); make Zipline either the real package or labelled as our engine.
- DONE (screen port): upstream's Backtesting screen on our runner and theme (86e5b839d).
- DONE (Algo on the one engine): one rule evaluator, base/rules.py — 28 indicators matching `ta` or a textbook loop, NaN warm-up, no look-ahead (ctest algo_rules: reconciliation, truncation, mutation-checked, and the C++ table as a contract). Strategy `rules` runs on VectorBT, Backtesting.py and BT (same trades as sma_crossover when written as that cross); trailing stop in BACKTEST setup; builder BACKTEST hands the strategy to the BACKTEST tab (period, costs, engine set there) instead of a second backtester; OR logic, parameters, indicator-vs-indicator, within / rising / falling. Old algo backtester, condition evaluator and `ta`-based indicators deleted.
- DONE: scanner reads the backtest's own bar cache (base/price_store: gated, paced, cached per symbol) — not the daemon, so a scan and a backtest see the same bars; MY STRATEGIES open / backtest / delete; strategies validated before save; builder draft kept across restarts.
- Results view shared by both: equity vs buy-and-hold, drawdown, trades marked on price, monthly heatmap, trade list with dates.
- ctests: contract validator on every provider, one strategy reconciled across engines and against an independent pandas recompute.

## Phase 2 — Validation tools professionals expect (Q2)
- Walk-forward (rolling/anchored, stitched OOS), parameter sweep heatmap, Monte Carlo of trades, Deflated Sharpe + trial count, random-entry baseline — from upstream robustness/monte_carlo.
- DONE: OPTIMISE / WALK-FWD on an ALGO rule set — its numbers (periods, levels, lookbacks) are flat "rule.…" parameters the engines apply (rules.py knobs/resolve); C++ twin checked by ctest algo_rule_knobs (151 knobs, 32 strategies). Golden cross on SPY: PBO 79 %, deflated Sharpe 37 %, walk-forward OOS Sharpe −0.20 vs IS 0.61.
- DONE: ALGO › FACTORS — rank IC per non-overlapping period with t, group returns, top − bottom compounded, top-group turnover, survivorship note; factor = a scale-free indicator reading, universe ~100 large caps (PriceStore). ctest reconciles the IC with factor_rating's. 12-month momentum on large caps 2016–2026: t 0.37.
- DONE: strategy library — 32 examples (upstream's AlgoStrategyLibrary adapted: daily bars, no arbitrary stops, Donchian without the offset upstream needed, duplicate MACD dropped; plus Faber 10-month, 12-month TSMOM, Connors RSI(2)) as START FROM in the builder, the idea leading HOW IT TRADES; algo_rules checks each is valid, trades on SPY and differs from the others. Found on the way: every hourly/minute backtest failed (T-bill alignment), fixed.

## Phase 3 — Nodes
- DONE (executor safety): a live order asks in a dialog the service opens itself (default No; closing = No) — nothing ever showed the question, so a live order waited for ever; STOP or another branch failing denies a waiting order; a failed run reports "<node>: <reason>" (was "Execution stopped"). Ports were fixed in Phase 0 (skipped branch). Disabled stays "skip this node and everything after it" (pass-through would carry data past a disabled risk check into an order), now said in its tooltip. Retry left out: no UI sets it, and retrying an order node can place it twice.
- Executor, rest: evaluate expressions in every param, Deploy = scheduled runs or say "runs once".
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
- Knowledge base audit: its "in this terminal" lines claim features no screen has (LETF-decay strategy, order-book simulation, …); the ALGO ones are fixed, the rest need checking against the code.

## Q4 — Not asked yet, worth doing
- Paper trading of a backtested strategy on the same strategy object; survivorship/point-in-time warnings on every result; saved + comparable runs; export report (HTML/PDF); correct Docs pages (BACKTEST and ALGO done; the other quant pages still to check).

## Q5 — Tabs (proposal)
- Done as: STRATEGY = BUILD › BACKTEST › SCAN › PAPER TRADE | MY STRATEGIES, LEARN; QUANT LAB = DATA › FACTORS › MODELS › PORTFOLIO › SIGNALS | STATISTICS, PRICING. One click each, no menus.
- Merge BACKTEST + ALGO into one STRATEGY tab, one engine.
- QUANTLIB becomes QUANT LAB's PRICING page, off the top bar; QUANT LAB stays (research/ML); NODES and CODE stay as authoring tools.
- Net: 6 quant tabs become 4 (STRATEGY, QUANT LAB, NODES, CODE).

## Order (final)
- Phase 0 (now): commit the workflow safety fix; fix the Quant Lab BTEST look-ahead (shift signal 1 day, costs on) so no screen shows impossible returns.
- Then Phase 1 → Phase 3 executor safety (live-order hang, ports, disabled nodes) → Phase 2 → rest of Phase 3 → Phase 4 → Phase 5 → tab merge (Q5) last, once the merged screen exists.
- Each task: reproduce → fix → build → ctest → commit; one uncapped /code-review over the whole diff per phase; no release until you say.
