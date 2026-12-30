"""ALGO factor research (scripts/algo_trading/factor_research.py).

- A factor that sees the next return ranks perfectly (IC 1, groups step up); a random one does not.
- Its IC series equals factor_rating.validate.ic_series (an independent implementation) on one panel.
- The portfolio (top-k with dropout): size, replacements, no look-ahead, costs, its benchmark,
  and an account that keeps to its size when held stocks stop trading or miss bars.
- run() end to end over an offline price store: a price level is refused, a real factor measured.
- `choose`: the stocks are picked by the year before the start only, beside the whole list and SPY;
  late listings do not shorten that year, and a stock that cannot be loaded is said. The whole list
  is decided on the chosen stocks' days, and a chosen stock that is delisted later stays chosen.
"""
import json
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "scripts"
BT = SCRIPTS / "Analytics" / "backtesting"
for p in (SCRIPTS, BT, BT / "tests", SCRIPTS / "algo_trading"):
    sys.path.insert(0, str(p))

try:
    import numpy as np
    import pandas as pd
    import scipy  # noqa: F401
except ImportError as e:
    print(f"SKIP: {e}")
    sys.exit(77)

import factor_research as F  # noqa: E402

FAILS = []


def check(cond, msg):
    if not cond:
        FAILS.append(msg)


rng = np.random.default_rng(7)
idx = pd.bdate_range("2014-01-01", periods=2500)
close = pd.DataFrame(np.exp(np.cumsum(rng.normal(0.0003, 0.015, (2500, 40)), axis=0)), index=idx,
                     columns=[f"S{i}" for i in range(40)])
H = 21

# 1. sees the future -> perfect
look = close.shift(-H) / close - 1.0
a = F.analyse(close, look, H, 5)
check(abs(a["icMean"] - 1.0) < 1e-12, f"look-ahead IC {a['icMean']}")
q = [g["perPeriod"] for g in a["quantiles"]]
check(all(q[i] < q[i + 1] for i in range(4)), f"look-ahead groups not rising: {q}")
check(a["spread"][-1]["cumulative"] > 0, "look-ahead spread")

# 2. random -> nothing (and its turnover is high: a new random top group each time)
r = F.analyse(close, pd.DataFrame(rng.normal(size=close.shape), index=idx, columns=close.columns), H, 5)
check(abs(r["icT"]) < 3, f"random factor t {r['icT']}")
check(r["turnover"] > 0.6, f"random turnover {r['turnover']}")

# 3. the same IC as factor_rating's own implementation, date for date
from factor_rating import validate as V  # noqa: E402
score = close.pct_change(63)
mine = F.analyse(close, score, H, 5)
first = pd.Timestamp(mine["ic"][0]["date"])
start = close.index.get_loc(first)
theirs = V.ic_series(score.iloc[start:], (close.shift(-H) / close - 1.0).iloc[start:], step=H, min_names=10)
mine_s = pd.Series({pd.Timestamp(x["date"]): x["ic"] for x in mine["ic"]})
common = mine_s.index.intersection(theirs.index)
check(len(common) >= len(mine_s) - 1 and len(common) > 50, f"dates differ: {len(common)} of {len(mine_s)}")
check(np.allclose(mine_s[common].values, theirs[common].values, atol=1e-12), "IC differs from factor_rating")

# 4. the portfolio: top-k with dropout
TOPK, DROP = 10, 2


def books(w):
    """{bar: held columns} of the order rows."""
    return {i: set(np.flatnonzero(w[i] > 0)) for i in np.flatnonzero(np.isfinite(w).any(axis=1))}


w, w_first = F.topk_targets(score, close, TOPK, DROP, H)
held = books(w)
check(w_first == 63 and list(held) == list(range(63, 2499, H)), f"order bars start at {w_first}")
check(all(len(b) == TOPK and np.allclose(w[i][list(b)], 0.1) for i, b in held.items()), "not 10 names of 0.1")
seq = list(held.values())
new = [len(b - a) for a, b in zip(seq, seq[1:])]
check(0 < max(new) <= DROP, f"up to {max(new)} new names at a rebalance")
check(all(set(np.flatnonzero(w[j] == 0)) == held[i] - held[j] for i, j in zip(held, list(held)[1:])),
      "a name that left is not sold")
