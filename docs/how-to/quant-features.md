# Quant features — configure and use

How to take a trading idea from a first look to a backtest, and then follow
it with $10,000 of fake money. Nothing here places a real order.

## 1. Where things are

Two buttons in the top bar hold everything. Each opens with one click, and a
row under the top bar holds its pages, in the order of the work:

**STRATEGY**: BUILD › BACKTEST › SCAN › PAPER TRADE, then MY STRATEGIES, LEARN

| Page | What is there |
|---|---|
| **BUILD** | Write the rules of a strategy; NEXT STEP hands it to the pages after it |
| **BACKTEST** | One strategy on past prices, with every report |
| **SCAN** | Which symbols meet the rules on their latest bar |
| **PAPER TRADE** | Strategies followed from today with fake money |
| **MY STRATEGIES** | The strategies you saved |
| **LEARN** | Eight worked strategies and the labs |

**QUANT LAB**: DATA › FACTORS › MODELS › PORTFOLIO › SIGNALS, then STATISTICS, PRICING

| Page | What is there |
|---|---|
| **DATA** to **SIGNALS** | Factors and machine-learning models, a page per stage; a second row lists its modules |
| **STATISTICS** | Forecasts, risk and tests on any series |
| **PRICING** | Pricing of options, bonds, swaps and curves (QuantLib) |

## 2. From an idea to $10,000 of fake money

1. **See one work.** Open **STRATEGY › LEARN**. Pick one of the eight strategies, type a symbol and press **RUN DEMO**.
   Step through the replay: the rules on every bar, the orders, the fills and
   what they cost.
2. **Make it yours.** **CHANGE IT** opens the strategy in **BUILD**. Or start
   in BUILD with an example from **START FROM**. Set **BUY WHEN**,
   **SELL WHEN** and **STOPS**, give it a name, and **SAVE** it to
   **MY STRATEGIES**.
3. **Test it.** **BACKTEST** in BUILD or MY STRATEGIES, or **FULL BACKTEST** in
   LEARN, opens the BACKTEST page and runs it. **CAPITAL** there starts at
   100,000: set 10,000 to compare with the paper account. **OPTIMISE**,
   **WALK-FWD** and **MONTE CARLO** test it harder. **RUNS** keeps the last
   300 runs and every pinned one.
4. **Find where it applies.** **SCAN** in BUILD or MY STRATEGIES takes its
   BUY WHEN rules to the SCAN page: list the symbols and press **SCAN**.
5. **Give it $10,000.** **PAPER TRADE** in BUILD, MY STRATEGIES or LEARN starts a
   paper trade with $10,000 on the symbol typed there. Only daily (1d)
   strategies can be paper traded. LEARN uses the costs chosen there,
   BUILD and MY STRATEGIES those of a retail broker.
6. **Watch it.** The **PAPER TRADE** page lists each paper trade with its Account
   value, Return, Buy and hold, Trades, Holding and At the next open. Select a
   row to see its account and its replay.
7. **See a whole year now.** A new paper trade has little to show yet. Select it
   and press **REPLAY LAST YEAR**: it plays the same strategy over the past
   year with the same money and costs. That is a backtest, not paper results.

## 3. What a paper trade is

- A frozen copy of the strategy on one symbol, from the day it starts. Later
  changes to the saved strategy do not touch it.
- The rules are read at the close and their orders fill at the next open.
  Stops act during the day.
- It is recomputed from prices when the page is shown (after 10 minutes) or on
  **REFRESH**. It moves once per trading day, not live.
- **STOP** ends the selected paper trade and removes its record.
- No order goes to a broker.

**QUANT LAB › FACTORS › Indicator Ranking** also shows what 10,000 invested in the top-ranked stocks would have
become, after costs. That is a test on past prices too, not a paper trade.

## 4. Quant Lab

**QUANT LAB** has 24 modules:

- **DATA**: Data Processors, Feature Engineering
- **FACTORS**: Factor Discovery, Indicator Ranking, Factor Evaluation,
  Deep Agent
- **MODELS**: Model Library, Advanced Models, Rolling Retraining,
  Online Learning, Meta Learning, RL Trading
- **PORTFOLIO**: Strategy Builder, Portfolio Optimization, Backtesting,
  Quant Reporting
- **SIGNALS**: Live Signals, High Frequency Trading
- **STATISTICS**: CFA Quant, GS Quant, Statsmodels, Functime, Fortitudo,
  GluonTS

Your first model:

1. Open **MODELS › Model Library**. With no dataset yet, the build form is already open
   under the **DATASET** bar; otherwise **BUILD FROM YAHOO** opens it. Choose
   the stocks in **Universe** and the start date in **From**, then press
   **BUILD** to download daily prices. Later, **UPDATE TO TODAY** adds the new
   days.
2. **Model Library › Train Model**: choose lightgbm, xgboost, catboost, linear,
   lstm, gru or transformer, and train it.
3. **Model Library › Backtest**: test it over a period later than the one it
   was trained on. Read **MODEL MINUS EQUAL PARTS**: what the model added to
   simply holding the same stocks. A built-in stock list holds today's large
   companies, so the return itself is flattered by hindsight; the page says so.
4. **SIGNALS › Live Signals** shows the model's latest scores.

These models cannot be paper traded: PAPER TRADE follows rule strategies.

## 5. quant_critic

`quant_critic` is an agent that comes with finterm and comments on results. It
has three tools for that:

| Tool | What it does |
|---|---|
| `narrate_backtest_result` | Says what worked in a backtest and what is its worst weakness |
| `propose_param_sweep` | Suggests which parameters to vary, over what ranges, and why |
| `narrate_live_trade` | Comments on one trade: did it follow the signal, what to watch next |

They need the result or the trade itself in the request: they cannot look up a
run by number. Agents never get tools that change something or start a Quant
Lab run, and this one does not see the PAPER TRADE page. Paste the numbers.

No daily cost limit is set. To set one, see
[AI features → §5](ai-features.md#5-safety--observability).

## 6. Data

Daily prices come from Yahoo Finance; no key is needed. The `fd_` tools, which
read company fundamentals and filings, need a Financial Datasets key in
**Settings › API Keys**.

## 7. Strategy book

**KNOWLEDGE** holds a strategy book of 47 entries: the idea, the evidence and
where to try it. They are the Markdown files in
`app/resources/knowledge/quant-strategies/`, listed in its `_index.json`.

## 8. When something looks off

| What you see | What to do |
|---|---|
| A paper trade says it waits for its first close | The first close after its start is not in yet: look again after that close |
| Train Model finds no dataset | Under the DATASET bar choose **Universe** and **From**, then press **BUILD**. If that form is hidden, **BUILD FROM YAHOO** opens it |
| A tool is refused as disabled | Turn it on again in **Settings › AI Config › Activity** |
| An `fd_` tool fails | Check the key in **Settings › API Keys** |