full, _ = F.topk_targets(score, close, TOPK, TOPK, H)
check(all(b == set(np.argsort(-score.iloc[i].to_numpy())[:TOPK]) for i, b in books(full).items()),
      "n_drop = topk is not the 10 best")
early, _ = F.topk_targets(score.iloc[:1500], close.iloc[:1500], TOPK, DROP, H)
check(np.array_equal(early[:1499], w[:1499], equal_nan=True), "later prices changed an earlier decision")
gone = score.copy()
lost = min(held[63])
gone.iloc[63 + H:, lost] = np.nan
check(lost not in books(F.topk_targets(gone, close, TOPK, DROP, H)[0])[63 + H], "a name without a score is kept")
try:
    F.topk_targets(score.iloc[:, :19], close.iloc[:, :19], TOPK, DROP, H)
    check(False, "19 names accepted for a top 10")
except F.FactorError:
    pass


def bars(closes, jump=1.0):
    """Frames whose open is the previous close (times `jump` on the bar after the first)."""
    out = {}
    for s in closes:
        o = closes[s].shift(1).fillna(closes[s])
        out[s] = pd.DataFrame({"Open": o, "High": np.maximum(o, closes[s]), "Low": np.minimum(o, closes[s]),
                               "Close": closes[s], "Volume": 1e6})
        out[s].iloc[1:, :4] *= jump
    return out


p = F.invest(bars(close), look, H)
check(p["endValue"] > p["benchmarkEndValue"], f"look-ahead {p['endValue']} under {p['benchmarkEndValue']}")
check(p["curve"][0]["value"] == 10000 and p["curve"][0]["benchmark"] == 10000, f"curve starts {p['curve'][0]}")
check(all(x["value"] is not None and x["benchmark"] is not None for x in p["curve"]), "a hole in the curve")
check(len(p["holdings"]) == TOPK and p["curve"][-1]["value"] == p["endValue"], f"end: {p['holdings']}")
noise = pd.DataFrame(rng.normal(size=close.shape), index=idx, columns=close.columns)
paid, free = F.invest(bars(close), noise, H), F.invest(bars(close), noise, H, cost_preset="none")
check(paid["costPreset"] == "us_equity_retail" and paid["costs"] > 0 and free["costs"] == 0, "costs not charged")
check(free["endValue"] >= paid["endValue"], f"free {free['endValue']} under paid {paid['endValue']}")
# Decided on a close, filled at the next open: a jump between the two is not earned.
jumped = F.invest(bars(close, jump=2.0), noise, H, cost_preset="none")
check(abs(jumped["curve"][1]["value"] / free["curve"][1]["value"] - 1) < 1e-9, "the first order missed the next open")

# Held stocks that stop trading, and missing bars: the account itself, not only its targets, keeps to the rule.
from base.simulator import Simulator  # noqa: E402

sim_run, sims = Simulator.run, []


def recording(self, **kw):
    sims.append(sim_run(self, **kw))
    return sims[-1]


def account(frames, what):
    """invest() on noise scores; checks every bar's account. Returns (reply, portfolio run, benchmark run)."""
    sims.clear()
    traded = pd.DataFrame({s: f["Close"] for s, f in frames.items()}).reindex(idx).notna()
    reply = F.invest(frames, noise.where(traded), H)
    pos = sims[0].positions > 0
    check(pos.sum(axis=1).max() == TOPK, f"{what}: {pos.sum(axis=1).max()} stocks held at one point")
    fresh = [int((pos[i + 1] & ~pos[i]).sum()) for i in range(H, len(idx) - 1, H)]
    check(max(fresh) <= DROP, f"{what}: {max(fresh)} new stocks at a rebalance")
    check(len(reply["holdings"]) == pos[-1].sum(), f"{what}: the holdings are not the account's")
    return reply, sims[0], sims[1]


Simulator.run = recording
STOP = 500
_, whole, _ = account(bars(close), "all trade")
dead = np.flatnonzero(whole.positions[STOP - 1] > 0)[:3]
names = {close.columns[j] for j in dead}
ended, res, bench = account({s: f.iloc[:STOP] if s in names else f for s, f in bars(close).items()}, "three stop")
check((res.positions[STOP - 1, dead] > 0).all(), "the stopped stocks were not held")
check(not (res.positions[STOP + 5 * H:, dead] > 0).any(), "a stopped stock is never sold")
check(not (bench.positions[STOP + 5 * H:, dead] > 0).any(), "the benchmark keeps a stopped stock")
check(not names & {h["symbol"] for h in ended["holdings"]}, "a stopped stock is held at the end")
fa = res.fill_arrays
late = (fa["bar"] >= STOP) & np.isin(fa["asset"], dead)
check(late.sum() == 3 and (fa["qty"][late] < 0).all(), "a stopped stock had a fill other than its one sale")
check(np.allclose(fa["ref_price"][late], close.to_numpy()[STOP - 1, fa["asset"][late]]), "not sold at its last price")
holes = {s: f.drop(f.index[rng.choice(np.arange(1, len(f)), 20, replace=False)]) for s, f in bars(close).items()}
account(holes, "missing bars")
Simulator.run = sim_run

traded = np.column_stack([idx.isin(holes[s].index) for s in close])
traded[STOP:, dead] = False
seen, sc = close.where(traded), noise.where(traded)
late_w, _ = F.topk_targets(sc, seen, TOPK, DROP, H, F._sellable(traded))
for m in (STOP + 5, STOP + 27, 1500):
    early, _ = F.topk_targets(sc[:m], seen[:m], TOPK, DROP, H, F._sellable(traded[:m]))
    check(np.array_equal(early[:m - 1], late_w[:m - 1], equal_nan=True), f"holes: a cut at {m} changed a decision")

# 5. run() over an offline store
from base.price_store import PriceDataError, PriceStore  # noqa: E402
from helpers import FakeYahoo, yahoo_layout  # noqa: E402
from datetime import date  # noqa: E402

with tempfile.TemporaryDirectory() as d:
    today = date(2026, 6, 30)
    days = pd.bdate_range(end=pd.Timestamp(today), periods=1600)
    frames = {}
    for i in range(14):
        c = np.exp(np.cumsum(rng.normal(0.0003, 0.015, len(days)))) * 50
        frames[f"T{i}"] = yahoo_layout(pd.DataFrame({"Open": c, "High": c * 1.01, "Low": c * 0.99, "Close": c,
                                                     "Volume": 1e6}, index=days))
    fake = FakeYahoo(frames, today=str(today))
    store = PriceStore(root=Path(d), fetcher=fake, offline=False, clock=fake.clock)
    base = {"symbols": list(frames), "years": 4, "horizon": 21, "quantiles": 5, "direction": "high"}
    try:
        F.run(dict(base, factor={"indicator": "SMA", "params": {"period": 20}, "field": "value"}), store, today)
        check(False, "a price level was accepted as a factor")
    except F.FactorError as e:
        check("price level" in str(e), f"price-level message: {e}")
    out = F.run(dict(base, factor={"indicator": "ROC", "params": {"period": 63}, "field": "value"}), store, today)
    check(out["success"] and out["names"] == 14 and out["periods"] > 30, f"run: {out.get('names')} {out.get('periods')}")
    check(any("survivorship" in n or "today's list" in n for n in out["notes"]), "no survivorship note")
    check(str(out["from"]) >= str(date(today.year - 4, today.month, today.day)), f"starts {out['from']}")
    pf = out["portfolio"]
    check(pf and (pf["capital"], pf["topk"], pf["nDrop"], pf["every"]) == (10000, 3, 1, 21), f"portfolio: {pf}")
    check(pf and len(pf["curve"]) > 900 and pf["curve"][0]["date"] >= "2022-06-30", "portfolio curve")
    check(any("next open" in n for n in out["portfolioNotes"]), "no portfolio note")
    # The LAB view shows notes under numbers that are not the portfolio's.
    check(not any("portfolio" in n.lower() for n in out["notes"]), "notes speak of the portfolio")
    json.dumps(out, allow_nan=False)  # plain numbers only, or this raises

# 6. `choose`: the stocks picked by what was known at the start, beside the whole list and SPY
first_day = pd.Timestamp("2022-06-30")
ROC = {"indicator": "ROC", "params": {"period": 63}, "field": "value"}


def twenty(moved=False):
    """T0..T19 (the higher the number, the more is traded) and SPY. T19 is listed 100 days before the first
    day; T0 trades the most from the first day on. moved: other prices and volumes from the first day on,
    and a later dividend of the odd-numbered stocks."""
    noise_rng, later_rng = np.random.default_rng(11), np.random.default_rng(12)
    after = days >= first_day
    out = {}
    for i in range(20):
        c = 50 * (1 + noise_rng.normal(0, 0.001, len(days)))
        v = np.full(len(days), 1e6 * (1 + i))
        if i == 0:
            v[after] = 1e12
        if moved:
            factor = later_rng.uniform(0.2, 5.0)
            c, v = np.where(after, c * factor, c), np.where(after, v * factor, v)
        f = yahoo_layout(pd.DataFrame({"Open": c, "High": c * 1.01, "Low": c * 0.99, "Close": c, "Volume": v},
                                      index=days))
        if moved and i % 2:
            f.loc[~after, "Adj Close"] /= 2
        out[f"T{i}"] = f[days >= first_day - pd.Timedelta(days=100)] if i == 19 else f
    c = np.linspace(300, 600, len(days))
    out["SPY"] = yahoo_layout(pd.DataFrame({"Open": c, "High": c, "Low": c, "Close": c, "Volume": 1e8}, index=days))
    return out


class Failing(FakeYahoo):
    """The first download of each symbol in `broken` ({symbol: error code}) fails."""
    broken = {}

    def __call__(self, symbol, *args):
        if symbol in self.broken:
            raise PriceDataError(symbol, self.broken.pop(symbol), f"No answer for {symbol}.")
        return super().__call__(symbol, *args)


def choosing(frames, meta=None, broken=None, cached=None, spy_cached=None, **request):
    """cached: a date on which all was downloaded once; the store is offline since. spy_cached: such a date
    of SPY alone."""
    with tempfile.TemporaryDirectory() as d:
        for day, symbols in ((cached, [f"T{i}" for i in range(20)]), (spy_cached, ["SPY"])):
            if day:
                old = FakeYahoo(frames, today=day)
                PriceStore(root=Path(d), fetcher=old, offline=False, clock=old.clock).get(
                    symbols, "2020-06-01", day, progress=False)
        fake = Failing(frames, today=str(today), meta=meta)
        fake.broken = dict(broken or {})
        store = PriceStore(root=Path(d), fetcher=fake, offline=bool(cached), clock=fake.clock)
        out = F.run({"symbols": [f"T{i}" for i in range(20)], "years": 4, "horizon": 21, "quantiles": 5,
                     "direction": "high", "factor": ROC, **request}, store, today)
        check(len(fake.calls) == len({c[0] for c in fake.calls}), "a symbol was downloaded twice")
    json.dumps(out, allow_nan=False)
    return out


def refused(text, *args, **request):
    try:
        choosing(*args, **request)
        check(False, f"not refused: {text}")
    except F.FactorError as e:
        check(text in str(e), f"refused with: {e}")


def span(curve):
    return curve[0]["date"], curve[-1]["date"]


panel = twenty()
out = choosing(panel, choose=10)
best = [f"T{i}" for i in range(18, 8, -1)]
check(out["choice"] == {"asked": 10, "eligible": 19, "listed": 20, "symbols": best}, f"choice: {out['choice']}")
mine, every = out["portfolio"], out["wholeList"]
check(out["names"] == 10 and every and every["names"] == 20, f"names: {out['names']}, whole list {every}")
check(max(r["names"] for r in out["ic"]) == 10, "the ranking is not of the chosen stocks")
check(every["icT"] is not None and every["icT"] != out["icT"], "the whole list has no t-statistic of its own")
check(mine["topk"] == every["portfolio"]["topk"] == 2, "the portfolios hold different numbers of stocks")
check(mine["capital"] == every["portfolio"]["capital"] == 10000 == out["spy"]["curve"][0]["value"], "not $10,000 each")
check(span(mine["curve"]) == span(every["portfolio"]["curve"]) == span(out["spy"]["curve"])
      == ("2022-06-30", "2026-06-30"), "the three curves have other dates")
check(out["spy"]["endValue"] > 10000 and out["spy"]["endValue"] == out["spy"]["curve"][-1]["value"], "SPY held")
check(F.SURVIVORSHIP in out["notes"], "no survivorship note with `choose`")

# Nothing after the start, later dividends included, changes the choice.
check(choosing(twenty(moved=True), choose=10)["choice"]["symbols"] == best, "later prices changed the choice")
raw_close = pd.DataFrame({s: f["Close"] for s, f in panel.items() if s != "SPY"}).tz_localize(None)
raw_volume = pd.DataFrame({s: f["Volume"] for s, f in panel.items() if s != "SPY"}).tz_localize(None)
check(F.choose_known(raw_close, raw_volume, first_day, 10) == (best, 19), "choose_known looks past the start")
gap = raw_close.copy()
gap.iloc[days.get_loc(first_day) - 50, 18] = np.nan
check(F.choose_known(gap, raw_volume, first_day, 10) == ([f"T{i}" for i in range(17, 7, -1)], 18),
      "a stock that missed one session was chosen")
check(F.choose_known(raw_close[days >= first_day], raw_volume[days >= first_day], first_day, 10) == ([], 0),
      "chosen without a year of prices")


# Stocks listed late in the year, or gone before its end, do not vote away the days they missed.
def listed_late(names, days_before):
    since = first_day - pd.Timedelta(days=days_before)
    return {s: f[f.index.tz_localize(None) >= since] if s in names else f for s, f in panel.items()}


refused("Only 8 stocks of the list", listed_late({f"T{i}" for i in range(8, 20)}, 30), choose=10)
refused("Only 0 stocks of the list", listed_late({f"T{i}" for i in range(20)}, 30), choose=10)
year = raw_close[(days >= first_day - pd.DateOffset(years=1)) & (days < first_day)]
for what, rows in (("listed one session late", slice(0, 1)), ("gone one session early", slice(-1, None))):
    part = year.copy()
    part.iloc[rows, 8:19] = np.nan
    got = F.choose_known(part, raw_volume.loc[year.index], first_day, 10)
    check(got == ([f"T{i}" for i in range(7, -1, -1)], 8), f"most stocks {what}: {got}")
holiday = year.copy()
holiday.iloc[100, 1:] = np.nan
check(F.choose_known(holiday, raw_volume.loc[year.index], first_day, 10) == (best, 19),
      "one stray bar made a holiday a session")
# The same on the first and last days of the year: most names closed, or one stray bar.
for at in (0, 1, -2, -1):
    for trading in (5, 1):
        closed = year.copy()
        closed.iloc[at, trading:] = np.nan
        got = F.choose_known(closed, raw_volume.loc[year.index], first_day, 10)
        check(got == (best, 19), f"only {trading} stocks trade on day {at} of the year: {got}")
# Most of the list gone for good before the last days is no closure.
part = year.copy()
part.iloc[-30:, 4:19] = np.nan
got = F.choose_known(part, raw_volume.loc[year.index], first_day, 10)
check(got == (["T3", "T2", "T1", "T0"], 4), f"stocks gone 30 sessions early: {got}")

# A stock that could not be loaded is not one that did not trade.
refused("1 of 20 could not be loaded (T18). No answer for T18.", panel, broken={"T18": "RATE_LIMITED"}, choose=10)
refused("20 of 20 could not be loaded", panel, broken={f"T{i}": "RATE_LIMITED" for i in range(20)}, choose=10)
refused("cache is offline", panel, cached="2022-05-31", choose=10)
out = choosing({s: f for s, f in panel.items() if s != "T3"}, choose=10)
check(out["choice"]["symbols"] == best and [x["symbol"] for x in out["skipped"]] == ["T3"], "an unknown symbol")

# A chosen stock that stops trading right after the start stays, however few bars it has.
short = dict(panel)
t12 = panel["T12"].index.tz_localize(None)
short["T12"] = panel["T12"][(t12 >= first_day - pd.DateOffset(years=1)) & (t12 <= first_day + pd.Timedelta(days=5))]
out = choosing(short, choose=12, factor=dict(ROC, params={"period": 252}))
check("T12" in out["choice"]["symbols"] and out["names"] == 12 and not out["skipped"], f"T12: {out['skipped']}")

# SPY that cannot be loaded is said, and the rest stays.
out = choosing({s: f for s, f in panel.items() if s != "SPY"}, choose=10)
check(out["spy"] is None and out["wholeList"] and any(n.startswith("SPY is not shown: ") for n in out["portfolioNotes"]),
      f"without SPY: {out['portfolioNotes']}")


# Nor is an old SPY price told as today's: one of a few days ago is said, an older one is not shown.
def spy_note(out, text):
    check(any(text in n for n in out["portfolioNotes"]), f"no note '{text}': {out['portfolioNotes']}")


out = choosing(panel, choose=10)
check(not any("SPY" in n for n in out["portfolioNotes"]), f"a note on a whole SPY: {out['portfolioNotes']}")
spy_days = panel["SPY"].index.tz_localize(None)
for last, shown in (("2026-06-25", True), ("2025-01-01", False)):
    ended = dict(panel, SPY=panel["SPY"][spy_days <= last])
    refusal = {"SPY": "RATE_LIMITED"}
    for what, out in (("ended", choosing(ended, choose=10)),
                      ("stale", choosing(panel, spy_cached=last, broken=refusal, choose=10))):
        check(bool(out["spy"]) == shown and out["wholeList"], f"SPY {what} {last}: {out['spy'] and 'shown'}")
        spy_note(out, f"2022-06-30 to {last}")
        if what == "stale":
            spy_note(out, "old copy that could not be updated: No answer for SPY.")
        if shown:
            check(span(out["spy"]["curve"]) == span(out["portfolio"]["curve"]), f"SPY {what}: other dates")
out = choosing(dict(panel, SPY=panel["SPY"][spy_days >= "2022-07-05"]), choose=10)
check(out["spy"] and out["spy"]["endValue"] > 10000, "SPY that starts days late is not bought")
spy_note(out, "2022-07-05 to 2026-06-30")
out = choosing(dict(panel, SPY=panel["SPY"][spy_days >= "2023-01-02"]), choose=10)
check(out["spy"] is None, "SPY that starts months late is shown")
spy_note(out, "2023-01-02 to 2026-06-30")


# The whole list is decided on the chosen stocks' days: a bar that only another stock has moves nothing.
def ordering(self, weights=None, **kw):
    """Records the dates of the orders of each run that gets weights."""
    if weights is not None:
        sims.append(list(self.panel.dates[np.isfinite(weights).any(axis=1)]))
    return sim_run(self, weights=weights, **kw)


def extra_bar(symbol, day):
    """The panel with the last bar of `symbol` before `day`, a Saturday, copied to it."""
    f, at = panel[symbol], pd.Timestamp(day, tz=panel[symbol].index.tz)
    changed = dict(panel)
    changed[symbol] = pd.concat([f, f[f.index < at].iloc[[-1]].set_axis([at])]).sort_index()
    return changed


def ordered(frames):
    """The reply, and the order dates of the chosen portfolio, its benchmark, the whole list and its benchmark."""
    sims.clear()
    Simulator.run = ordering
    out = choosing(frames, choose=10)
    Simulator.run = sim_run
    return out, list(sims)


plain, orders = ordered(panel)
check(len(orders[0]) > 40 and orders[2] == orders[0], "the whole list is decided on other days")
# The first date is before the first day, in the window of its factor.
for day in ("2022-05-21", "2023-09-09", "2024-03-02", "2025-01-04"):
    for symbol in ("T0", "T1", "T4", "T6", "T19"):
        what = f"an extra bar of {symbol} on {day}"
        out, moved = ordered(extra_bar(symbol, day))
        check(symbol not in out["choice"]["symbols"], f"{symbol} is chosen: its extra bar shows nothing")
        check(moved == orders, f"{what} moved the rebalances")
        check(out["portfolio"] == plain["portfolio"], f"{what} changed the chosen portfolio")
        check(out["wholeList"] == plain["wholeList"], f"{what} changed the whole list")


# A chosen stock that Yahoo drops later stays chosen, now and on the next run, and ends at its last stored price.
class Dropped(FakeYahoo):
    """Yahoo no longer has T12."""
    code = ""

    def __call__(self, symbol, *args):
        if symbol == "T12":
            raise PriceDataError(symbol, self.code, "No answer for T12.")
        return super().__call__(symbol, *args)


class Emptied(PriceStore):
    """T12's bars are gone from the disk after the choice."""

    def get(self, symbols, start, end, adjust="split+dividend", **kw):
        if adjust != "none":
            self.path("T12", "1d").unlink(missing_ok=True)
        return super().get(symbols, start, end, adjust=adjust, **kw)


STOPPED = "2024-05-31"
rising = dict(panel, T12=panel["T12"].copy())
columns = ["Open", "High", "Low", "Close", "Adj Close"]
rising["T12"][columns] = rising["T12"][columns].mul(1.001 ** np.arange(len(days)), axis=0)
last_price = float(rising["T12"]["Close"][t12 <= STOPPED].iloc[-1])
request = {"symbols": [f"T{i}" for i in range(20)], "years": 4, "horizon": 21, "quantiles": 5,
           "direction": "high", "factor": ROC, "choose": 12}
for code in ("NO_DATA_IN_RANGE", "UNKNOWN_SYMBOL"):
    with tempfile.TemporaryDirectory() as d:
        old = FakeYahoo(rising, today=STOPPED)
        PriceStore(root=Path(d), fetcher=old, offline=False, clock=old.clock).get(
            request["symbols"], "2020-06-01", STOPPED, progress=False)
        fake = Dropped(rising, today=str(today))
        fake.code = code
        runs = []
        for turn in ("first", "second"):
            what = f"{code}, {turn} run"
            sims.clear()
            Simulator.run = recording
            out = F.run(request, PriceStore(root=Path(d), fetcher=fake, offline=False, clock=fake.clock), today)
            Simulator.run = sim_run
            runs.append(out)
            check("T12" in out["choice"]["symbols"] and out["names"] == 12 and out["portfolio"]["topk"] == 3,
                  f"{what}: {out['names']} names, {out['choice']['symbols']}")
            check("T12" not in [x["symbol"] for x in out["skipped"]], f"{what}: T12 is skipped")
            check(any("T12" in n and STOPPED in n and "counts at that price" in n for n in out["portfolioNotes"]),
                  f"{what}: no note on T12: {out['portfolioNotes']}")
            check("T12" not in [h["symbol"] for h in out["portfolio"]["holdings"]], f"{what}: T12 is held at the end")
            book, fa = sims[0].panel, sims[0].fill_arrays
            if "T12" not in book.symbols:
                continue                # said above
            at = book.symbols.index("T12")
            own = np.flatnonzero(fa["asset"] == at)
            check(len(own) and fa["qty"][own[-1]] < 0 and np.isclose(fa["ref_price"][own[-1]], last_price)
                  and book.dates[fa["bar"][own[-1]]] > pd.Timestamp(STOPPED), f"{what}: T12 is not sold at its last price")
            check(np.allclose(book.close[book.dates > pd.Timestamp(STOPPED), at], last_price),
                  f"{what}: T12 is valued at another price than its last")
        check(runs[0]["choice"] == runs[1]["choice"] and runs[0]["portfolio"] == runs[1]["portfolio"],
              f"{code}: a second run gives another result")
        # With no stored bars to go on with, the run stops.
        try:
            F.run(request, Emptied(root=Path(d), fetcher=fake, offline=False, clock=fake.clock), today)
            check(False, f"{code}: a chosen stock without bars is left out")
        except F.FactorError as e:
            check(str(e) == "1 of the chosen stocks could not be loaded (T12). No answer for T12. Try again.",
                  f"{code}: refused with: {e}")

refused("Choose 10 to 500 stocks.", panel, choose=9)
refused("Choose 10 to 500 stocks.", panel, choose=501)
refused("mixes currencies", panel, {"T3": {"currency": "EUR"}}, choose=10)
refused("Only 9 stocks of the list", panel, choose=10, symbols=[f"T{i}" for i in range(10, 20)])
out = choosing(panel)
check(not {"choice", "wholeList", "spy"} & set(out) and out["names"] == 20, "`choose` keys without `choose`")
check(F.SURVIVORSHIP in out["notes"], "no survivorship note without `choose`")

if FAILS:
    print("FAIL:\n  " + "\n  ".join(FAILS))
    sys.exit(1)
print("ok: look-ahead, random, factor_rating IC, portfolio, run(), choose")
