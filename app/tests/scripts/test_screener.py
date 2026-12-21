#!/usr/bin/env python3
"""The SCREENER tab's backend: universe parse, price signals and the screens.

No network. Synthetic price paths and fundamentals pin the rules that decide
what appears on each list — above all the vendor-null rule: a value the vendor
did not report is ABSENT, and an absent value must neither rank (a missing
EBIT is not an earnings yield of zero) nor fail a test it was never measured
on (a missing ROE is not a CAN SLIM rejection on ROE — it is no data).

Exit 77 (ctest SKIPPED) without pandas.
"""
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "scripts"))

try:
    import numpy as np
    import pandas as pd
except ImportError:
    print("pandas/numpy not available — skipping")
    sys.exit(77)

import screener_data as sd

failures = []


def check(cond, msg):
    if not cond:
        failures.append(msg)
        print("FAIL:", msg)


# ── parse_universe ───────────────────────────────────────────────────────────

cols = list(sd.TV_COLUMNS)


def tv_row(**kv):
    return {"d": [kv.get(c) for c in cols]}


rows = [
    tv_row(name="AAA", description="Alpha Corp", sector="Technology Services",
           market_cap_basic=5e9, return_on_equity_fq=25.0, dividends_yield_current=None,
           average_volume_30d_calc=1e6),
    # same company, two classes: the one with more DOLLAR volume wins
    tv_row(name="BRK.A", description="Berkshire Hathaway Inc. Class A", sector="Finance",
           market_cap_basic=1e12, average_volume_30d_calc=200, close=700000.0),
    tv_row(name="BRK.B", description="Berkshire Hathaway Inc. Class B", sector="Finance",
           market_cap_basic=1e12, average_volume_30d_calc=4e6, close=466.0),
]
u = sd.parse_universe(rows)
check(set(u) == {"AAA", "BRK-B"}, f"share classes collapse to the traded one, TV dot -> Yahoo dash: {sorted(u)}")
hist_none = [None] * len(sd.TV_HISTORY)
pr = lambda primary, **kv: {"d": tv_row(**kv)["d"] + hist_none + [primary]}
u2 = sd.parse_universe([
    # TradingView's primary class trades few shares at a high price, the other more dollars
    pr(True, name="BATRA", description="Atlanta Braves Holdings Inc Class A", average_volume_30d_calc=60000, close=54.0),
    pr(False, name="BATRK", description="Atlanta Braves Holdings Inc Class C", average_volume_30d_calc=485000, close=54.4),
    # primary abroad: no primary US listing, left out
    pr(False, name="ENB", description="Enbridge Inc.", average_volume_30d_calc=5e6, close=47.0),
    # more shares, fewer dollars: the dear class keeps it
    pr(True, name="XX.A", description="Dear Co Class A", average_volume_30d_calc=1000, close=5000.0),
    pr(False, name="XX.B", description="Dear Co Class B", average_volume_30d_calc=50000, close=20.0)])
check(set(u2) == {"BATRK", "XX-A"}, f"the class with the most dollar volume; no company listed first abroad: {sorted(u2)}")
u3 = sd.parse_universe([pr(True, name="YY.A", description="Why Co Class A", average_volume_30d_calc=100, close=None),
                        pr(False, name="YY.B", description="Why Co Class B", average_volume_30d_calc=900, close=None)])
check(set(u3) == {"YY-B"}, f"no quote on a class: the more shares traded, not the first row: {sorted(u3)}")
check(abs(u["AAA"]["roe"] - 0.25) < 1e-12, "TradingView percent converted to a fraction")
check(u["AAA"]["div_yield"] is None, "absent dividend yield stays None, not 0")
check(u["AAA"]["piotroski"] is None, "absent Piotroski stays None")
check(sd._num(float("nan")) is None and sd._num(True) is None and sd._num("x") is None,
      "_num: NaN / bool / text are absent")

# ── price_signals ────────────────────────────────────────────────────────────

n = 320
idx = pd.bdate_range("2025-01-01", periods=n)
t = np.arange(n)
rng = np.random.default_rng(7)
paths = {
    # steady uptrend: passes every Trend Template price criterion
    "UP": 50 * np.exp(0.003 * t) * (1 + 0.004 * rng.standard_normal(n)),
    # steady downtrend: fails
    "DOWN": 100 * np.exp(-0.002 * t) * (1 + 0.004 * rng.standard_normal(n)),
    # calm and flat: lowest volatility
    "CALM": 40 * (1 + 0.006 * rng.standard_normal(n)),
    # violent and flat
    "WILD": 40 * (1 + 0.05 * rng.standard_normal(n)),
}
close = pd.DataFrame(paths, index=idx)
high, low = close * 1.01, close * 0.99
sig = sd.price_signals(close, high, low, close * 0 + 1e6)
last = {k: v.iloc[-1] for k, v in sig.items()}
check(bool(last["tt_core"]["UP"]), "uptrend passes the Trend Template price criteria")
check(not bool(last["tt_core"]["DOWN"]), "downtrend fails it")
check(last["tt_count"]["UP"] == 7, f"all 7 price criteria counted once each: {last['tt_count']['UP']}")
short = sd.price_signals(close.iloc[:150], high.iloc[:150], low.iloc[:150])
check(not short["tt_core"].iloc[-1].any(),
      "too little history for a 200-day average never passes (NaN comparisons are False)")
check(abs(last["mom12_1"]["UP"] - (close["UP"].iloc[-22] / close["UP"].iloc[-253] - 1)) < 1e-12,
      "12-1 momentum skips the latest month")
check(last["vol252"]["CALM"] < last["vol252"]["WILD"], "volatility orders calm below wild")

# ── compute: the screens ─────────────────────────────────────────────────────

frames = {s: pd.DataFrame({"Open": close[s], "High": high[s], "Low": low[s], "Close": close[s],
                           "Volume": 1e6}) for s in close.columns}
spy = 400 * np.exp(0.001 * t)
frames["SPY"] = pd.DataFrame({"Open": spy, "High": spy, "Low": spy, "Close": spy, "Volume": 1e8}, index=idx)


def fund_rec(sym, **kv):
    base = {k: None for k, _ in sd.TV_COLUMNS.values()}
    base.update({"symbol": sym, "name": sym, "sector": "Technology Services"})
    base.update(kv)
    return base


fund = {
    "UP": fund_rec("UP", ebit=5e8, ev=5e9, roic=0.30, gross_profit=4e9, total_assets=1e10,
                   working_capital=1e9, revenue=8e9, fa_turnover=2.0,
                   piotroski=9, pb=2.0, eps_growth_q=0.4, eps_growth_fy=0.5, roe=0.3),
    # cheapest on EBIT/EV but a bank: excluded from the Magic Formula
    "DOWN": fund_rec("DOWN", sector="Finance", ebit=9e8, ev=1e9, roic=0.5, piotroski=8, pb=0.5,
                     working_capital=1e9, revenue=8e9, fa_turnover=2.0),
    # EBIT absent: must not rank as an earnings yield of zero
    "CALM": fund_rec("CALM", ebit=None, ev=3e9, roic=0.2, piotroski=None, working_capital=1e9, revenue=8e9,
                     fa_turnover=2.0),
    # CAN SLIM growth but ROE unreported: no data, not a pass
    "WILD": fund_rec("WILD", ebit=1e8, ev=2e9, roic=0.1, eps_growth_q=0.6, eps_growth_fy=0.6, roe=None,
                     working_capital=-5e8, revenue=1e9, fa_turnover=4.0),
}
df, lists, market, asof = sd.compute(fund, frames)

# worked examples: the card's rule-by-rule check of the first pick must pass
# every rule, and the first name that missed must fail at least one — else the
# example's comparisons have drifted from the screen's
ex_extras = {}
sd.compute(fund, frames, ex_extras)
for sid_, ex_ in ex_extras["examples"].items():
    if lists.get(sid_):
        pick_ = ex_.get("pick") or {}
        check(pick_.get("symbol") == lists[sid_][0] and pick_["checks"] and all(c["ok"] for c in pick_["checks"]),
              f"{sid_}: the first pick passes every checked rule: {pick_}")
    if "miss" in ex_:
        check(ex_["miss"]["symbol"] not in lists.get(sid_, [])
              and not all(c["ok"] for c in ex_["miss"]["checks"]),
              f"{sid_}: the first miss fails a checked rule: {ex_['miss']}")
check(set(ex_extras["examples"]) == {st["id"] for st in sd.STRATEGIES},
      f"every strategy has a worked example (none failed silently): {sorted(ex_extras['examples'])}")
json.dumps(ex_extras["examples"], allow_nan=False)

# The same on a 60-name market wide enough that the top-25/top-30 cuts, the
# 95% quantile and the pools all bind, and most strategies have BOTH a pick
# and a miss: a check that drifts from its screen shows up here.
rng60 = np.random.default_rng(11)
n60 = 330
idx60 = pd.bdate_range("2025-01-01", periods=n60)
t60 = np.arange(n60)
fr60, fund60 = {}, {}
for i in range(60):
    drift = rng60.uniform(-0.002, 0.006)
    vol = rng60.uniform(0.005, 0.04)
    c = 30 * np.exp(drift * t60 + np.cumsum(vol * rng60.standard_normal(n60)))
    if i % 7 == 0:  # some resting leaders: a strong run, then a shallow, tightening pullback
        c = 30 * np.exp(0.006 * np.minimum(t60, n60 - 12)) * (1 + 0.004 * rng60.standard_normal(n60))
    if i % 7 == 1:  # explosive movers: a big, volatile run to new highs (breakout candidates)
        c = 20 * np.exp(0.009 * t60) * (1 + 0.01 * rng60.standard_normal(n60))
    if i in (2, 9):  # a sharp V: a year's decline, then a 30-session rally — strong RS, but the
        # 150-day is still under the 200-day (one price rule away)
        c = 30 * np.where(t60 < 300, np.exp(-0.002 * t60), np.exp(-0.002 * 300 + 0.045 * (t60 - 300)))
    rngs = 1 + rng60.uniform(0.005, 0.05, n60)
    if i % 7 == 1:
        rngs = 1 + rng60.uniform(0.05, 0.08, n60)  # ADR well above 4%
    hi, lo = c * np.sqrt(rngs), c / np.sqrt(rngs)
    sym = f"S{i:02d}"
    fr60[sym] = pd.DataFrame({"Open": c, "High": hi, "Low": lo, "Close": c,
                              "Volume": rng60.uniform(2e5, 5e6)}, index=idx60)
    mc = float(rng60.uniform(2e9, 2e11))
    fund60[sym] = fund_rec(sym, sector=["Technology Services", "Finance", "Health Technology"][i % 3],
                           industry=f"I{i % 6}", mcap=mc, ev=mc * rng60.uniform(0.8, 1.3),
                           ebit=mc * rng60.uniform(-0.02, 0.15), roic=rng60.uniform(-0.1, 0.4),
                           working_capital=mc * rng60.uniform(-0.05, 0.2), fa_turnover=rng60.uniform(0.5, 8),
                           gross_profit=mc * rng60.uniform(0.05, 0.5), total_assets=mc * rng60.uniform(0.5, 2),
                           piotroski=int(rng60.integers(3, 10)), pb=rng60.uniform(-1, 8),
                           eps_growth_q=rng60.uniform(-0.5, 1.0), eps_growth_fy=rng60.uniform(-0.5, 1.0),
                           roe=rng60.uniform(-0.1, 0.5), net_income=mc * rng60.uniform(-0.02, 0.1),
                           revenue=mc * rng60.uniform(0.1, 2), ocf=mc * rng60.uniform(-0.02, 0.12),
                           div_yield=rng60.uniform(0, 0.04), buyback_yield=rng60.uniform(0, 0.03))
    if i % 7 in (0, 1):  # growth leaders: CAN SLIM's earnings and returns
        fund60[sym].update(eps_growth_q=0.6, eps_growth_fy=0.5, roe=0.3)
fr60["SPY"] = frames["SPY"].reindex(idx60).ffill().bfill()
ex60 = {}
_, lists60, _, _ = sd.compute(fund60, fr60, ex60)
both = 0
for st in sd.STRATEGIES:
    sid_ = st["id"]
    ex_ = ex60["examples"].get(sid_)
    check(ex_ is not None, f"60 names: {sid_} has a worked example")
    if not ex_:
        continue
    if lists60.get(sid_):
        check(ex_["pick"]["symbol"] == lists60[sid_][0] and all(c["ok"] for c in ex_["pick"]["checks"]),
              f"60 names: {sid_} pick passes every check: {ex_['pick']}")
    if "miss" in ex_:
        check(ex_["miss"]["symbol"] not in lists60.get(sid_, [])
              and not all(c["ok"] for c in ex_["miss"]["checks"]),
              f"60 names: {sid_} miss fails a check: {ex_['miss']}")
    both += bool(ex_.get("pick")) and bool(ex_.get("miss"))
# all but the Leader Pullback, whose resting-at-support setup a random market
# does not produce (its pick path was checked on the real 2026-10-19 scan)
check(both >= 10, f"60 names: strategies with both a pick and a miss: {both} of {len(sd.STRATEGIES)}")
# ── breadth ──────────────────────────────────────────────────────────────────
_, _, mk60, _ = sd.compute(fund60, fr60)
c60 = pd.DataFrame({s: fr60[s]["Close"] for s in fund60})
want = float((c60.iloc[-1] > c60.rolling(200).mean().iloc[-1]).mean())
check(abs(mk60["above200_share"] - want) < 1e-12, f"share above the 200-day: {mk60['above200_share']} vs {want}")
r5_ = c60.iloc[-1] / c60.iloc[-6] - 1
check(abs(mk60["up5_share"] - float((r5_ > 0).mean())) < 1e-12, "share up over 5 sessions")
med = r5_.groupby({s: fund60[s]["sector"] for s in fund60}).median().sort_values(ascending=False)
check(mk60["sectors"] == list(med.index), f"sectors by median 5-session return: {mk60['sectors']}")
check(sd.compute(fund, {s: f.iloc[-100:] for s, f in frames.items()})[2]["above200_share"] is None,
      "no 200-day average anywhere: absent, not 0%")

# ── the scanner does not answer ─────────────────────────────────────────────
import tempfile as _tf
_dir, _real_dir, _real_fetch = _tf.mkdtemp(), sd.cache_dir, sd.fetch_universe
sd.cache_dir = lambda *p: __import__("pathlib").Path(_dir)
kept = {"AAA": dict(fund_rec("AAA", mcap=1e10, ev=1.2e10, pe=20.0, pb=4.0, ps=2.0, ev_ebitda=12.0, div_yield=0.02, q_close=100.0),
                    ni_h=[1.0, None]), "SPLIT": fund_rec("SPLIT", mcap=5e9, q_close=100.0), "GONE": fund_rec("GONE", mcap=5e9, q_close=10.0)}
sd.fetch_universe = lambda m: kept
check(sd.load_universe(2e9, now=1.8e9) == (kept, None), "a scan that answers is today's")


def _down(m):
    raise OSError("down")


sd.fetch_universe = lambda m: {"AAA": kept["AAA"]}
check(sd.load_universe(2e9, now=1.8e9)[1] is None, "a short answer is used")
sd.fetch_universe = _down
got, day_ = sd.load_universe(2e9, now=1.8e9 + 5 * 86400)
check(len(got) == 3, "...and does not replace the whole one kept")
check(got["AAA"]["mcap"] == 1e10 and got["AAA"]["ni_h"] == [1.0, None] and day_ == "2027-01-15", f"its last answer, and from when: {day_}")
for late, why in ((1.8e9 + 40 * 86400, "too old"), (None, "another universe")):
    try:
        sd.load_universe(2e9 if late else 3e8, now=late or 1.8e9)
        check(False, f"kept answer used although {why}")
    except OSError:
        pass
px_ = lambda was, p: pd.DataFrame({"Close": [was, p]}, index=pd.to_datetime(["2027-01-15", "2027-01-20"]))
# SPLIT: 2:1 since; its history is adjusted (100 reads 50) and it is up 2%
aged = sd.age_universe(kept, {"AAA": px_(100.0, 110.0), "SPLIT": px_(50.0, 51.0),
                              "OLD": px_(1.0, 2.0)}, "2027-01-15")
a_ = aged["AAA"]
check(abs(a_["mcap"] - 1.1e10) < 1 and abs(a_["ev"] - 1.3e10) < 1 and abs(a_["pe"] - 22) < 1e-9 and abs(a_["div_yield"] - 0.02 / 1.1) < 1e-12
      and abs(a_["ev_ebitda"] - 13.0) < 1e-9 and a_["q_close"] == 110.0 and a_["q_open"] is None, f"kept figures at today's price: {a_}")
check(abs(aged["SPLIT"]["mcap"] - 5e9 * 1.02) < 1 and aged["GONE"]["mcap"] is None, f"a split since changes nothing; no price, no market cap: {aged['SPLIT']['mcap']}")
# read before Monday's open, at Friday's price: Monday's fall counts
early = {"AAA": dict(kept["AAA"], q_time=1800019800 - 3 * 86400)}  # 2027-01-12
fell = pd.DataFrame({"Close": [100.0, 80.0, 80.0]}, index=pd.to_datetime(["2027-01-12", "2027-01-15", "2027-01-20"]))
check(abs(sd.age_universe(early, {"AAA": fell}, "2027-01-15")["AAA"]["mcap"] - 8e9) < 1, "from the price it was read at")
check(sd.age_universe(kept, {"AAA": px_(1.0, 2.0)}, "2027-03-01")["AAA"]["mcap"] is None, "no close near that day: no market cap")
check(kept["AAA"]["mcap"] == 1e10, "the kept answer itself is not changed")
sd.cache_dir, sd.fetch_universe = _real_dir, _real_fetch

# ── Buffett Value ────────────────────────────────────────────────────────────
hist = {"ni_h": [110.0 - 4 * i for i in range(12)], "fcf_h": [100.0 - 4 * i for i in range(12)],
        "gp_h": [400.0] * 12, "rev_h": [1000.0] * 12, "fy_h": [2025 - i for i in range(12)]}
facts = lambda h, **kw: sd.buffett_facts(h["ni_h"], h["fcf_h"], h["gp_h"], h["rev_h"], h["fy_h"], 112.0, **kw)
x = facts(hist)
check(x["years"] == 10 and x["ni_pos"] == 10 and x["fcf_pos"] == 10, f"ten years of both: {x}")
check(abs(x["owner"] - 96.0) < 1e-9, f"owner earnings = the LOWER of the 3-year averages (FCF 96 < NI 106): {x['owner']}")
check(abs(x["growth"] - ((106.0 / 78.0) ** (1 / 7) - 1)) < 1e-12, f"growth between 3-year averages, 7 years apart: {x['growth']}")
check(all(ok for _, ok in sd.buffett_quality(x, 0.20, 0.15, 300.0)), "the model business passes every test")
check(sd.buffett_facts(hist["ni_h"][:9], hist["fcf_h"][:9], [], [], None) == {}, "nine years are not ten")
gap = dict(hist, ni_h=hist["ni_h"][:4] + [None] + hist["ni_h"][5:])
check(facts(gap) == {}, "a missing year ends the history; it is never a zero-earnings year")
skip = dict(hist, fy_h=[2025, 2024, 2022] + [2021 - i for i in range(9)])
check(facts(skip) == {}, "a skipped fiscal year is not a consecutive one")
fails = lambda h=hist, roe=0.20, roic=0.15, debt=300.0: [k for k, ok in sd.buffett_quality(facts(h), roe, roic, debt) if not ok]
check(fails(dict(hist, ni_h=[-5.0 if i == 6 else v for i, v in enumerate(hist["ni_h"])])) == ["profit"], "one loss in ten fails")
neg = lambda n: dict(hist, fcf_h=[-5.0 if i in range(4, 4 + n) else v for i, v in enumerate(hist["fcf_h"])])
check(fails(neg(1)) == [] and fails(neg(2)) == ["cash"], "one year of negative free cash flow is allowed, two are not")
check(fails(roe=None) == ["roe"] and fails(roic=float("nan")) == ["roic"] and fails(debt=None) == ["debt"],
      "an absent ROE, ROIC or debt fails its test: it was never measured")
check(fails(roe=0.1499) == ["roe"] and fails(roic=0.1199) == ["roic"] and fails(debt=106.0 * 4 + 1) == ["debt"], "the thresholds")
check(fails(dict(hist, gp_h=[300.0 if i == 2 else 400.0 for i in range(12)])) == ["margin"], "an unstable gross margin fails")
check(fails(dict(hist, gp_h=[390.0 + 10 * (i % 2) for i in range(10)])) == [], "the median of an even count is the middle pair's mean")
check(fails(dict(hist, gp_h=[-20.0] * 12)) == ["margin"], "a margin reported and negative is not 'not reported'")
check(abs(facts(dict(hist, gp_h=[300.0] + [400.0] * 5 + [360.0] * 4))["gm_low"] - 300.0 / 380.0) < 1e-12, "median of ten")
check(fails(dict(hist, gp_h=[None] * 12)) == [], "a company that reports no gross profit is not failed for it")
check([k for k, ok in sd.buffett_quality(sd.buffett_facts(hist["ni_h"], hist["fcf_h"], hist["gp_h"], hist["rev_h"],
      hist["fy_h"], 80.0), 0.2, 0.15, 1.0) if not ok] == ["trend"], "collapsing earnings fail (80 < 80% of 106)")
check([k for k, ok in sd.buffett_quality({}, 0.2, 0.15, 0.0) if not ok] ==
      ["years", "profit", "cash", "growth", "debt", "margin", "trend"], "no history passes nothing it measures")
check(abs(sd.buffett_multiple(0.0) - (sum(1.1 ** -k for k in range(1, 11)) + 1.1 ** -10 * 1.03 / 0.07)) < 1e-9
      and sd.buffett_multiple(-0.2) == sd.buffett_multiple(0.0) and sd.buffett_multiple(0.5) == sd.buffett_multiple(0.08),
      "growth is held between 0 and the cap")
check(abs(x["value"] - 96.0 * sd.buffett_multiple(x["growth"])) < 1e-9, "value = owner earnings x the multiple")
# through compute(): ranked by margin of safety, at most 30, none above value
bf = {s: dict(r) for s, r in fund60.items()}
for i, s in enumerate(sorted(bf)):
    bf[s].update({k: list(v) for k, v in hist.items()}, net_income=112.0, roe=0.2, roic=0.15, total_debt=100.0,
                 mcap=x["value"] * (0.4 + 0.02 * i), q_close=50.0)
bex = {}
bdf, bl, _, _ = sd.compute(bf, fr60, bex)
ops = [s for s in sorted(bf) if bf[s]["sector"] != "Finance"]
under = [s for s in ops if bf[s]["mcap"] <= x["value"]]
check(bl["buffett"] == under[:30], f"cheapest against value first, no bank, at most 30: {bl['buffett'][:5]} of {len(under)}")
check(abs(bdf.at[under[0], "fair_value"] - 50.0 * x["value"] / bf[under[0]]["mcap"]) < 1e-9,
      "estimated value a share, at the price the market cap was struck on")
bf2 = {s: dict(r, fy_h=None) for s, r in bf.items()}
check(sd.compute(bf2, fr60)[1]["buffett"] == [], "unknown fiscal periods are not consecutive ones")
bf3 = {s: dict(r, sector="Technology Services", mcap=x["value"] * (0.3 + 0.01 * i)) for i, (s, r) in enumerate(sorted(bf.items()))}
bex3 = {}
_, bl3, _, _ = sd.compute(bf3, fr60, bex3)
w0 = bex3["setups"]["buffett"][0]
check(len(bl3["buffett"]) == 30 and w0["symbol"] == sorted(bf3)[30] and abs(w0["gap"] - 0.01) < 1e-9
      and "to reach #30" in w0["gap_text"], f"#31 is told how far its margin is from #30's: {w0}")
wait = [d["symbol"] for d in bex["setups"]["buffett"]]
check(wait == [s for s in ops if s not in bl["buffett"]][:30], f"the wait list: good, above value, nearest first: {wait[:4]}")
g_ = next(d for d in bex["setups"]["buffett"] if bf[d["symbol"]]["mcap"] > x["value"])
check(abs(g_["gap"] - (1 - x["value"] / bf[g_["symbol"]]["mcap"])) < 1e-9, "its gap is the fall to the value")
for k_ in ("pick", "miss"):
    ch = bex["examples"]["buffett"][k_]["checks"]
    check(all(c["ok"] for c in ch) == (k_ == "pick"), f"Buffett worked {k_}: {ch}")
# the scanner's history columns: lists, newest first, a null inside stays None
hr = {"d": [{"name": "HHH", "description": "Hist Co", "market_cap_basic": 5e9}.get(c) for c in cols]
      + [[3.0, None, 1.0], [2.0], None, [5.0], [2025, 2024]]}
hu = sd.parse_universe([hr])["HHH"]
check(hu["ni_h"] == [3.0, None, 1.0] and hu["gp_h"] is None and hu["fy_h"] == [2025.0, 2024.0], f"histories parsed: {hu}")

# ── price holes: not ranked on price ─────────────────────────────────────────
ix = pd.bdate_range("2026-10-01", periods=40)
base = np.linspace(10, 20, 40)
pg = pd.DataFrame({"OK": base, "HOLE": base, "TAIL": base, "NEW": base, "LAST1": base}, index=ix)
pg.iloc[30:33, 1] = np.nan          # three sessions skipped, then prices again (SNDK)
pg.iloc[-2:, 2] = np.nan            # the last two sessions missing
pg.iloc[:30, 3] = np.nan            # listed 10 sessions ago: no hole
pg.iloc[-1, 4] = np.nan             # only today's bar missing (intraday, no live bar)
check(sd.price_gaps(pg) == ["HOLE", "TAIL"], f"holes inside the last 21 sessions or the last two gone: {sd.price_gaps(pg)}")
many = pd.DataFrame({f"N{i}": base for i in range(20)}, index=ix)
stray = pd.concat([many, pd.DataFrame({"N0": [15.0]}, index=[ix[35] + pd.Timedelta(hours=12)])]).sort_index()
check(sd.price_gaps(stray) == [], f"a stray date a few names have is no hole for the rest: {sd.price_gaps(stray)}")
old = pg.copy(); old["OLD"] = np.nan; old.iloc[:5, -1] = 10.0
check("OLD" in sd.price_gaps(old) and "OLD" not in sd.price_gaps(old, exempt={"OLD"}),
      "an older cache ending before the window is 'older prices', not missing sessions")
check(sd.price_gaps(pg, exempt={"TAIL"}) == ["HOLE"],
      "a name served from an older cache (download failed) ends early by design: reported stale, not a hole")
gf = {s_: f.copy() for s_, f in frames.items()}
victim = sorted(s_ for s_ in gf if s_ != "SPY")[0]
gf[victim] = gf[victim].drop(gf[victim].index[-4:-1])  # Yahoo skipped three sessions before the last
gdf, glists, _, _ = sd.compute(fund, gf, gx := {})
check(victim in gx["price_gaps"] and np.isnan(gdf.at[victim, "rs"]) and not any(victim in glists[k] for k in
      ("trend_template", "rs_leaders", "momentum", "breakout", "low_vol", "luk_pullback")),
      f"a name with a hole is left out of the price screens and its RS: {gx['price_gaps']}")
# Piotroski: a passer without a book value is listed after the priced ones
pf = dict(fund, NEG=fund_rec("NEG", piotroski=9, pb=None))
pfr = dict(frames, NEG=frames[victim])
check(sd.compute(pf, pfr)[1]["piotroski"][-1] == "NEG", "F >= 8 with no P/B: listed last, not dropped")

# ── RS: O'Neil's published weights on each quarter's own return ──────────────
rq = pd.Series(100.0 * np.array([1.0] * 40 + [1.0 + 0.10 * min(i, 63) / 63 for i in range(63)]
                                + [1.10 * (1 - 0.05 * min(i, 63) / 63) for i in range(63)]
                                + [1.045 * (1 + 0.20 * min(i, 63) / 63) for i in range(63)]
                                + [1.254 * (1 + 0.02 * min(i, 63) / 63) for i in range(64)]),
               index=pd.bdate_range("2024-01-01", periods=293))
rc = pd.DataFrame({"Q": rq})
rsig = sd.price_signals(rc, rc, rc)
c_ = rq.to_numpy()
qs = [c_[-1 - 63 * i] / c_[-1 - 63 * (i + 1)] - 1 for i in range(4)]
check(abs(rsig["rs_raw"]["Q"].iloc[-1] - (0.4 * qs[0] + 0.2 * (qs[1] + qs[2] + qs[3]))) < 1e-12,
      f"RS = 40% on the latest quarter's own return, 20% on each of the three before: {qs}")

# ── Peter Lynch Value ────────────────────────────────────────────────────────
lh = {"ni_h": [100.0 * 1.15 ** -i for i in range(8)], "fy_h": [2025 - i for i in range(8)]}
lx = sd.lynch_facts(lh["ni_h"], lh["fy_h"])
check(lx["years"] == 6 and lx["ni_pos"] == 6 and abs(lx["growth"] - 0.15) < 1e-12,
      f"five years of growth from six fiscal years, end to end: {lx}")
check(sd.lynch_facts(lh["ni_h"][:5], lh["fy_h"][:5]) == {}, "five years are not six")
check(sd.lynch_facts(lh["ni_h"][:3] + [None] + lh["ni_h"][4:], lh["fy_h"]) == {},
      "a missing year ends the history; it is never a zero-earnings year")
check(sd.lynch_facts(lh["ni_h"], [2025, 2024, 2022, 2021, 2020, 2019, 2018, 2017]) == {},
      "a skipped fiscal year is not a consecutive one")
check(sd.lynch_facts(lh["ni_h"], []) == {} and sd.lynch_facts(lh["ni_h"], None)["years"] == 6,
      "unknown periods are not consecutive; None = consecutive already (the SEC records)")
lfails = lambda x=lx, e=10.0, debt=30.0, eq=100.0: [k for k, ok in sd.lynch_tests(x, e, debt, eq) if not ok]
check(lfails() == [], "the model company passes every test before the price")
loss = sd.lynch_facts([-1.0 if i == 3 else v for i, v in enumerate(lh["ni_h"])], lh["fy_h"])
check(loss["growth"] is None and lfails(loss) == ["profit", "growth"], f"one loss: no rate across it: {loss}")
grow = lambda r: sd.lynch_facts([100.0 * (1 + r) ** -i for i in range(6)], None)
check(lfails(grow(0.50)) == [] and lfails(grow(0.51)) == ["growth"], "growth up to 50% a year, not above")
check(lfails(grow(-0.05)) == ["growth"] and lfails(grow(0.0)) == ["growth"], "a shrinking or flat company has no growth")
check(lfails(e=0.0) == ["earnings"] and lfails(e=None) == ["earnings"], "no earnings in the last 12 months: no P/E")
check(lfails(debt=100.0 / 3) == [] and lfails(debt=33.34) == ["debt"], "debt at most 25% of debt + equity (25/75)")
check(lfails(debt=None) == ["debt"] and lfails(eq=None) == ["debt"] and lfails(debt=0.0, eq=-5.0) == ["debt"],
      "unknown debt or equity fails, and so does negative equity")
check(lfails({}) == ["years", "profit", "growth"], "no history passes nothing it measures")
check(abs(sd.lynch_ratio(0.12, 0.03, 10.0) - 1.5) < 1e-12, "the book's example: (12 + 3) / 10 = 1.5")
check(sd.lynch_ratio(0.12, None, 10.0) is None and sd.lynch_ratio(0.12, 0.0, 0.0) is None
      and sd.lynch_ratio(None, 0.0, 10.0) is None and sd.lynch_ratio(0.12, 0.0, -4.0) is None,
      "an unknown part or a P/E that is not positive: no ratio")
# through compute(): ratio >= 2, the 30 highest, no bank; the wait list from 1.5
def lynch_market(ratio_of, sector=None):
    out = {}
    for i, s in enumerate(sorted(fund60)):
        r = dict(fund60[s], ni_h=list(lh["ni_h"]), fy_h=list(lh["fy_h"]), net_income=100.0, div_yield=0.0,
                 total_debt=10.0, total_equity=100.0, q_close=50.0)
        r["mcap"] = 100.0 * 15.0 / ratio_of(i)  # P/E = 15 / ratio at 15% growth, no dividend
        if sector:
            r["sector"] = sector
        out[s] = r
    return out
lf = lynch_market(lambda i: 1.2 + 0.03 * i)
lex = {}
ldf, ll, _, _ = sd.compute(lf, fr60, lex)
lops = [s for s in sorted(lf) if lf[s]["sector"] != "Finance"]
lrat = {s: 15.0 / (lf[s]["mcap"] / 100.0) for s in lops}
want_l = sorted((s for s in lops if lrat[s] >= 2.0), key=lambda s: -lrat[s])[:30]
check(ll["lynch"] == want_l, f"ratio >= 2, highest first, no bank: {ll['lynch'][:4]} vs {want_l[:4]}")
check(abs(ldf.at[want_l[0], "lynch_ratio"] - lrat[want_l[0]]) < 1e-9
      and abs(ldf.at[want_l[0], "lynch_value"] - 50.0 * 15.0 / (lf[want_l[0]]["mcap"] / 100.0)) < 1e-9,
      "the ratio, and the price at which P/E = growth")
check(abs(ldf.at[want_l[0], "debt_cap"] - 10.0 / 110.0) < 1e-12, "debt / (debt + equity)")
pe0 = lf[want_l[0]]["mcap"] / 100.0
check(abs(ldf.at[want_l[0], "lynch_line"] - 50.0 * 15 / pe0) < 1e-9, "the earnings line: 15 x earnings a share")
fast_g = {s: dict(r, ni_h=[100.0 * 1.4 ** -i for i in range(8)]) for s, r in lynch_market(lambda i: 2.5).items()}
fg = sd.compute(fast_g, fr60)[0]
s0 = sorted(fast_g)[0]
check(abs(fg.at[s0, "lynch_value"] - 50.0 * 25 / (fast_g[s0]["mcap"] / 100.0)) < 1e-9,
      "40% growth: the value's P/E is capped at 25, not 40")
lwait = [d["symbol"] for d in lex["setups"]["lynch"]]
want_w = sorted((s for s in lops if 1.5 <= lrat[s] < 2.0), key=lambda s: -lrat[s])[:30]
check(lwait == want_w, f"the wait list: 1.5 to 2, highest first: {lwait[:4]} vs {want_w[:4]}")
check(all(abs(d["gap"] - (2.0 - lrat[d["symbol"]])) < 1e-9 for d in lex["setups"]["lynch"]),
      "its gap is the rise to 2")
for k_ in ("pick", "miss"):
    ch = lex["examples"]["lynch"][k_]["checks"]
    check(all(c["ok"] for c in ch) == (k_ == "pick"), f"Lynch worked {k_}: {ch}")
edge = lynch_market(lambda i: 1.9955 if i == 0 else 1.0)
ed = sd.compute(edge, fr60, ex_e := {})[0]
e0 = ex_e["setups"]["lynch"][0]
check(e0["symbol"] == sorted(edge)[0] and "1.99" in e0["rule"] and e0["gap_short"] == "0.01"
      and "2.00" not in e0["rule"], f"1.9955 reads 1.99 with 0.01 to go, never 2.00: {e0}")
check(sd._floor2(1.15) == 1.15 and sd._floor2(1.9955) == 1.99, "down to 2 places, float error snapped")
e7 = sd.compute(lynch_market(lambda i: 1.93 if i == 0 else 1.0), fr60, ex7 := {})[0]
check(ex7["setups"]["lynch"][0]["gap_short"] == "0.07" and "1.93" in ex7["setups"]["lynch"][0]["rule"],
      f"1.93 is 0.07 from 2, not 0.08: {ex7['setups']['lynch'][0]}")
tie = lynch_market(lambda i: 3.0 if i < 31 else 1.0, sector="Technology Services")
sd.compute(tie, fr60, ext := {})
check(ext["setups"]["lynch"][0]["short"] == "tied at the cut" and ext["setups"]["lynch"][0]["gap"] == 0.0,
      f"#31 tied with #30 is told so, not to rise: {ext['setups']['lynch'][0]}")
lf2 = lynch_market(lambda i: 2.0 + 0.01 * (59 - i), sector="Technology Services")
lex2 = {}
_, ll2, _, _ = sd.compute(lf2, fr60, lex2)
lw0 = lex2["setups"]["lynch"][0]
check(len(ll2["lynch"]) == 30 and lw0["symbol"] == sorted(lf2)[30] and abs(lw0["gap"] - 0.01) < 1e-9
      and "to pass #30" in lw0["gap_text"], f"#31 is told how far its ratio is from #30's: {lw0}")
check(sd.compute({s: dict(r, fy_h=None) for s, r in lf.items()}, fr60)[1]["lynch"] == [],
      "unknown fiscal periods are not consecutive ones")
check(sd.compute({s: dict(r, div_yield=None) for s, r in lf.items()}, fr60)[1]["lynch"] == [],
      "an unknown dividend yield is no ratio, not a zero yield")

# setting up: RS >= 70, exactly 6 of the 7 price criteria, never a passer, the
# named rule really is the one failed, and its gap is a move still needed
df60, _, _, _ = sd.compute(fund60, fr60)
su = ex60["setups"]["trend_template"]
check(len(su) > 0, f"60 names: some names are one rule from the Trend Template ({len(su)})")
labels = [r_[0] for r_ in sd.TT_RULES]
for d_ in su:
    sym_ = d_["symbol"]
    check(df60.at[sym_, "rs"] >= 70 and df60.at[sym_, "tt_count"] == 6 and sym_ not in lists60["trend_template"],
          f"setting up {sym_}: RS >= 70, 6 of 7 price criteria, not a passer")
    check(d_["rule"] in labels and d_["gap"] is not None and d_["gap"] >= 0,
          f"setting up {sym_}: names a rule and a gap still to close: {d_}")
sig60 = sd.price_signals(*[pd.DataFrame({k_: f_[c_] for k_, f_ in fr60.items() if k_ != "SPY"})
                           for c_ in ("Close", "High", "Low")])
for d_ in su:
    failing = [i for i in range(7) if not bool(sig60[f"tt_p{i}"][d_["symbol"]].iloc[-1])]
    check(failing == [labels.index(d_["rule"])],
          f"setting up {d_['symbol']}: the named rule is the one it fails ({failing}, {d_['rule']})")
# every gap formula: > 0 exactly when its rule fails, on a hand-made row where
# only that rule is in question (the fixture's setups all miss one rule)
base = {"price": 100.0, "sma50": 90.0, "sma150": 80.0, "sma200": 70.0, "sma200_prev": 65.0,
        "lo52": 50.0, "hi52": 110.0}
bad = [{"price": 75.0}, {"sma150": 65.0}, {"sma200_prev": 72.0}, {"sma50": 78.0}, {"sma50": 105.0},
       {"lo52": 80.0}, {"hi52": 140.0}]
for i, (label_, gap_fn, _w, _s) in enumerate(sd.TT_RULES):
    check(gap_fn(base) <= 0, f"TT_RULES[{i}] {label_}: no gap left when the rule passes")
    check(gap_fn({**base, **bad[i]}) > 0, f"TT_RULES[{i}] {label_}: a positive gap when it fails")
# every screen's setting-up list: its own, never overlapping the screen,
# in its tested definition
su_all = ex60["setups"]
check(set(su_all) == {st["id"] for st in sd.STRATEGIES if st["id"] != "rs_leaders"},
      f"every screen has a setting-up list: {sorted(su_all)}")
for sid_, items in su_all.items():
    syms_ = [d_["symbol"] for d_ in items]
    check(not set(syms_) & set(lists60.get(sid_, [])), f"{sid_}: setting up never repeats the list itself")
    check(len(syms_) == len(set(syms_)), f"{sid_}: no name twice")
    check(all(d_["rule"] and d_["gap_short"] is not None for d_ in items), f"{sid_}: each names a rule and a gap")
mom_ok = df60["mom12_1"][df60["dollar_vol50"] >= sd.LIQUID_MIN]
n_mom = max(1, int(round(mom_ok.notna().sum() * 0.10)))
order = mom_ok.dropna().sort_values(ascending=False, kind="stable").index
check([d_["symbol"] for d_ in su_all["momentum"]] == list(order[n_mom:2 * n_mom]),
      "momentum setting up = the next decile, in rank order")
check(all(df60.at[d_["symbol"], "piotroski"] == 7 for d_ in su_all["piotroski"])
      and len(su_all["piotroski"]) == int((df60["piotroski"] == 7).sum()),
      "piotroski setting up = every F-score 7")
combo60 = sd.pct_rank(df60["r1m"]) + sd.pct_rank(df60["r3m"]) + sd.pct_rank(df60["r6m"])
check(all(combo60[d_["symbol"]] >= combo60.quantile(0.95) for d_ in su_all["breakout"]),
      "breakout setting up = leaders only")
for d_ in su_all["breakout"]:
    r_ = df60.loc[d_["symbol"]]
    checks_ = [r_["adr20"] >= 0.04, r_["off_high"] >= -0.15,
               r_["price"] > r_["sma10"] and r_["price"] > r_["sma20"], r_["dollar_vol50"] >= 20e6]
    check(all(np.isfinite(r_[c_]) for c_ in ("adr20", "off_high", "sma10", "sma20", "dollar_vol50"))
          and sum(not c_ for c_ in checks_) == 1 and d_["gap"] is not None and d_["gap"] >= 0,
          f"breakout setting up {d_['symbol']}: every filter measured, exactly one failed, a real gap")
# a recent listing (~200 sessions: no 52-week high yet) that ran hard: never
# "one filter short" — its missing value is no data, and the tested universe
# never held it (>= 260 bars)
ipo_idx = idx60[-200:]
ipo_c = 10 * np.exp(0.012 * np.arange(200))
fr_ipo = dict(fr60)
fr_ipo["IPO"] = pd.DataFrame({"Open": ipo_c, "High": ipo_c * 1.06, "Low": ipo_c / 1.06, "Close": ipo_c,
                              "Volume": 5e6}, index=ipo_idx)
fund_ipo = dict(fund60)
fund_ipo["IPO"] = fund_rec("IPO", mcap=5e9)
ex_ipo = {}
sd.compute(fund_ipo, fr_ipo, ex_ipo)
check("IPO" not in {d_["symbol"] for d_ in ex_ipo["setups"]["breakout"]},
      "a name too young for a 52-week high is not one breakout filter short")
free60 = df60["vol252"][~(df60["vol60"] < sd.PINNED_VOL)]
n_lv = max(1, int(round(free60.notna().sum() * 0.10)))
lv = (-free60).dropna().sort_values(ascending=False, kind="stable").index
check([d_["symbol"] for d_ in su_all["low_vol"]] == list(lv[n_lv:2 * n_lv]), "low vol setting up = the next decile")
check(all(d_["gap"] is not None and d_["gap"] >= 0 for v_ in su_all.values() for d_ in v_),
      "every gap is a move still to go (>= 0)")
# spin-offs: Yahoo's odd "split" ratios, not real splits, and not small ones
for r_, spin_ in ((6.665, True), (1.241, True), (2.39, True), (1.323, True), (0.9535, True), (1.061, False),
                  (2.0, False), (1.5, False), (8.0, False), (1.25, False), (1.333333, False), (1.05, False),
                  (0.1, False), (0.05, False), (0.0667, False), (0.3333333333333333, False), (0.0, False),
                  (float("nan"), False)):
    check(sd.is_spin_ratio(r_) is spin_, f"is_spin_ratio({r_}) is {spin_}")
# a spun-off parent keeps its price side and loses the accounts of the company before it
rich = [s_ for s_ in lists60["piotroski"] + lists60["lynch"] + lists60["buffett"] + lists60["magic_formula"]]
sp_ = rich[0]
def with_split(day_, ratio_):
    f_ = {s_: x_.copy() for s_, x_ in fr60.items()}
    f_[sp_]["Stock Splits"] = 0.0
    f_[sp_].loc[f_[sp_].index[day_], "Stock Splits"] = ratio_
    return f_
from datetime import datetime as _dtm, timezone as _tzu
at60 = _dtm(idx60[-1].year, idx60[-1].month, idx60[-1].day, 23, 0, tzinfo=_tzu.utc)  # after that session's close
READ_ACCOUNTS = ("buffett", "lynch", "magic_formula", "piotroski", "trending_value", "quality_momentum", "canslim")
dsp, lsp, _, _ = sd.compute(fund60, with_split(-50, 6.665), xsp := {}, at60)
check(xsp["spun_off"] == [sp_] and not any(sp_ in lsp[k_] for k_ in READ_ACCOUNTS)
      and not any(d_["symbol"] == sp_ for k_ in READ_ACCOUNTS for d_ in xsp["setups"][k_]),
      f"a spin-off is on no screen that reads the accounts, nor next in line for one: {sp_} {xsp['spun_off']}")
check(np.isfinite(dsp.at[sp_, "rs"]) and np.isnan(float(dsp.at[sp_, "pe"] or np.nan)), "its price signals stand, its P/E does not")
_, l2_, _, _ = sd.compute(fund60, with_split(-50, 2.0), x2_ := {}, at60)
check(x2_["spun_off"] == [] and l2_ == lists60, "a real split changes nothing")
late = {sp_: with_split(-50, 6.665)[sp_]}
check(sd.spun_off(late, at60 + pd.Timedelta(days=sd.SPIN_DAYS)) == {}, "fiscal year unknown: it ends after the longest wait")
# known: only once a whole fiscal year after it is reported, however long that takes
def spun_on(day_, year_end, today_):
    f_ = pd.DataFrame({"Close": 10.0, "Stock Splits": 0.0}, index=pd.bdate_range("2026-01-02", "2028-12-29"))
    f_.loc[day_, "Stock Splits"] = 6.665
    end_ = pd.Timestamp(year_end, tz="UTC").timestamp()
    return bool(sd.spun_off({"P": f_}, _dtm.fromisoformat(today_ + "T23:00:00+00:00"), {"P": {"fy_end": end_}}))
check(spun_on("2026-10-01", "2026-12-31", "2028-01-31"), "CTVA: out while the newest year is 2026, past 430 days")
check(not spun_on("2026-10-01", "2027-12-31", "2028-02-15"), "CTVA: back with fiscal 2027")
check(spun_on("2026-06-01", "2026-05-31", "2026-12-18") and not spun_on("2026-06-01", "2027-05-31", "2027-07-20"),
      "FDX: spun on the first day of its fiscal year, back with that year")
check(spun_on("2026-07-07", "2027-06-30", "2027-09-01") and not spun_on("2026-07-07", "2028-06-24", "2028-08-20"),
      "a year that began a week before it is not whole; a 52-week year is")
live_ = with_split(-1, 6.665)
_, ll_, _, _ = sd.compute(fund60, {s_: x_.assign(**{"Stock Splits": 0.0}) for s_, x_ in live_.items()}, xl_ := {}, at60,
                          spun=sd.spun_off(live_, at60))
check(xl_["spun_off"] == [sp_] and not any(sp_ in ll_[k_] for k_ in READ_ACCOUNTS),
      "a spin-off dated today counts although the live bar replaced its row")
# a thin leader and a stock held by an offer
top_ = lists60["momentum"][0]
thin = {s_: x_.copy() for s_, x_ in fr60.items()}
thin[top_]["Volume"] = 1000.0
_, lt_, _, _ = sd.compute(fund60, thin, {})
check(top_ not in lt_["momentum"] and top_ not in lt_["rs_leaders"], f"{top_}: a thin stock leads neither ranking")
calm_ = lists60["low_vol"][0]
held = {s_: x_.copy() for s_, x_ in fr60.items()}
for c_ in ("Open", "High", "Low", "Close"):
    held[calm_].iloc[-70:, held[calm_].columns.get_loc(c_)] = 50.0
_, lh_, _, _ = sd.compute(fund60, held, xh_ := {})
check(calm_ not in lh_["low_vol"] and calm_ not in {d_["symbol"] for d_ in xh_["setups"]["low_vol"]},
      f"{calm_}: a price that stands still is not a calm stock")
# next_in_line itself (the 60-name pools are too small for Quality+Momentum and
# Trending Value to have a next 25): ranks n+1..2n, the screen's order, gaps to the cut
ser = pd.Series({"a": 9.0, "b": 8.0, "c": 7.0, "d": 6.0, "e": 5.0, "f": 4.0, "g": 3.0, "h": np.nan})
nl = sd.next_in_line(ser, {"a", "b", "c"}, 3)
check([d_["symbol"] for d_ in nl] == ["d", "e", "f"] and [d_["gap"] for d_ in nl] == [1.0, 2.0, 3.0],
      f"next_in_line: the next n after the cut, with the gap to the cut's value: {nl}")
check(sd.next_in_line(ser, set(), 0) == [] and sd.next_in_line(ser.iloc[:2], set(), 3) == [],
      "next_in_line: nothing when there is no cut")
trap = df60.index[(df60["tt_count"] == 7) & (df60["rs"] < 70)]
check(not set(trap) & {d_["symbol"] for d_ in su}, "a full price trend without RS (the measured trap) is left out")
check([d_["symbol"] for d_ in su] == sorted([d_["symbol"] for d_ in su], key=lambda x: (-df60.at[x, "rs"], x)),
      "setting up is ranked by RS")
check("nan" not in json.dumps(ex60["examples"]).lower().replace("finance", ""),
      "no example value prints a literal nan")
check("SPY" not in df.index, "the benchmark is not a screen candidate")
check(lists["magic_formula"][:1] == ["UP"] and "DOWN" not in lists["magic_formula"],
      f"Magic Formula ranks operating companies only: {lists['magic_formula']}")
check("CALM" not in lists["magic_formula"], "absent EBIT does not rank")
check(abs(df.at["UP", "roc"] - 5e8 / (1e9 + 8e9 / 2.0)) < 1e-12,
      f"Greenblatt's ROC = EBIT / (working capital + revenue / fixed-asset turnover): {df.at['UP', 'roc']}")
check(np.isnan(df.at["WILD", "roc"]) and "WILD" not in lists["magic_formula"],
      "capital not positive (-0.5B + 0.25B): no return on capital, not ranked")
check(np.isnan(df.at["DOWN", "roc"]), "a bank has no Greenblatt return on capital")
check(np.isnan(df.at["CALM", "earnings_yield"]), "absent EBIT -> earnings yield NaN, not 0")
check(set(lists["piotroski"]) == {"UP", "DOWN"} and lists["piotroski"][0] == "DOWN",
      f"F >= 8, cheapest book first; absent score excluded: {lists['piotroski']}")
check("WILD" not in lists["canslim"], "unreported ROE is not a CAN SLIM pass")
check(lists["low_vol"] == ["CALM"], f"low volatility = calmest decile: {lists['low_vol']}")
check("UP" in lists["trend_template"] and "DOWN" not in lists["trend_template"],
      f"trend template list: {lists['trend_template']}")
check(np.isnan(df.at["CALM", "shareholder_yield"]),
      "no dividend and no buyback reported -> shareholder yield absent, not 0")
check(np.isnan(df.at["CALM", "value_score"]), "value composite needs >= 4 of its 6 ratios")
check(np.isnan(df.at["DOWN", "gpa"]), "gross profitability is not computed for Finance")
check(market.get("above200") is True, f"market regime read from SPY: {market}")
check(asof == idx[-1].strftime("%Y-%m-%d"), "as-of is the last bar's exchange date")
check(1 <= df["rs"].min() and df["rs"].max() <= 99, "RS rating is a 1..99 percentile")

# ── output contract ──────────────────────────────────────────────────────────

check(sd._clean(float("nan")) is None and sd._clean(np.float64("inf")) is None,
      "NaN/inf serialise as null")
check(sd._clean(np.bool_(True)) is True, "numpy bool serialises as a JSON bool")
row = {k: sd._clean(df.at["CALM", k]) for k in sd.OUT_FIELDS if k in df.columns}
json.dumps(row, allow_nan=False)  # raises if a NaN slipped through
ids = [s["id"] for s in sd.STRATEGIES]
check(len(ids) == len(set(ids)) and set(ids) == set(lists),
      "every strategy has a list and every list a strategy")
for s in sd.STRATEGIES:
    check(all(c in sd.OUT_FIELDS for c in s["columns"]), f"{s['id']}: columns are emitted fields")
    check("backtest" in s and s.get("note"), f"{s['id']}: names its backtest (or None) and carries a note")

# every column a strategy emits must have a C++ definition, or the screen
# silently drops it (ScreenerScreen skips unknown keys)
import re
hdr = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src",
                        "screens", "screener", "ScreenerModel.h"), encoding="utf-8").read()
cpp_keys = set(re.findall(r'\{"([a-z0-9_]+)", "[^"]+", Kind::', hdr))
check(len(cpp_keys) > 20, f"parsed the C++ column table: {len(cpp_keys)} keys")
for s_ in sd.STRATEGIES:
    missing = [c for c in s_["columns"] if c not in cpp_keys]
    check(not missing, f"{s_['id']}: columns without a C++ ColumnDef: {missing}")

# ── review fixes ─────────────────────────────────────────────────────────────

# one missing interior bar must not blank a stock's 52-week/SMA signals
gap = close.copy()
gap.iloc[-30, gap.columns.get_loc("UP")] = np.nan
gs = sd.price_signals(gap, gap * 1.01, gap * 0.99)
check(bool(gs["tt_core"]["UP"].iloc[-1]), "a one-bar hole does not drop the uptrend from the Trend Template")
check(np.isfinite(gs["hi52"]["UP"].iloc[-1]), "52-week high survives a one-bar hole")
# a missing LAST bar is carried (<= 5 sessions, no look at later bars); a
# series that ended longer ago goes NaN
ended = close.copy()
ended.iloc[-3:, ended.columns.get_loc("DOWN")] = np.nan
es = sd.price_signals(ended, ended * 1.01, ended * 0.99)
check(np.isfinite(es["sma50"]["DOWN"].iloc[-1]), "a 3-bar trailing hole is carried")
ended.iloc[-8:, ended.columns.get_loc("DOWN")] = np.nan
es = sd.price_signals(ended, ended * 1.01, ended * 0.99)
check(np.isnan(es["sma50"]["DOWN"].iloc[-1]), "a series that ended 8 sessions ago is not carried")
# volatility is measured on real bars: carried bars are not 0% days
holes = close.copy()
holes.iloc[-100::10, holes.columns.get_loc("WILD")] = np.nan
hs = sd.price_signals(holes, holes * 1.01, holes * 0.99)
want = holes["WILD"].pct_change(fill_method=None).rolling(252, min_periods=200).std().iloc[-1] * np.sqrt(252)
check(abs(hs["vol252"]["WILD"].iloc[-1] - want) < 1e-12,
      "volatility is measured on real bars only — carried bars are not 0% days")

# no bar on the last session -> no 1-day change (not +0.0%)
fr2 = {k: v.copy() for k, v in frames.items()}
fr2["UP"] = fr2["UP"].iloc[:-1]
df4, _, _, _ = sd.compute(fund, fr2)
check(np.isnan(df4.at["UP", "chg_1d"]), "missing last bar -> 1D change absent")
check(np.isfinite(df4.at["CALM", "chg_1d"]), "others keep their 1D change")

# one frame with an extra date (a pre-market stub, a holiday bar) must not
# become "the last session" for everyone
fr3 = {k: v.copy() for k, v in frames.items()}
stub = fr3["CALM"].iloc[-1:].copy()
stub.index = stub.index + pd.Timedelta(days=1)
stub[["Open", "High", "Low", "Close"]] = np.nan
fr3["CALM"] = pd.concat([fr3["CALM"], stub])
df5, _, _, asof5 = sd.compute(fund, fr3)
check(asof5 == idx[-1].strftime("%Y-%m-%d"), f"a one-frame stray row does not date the scan: {asof5}")
check(np.isfinite(df5.at["UP", "chg_1d"]), "a one-frame stray row does not blank everyone's 1D change")

# ADR is measured on real bars: a carried bar does not repeat yesterday's range
ah = close.copy()
ah.iloc[-5:-2, ah.columns.get_loc("WILD")] = np.nan
hi_, lo_ = ah * 1.03, ah * 0.99
hi_.iloc[-6, hi_.columns.get_loc("WILD")] = ah["WILD"].iloc[-6] * 1.5  # one huge range before the gap
asg = sd.price_signals(ah, hi_, lo_)
real_bars = (hi_["WILD"].iloc[-20:] / lo_["WILD"].iloc[-20:] - 1).dropna()
check(len(real_bars) == 17, "fixture: 3 of the last 20 bars missing")
check(abs(asg["adr20"]["WILD"].iloc[-1] - float(np.mean(real_bars.to_numpy()))) < 1e-12,
      "ADR = mean range of the REAL bars among the last 20")
carried = (hi_["WILD"].ffill(limit=5) / lo_["WILD"].ffill(limit=5) - 1).iloc[-20:].mean()
check(abs(asg["adr20"]["WILD"].iloc[-1] - carried) > 1e-6, "…which differs from counting carried bars")

# the price cache holds every universe: a write must merge, even from a
# forced run that never read the file (it once replaced it wholesale)
import tempfile, pickle as _pk, time as _t
with tempfile.TemporaryDirectory() as td:
    cp = os.path.join(td, "prices.pkl")
    with open(cp, "wb") as fh:
        _pk.dump({"frames": {"OTHER": "o"}, "fetched": {"OTHER": 1.0}}, fh)
    mine = {"frames": {"MINE": "m"}, "fetched": {"MINE": 2.0}}
    sd._persist(mine, cp, {"mtime": None, "saved": _t.time()})   # force-style state
    with open(cp, "rb") as fh:
        got = _pk.load(fh)
    check(set(got["frames"]) == {"OTHER", "MINE"}, f"forced write merges with the disk: {sorted(got['frames'])}")
    # and a newer frame on disk beats ours
    with open(cp, "wb") as fh:
        _pk.dump({"frames": {"MINE": "newer"}, "fetched": {"MINE": 9.0}}, fh)
    sd._persist({"frames": {"MINE": "m"}, "fetched": {"MINE": 2.0}}, cp, {"mtime": None, "saved": 0})
    with open(cp, "rb") as fh:
        check(_pk.load(fh)["frames"]["MINE"] == "newer", "newest fetch wins the merge")

# Leader pullback: a constructed setup — a 60% run, then a quiet, shallow
# pullback to the 21 EMA with higher lows and shrinking ranges, turning up
n2 = 320
t2 = np.arange(n2)
base = np.where(t2 < 250, 40 * np.exp(0.0035 * t2), np.nan)
up = 40 * np.exp(0.0035 * 249)
tail = np.concatenate([up * (1 + 0.012 * np.sin(np.arange(70) / 3.0) * np.exp(-np.arange(70) / 40)
                             + 0.0006 * np.arange(70))])
path = np.where(t2 < 250, base, tail[np.clip(t2 - 250, 0, 69)])
cp = pd.DataFrame({"PB": path}, index=pd.bdate_range("2025-01-01", periods=n2))
rng_w = np.linspace(0.03, 0.008, n2)
hp, lp = cp * (1 + rng_w[:, None] / 2), cp * (1 - rng_w[:, None] / 2)
ps = sd.price_signals(cp, hp, lp, cp * 0 + 1e6)
e, st = ps["pb_entry"]["PB"].iloc[-1], ps["pb_stop"]["PB"].iloc[-1]
check(1 - st / e >= 0.01 - 1e-9, f"stop at least 1% under the entry: {1 - st / e:.4f}")
check(e == hp["PB"].iloc[-1], "entry = a buy stop at today's high")
# the stop sits UNDER the pullback low, never inside the pullback; a low more
# than 3% away is skipped, not tightened
deep = sd.pullback_signals(cp, hp, lp.mul(0.5))
d_low = lp.mul(0.5)["PB"].iloc[-3:].min()
check(deep["pb_stop"]["PB"].iloc[-1] < d_low, "the stop is under the pullback low")
check(not deep["pb_rest"]["PB"].iloc[-1], "a pullback needing more than a 3% stop is not a setup")
tight = sd.pullback_signals(cp, hp, hp * 0.9999)
check(abs(1 - tight["pb_stop"]["PB"].iloc[-1] / tight["pb_entry"]["PB"].iloc[-1] - 0.01) < 1e-9, "tight low -> 1% stop")
# the leader cut is the top quarter of the COMBINED rank, not >= 0.75 on an average of ranks
grid = {k: pd.DataFrame([np.linspace(0.31, 1.0, 100) if k != "r6m" else np.linspace(1.0, 0.31, 100)],
                        columns=[f"S{i}" for i in range(100)]) for k in ("r1m", "r3m", "r6m")}
grid["dollar_vol50"] = pd.DataFrame([[5e7] * 100], columns=grid["r1m"].columns)
ld2, _ = sd.pullback_leaders(grid, pd.DataFrame(True, index=[0], columns=grid["r1m"].columns))
check(20 <= int(ld2.iloc[0].sum()) <= 30, f"about a quarter of an all-up universe leads: {int(ld2.iloc[0].sum())}")
# the zone is judged against EACH day's EMA: a fast riser whose average climbs
# up to an old low has not touched support
# KOD's shape: a long base, a jump, then a dip to a level the RISING average
# only reaches days later
kod = np.r_[np.full(200, 20.0), np.linspace(21, 40, 12), [30.0, 37.0, 38.0]]
riser = pd.DataFrame({"R": kod}, index=pd.bdate_range("2025-01-01", periods=len(kod)))
rs_ = sd.pullback_signals(riser, riser * 1.005, riser * 0.995)
lows, e21 = riser["R"] * 0.995, rs_["ema21"]["R"]
check(lows.iloc[-3:].min() <= e21.iloc[-1] * 1.02, "fixture: the old low is within 2% of TODAY's EMA")
check(not (lows.iloc[-3:] <= e21.iloc[-3:] * 1.02).any(), "fixture: no day's low reached THAT day's EMA")
check(not rs_["pb_rest"]["R"].iloc[-1], "support is judged per day: an average climbing to an old low is not a touch")
# falling knife: below the averages, lower lows -> never a setup
knife = sd.pullback_signals(close[["DOWN"]], high[["DOWN"]], low[["DOWN"]])
check(not knife["pb_rest"]["DOWN"].iloc[-60:].any(), "a downtrend is never 'resting'")
# leaders are cross-sectional within the universe given
lead_df = {k: pd.DataFrame({"A": [0.5], "B": [0.01], "C": [0.02], "D": [0.03]}) for k in ("r1m", "r3m", "r6m")}
lead_df["dollar_vol50"] = pd.DataFrame({"A": [5e7], "B": [5e7], "C": [5e7], "D": [5e7]})
ld, _ = sd.pullback_leaders(lead_df, pd.DataFrame(True, index=[0], columns=list("ABCD")))
check(ld.iloc[0].tolist() == [True, False, False, False], f"only the top quarter, up 30%+, leads: {ld.iloc[0].tolist()}")
lead_df["dollar_vol50"]["A"] = 1e6
ld, _ = sd.pullback_leaders(lead_df, pd.DataFrame(True, index=[0], columns=list("ABCD")))
check(not ld.iloc[0, 0], "a leader that barely trades is removed")

# meta: strategies + evidence, no lists, no network
m = sd.meta()
check(len(m["strategies"]) == len(sd.STRATEGIES) and "rows" not in m, "meta has every strategy and no rows")
check(all(s_["symbols"] == [] for s_ in m["strategies"]), "meta lists are empty")
check(all(s_["rules"] for s_ in m["strategies"]), "meta carries every strategy's rules")
for s_ in m["strategies"]:
    check(all(s_.get(k) for k in ("idea", "use", "tested", "practice")) and s_.get("reading"),
          f"{s_['id']}: the write-up has its idea, use, test, practice and reading")
    check(all(len(r_) == 2 and r_[0] and r_[1].startswith("https://") for r_ in s_["reading"]),
          f"{s_['id']}: every reading has its text and an https link")
    check(s_["rank_key"] == "" or s_["rank_key"] in s_["columns"],
          f"{s_['id']}: the ranking column is one the list shows ({s_['rank_key']})")
by_id = {s_["id"]: s_ for s_ in m["strategies"]}
check(by_id["rs_leaders"]["rules"][:-2] == by_id["trend_template"]["rules"]
      and "$20M" in by_id["rs_leaders"]["rules"][-2]
      and "25" in by_id["rs_leaders"]["rules"][-1], "RS Leaders lists the Trend Template's rules, the volume floor, then the top 25")
json.dumps(m, allow_nan=False, default=sd._clean)

from datetime import datetime, timezone
# the live bar (TradingView, delayed) during the session
sess = datetime(2026, 7, 15, 17, 0, tzinfo=timezone.utc)  # 13:00 EDT, a Wednesday
didx = pd.bdate_range("2026-06-01", "2026-07-14")
fr_live = {"AAA": pd.DataFrame({"Open": 50.0, "High": 51.0, "Low": 49.0, "Close": 50.0, "Volume": 1e6}, index=didx)}
bar_t = datetime(2026, 7, 15, 13, 30, tzinfo=timezone.utc).timestamp()
q_ok = {"AAA": {"q_open": 50.5, "q_high": 52.0, "q_low": 50.1, "q_close": 51.7, "q_volume": 5e5, "q_change": 0.034,
                "q_time": bar_t, "q_update": sess.timestamp() - 900, "q_mode": "delayed_streaming_900"}}
out, info = sd.apply_live_bars(fr_live, q_ok, now=sess)
check(info["applied"] == 1 and out["AAA"].index[-1] == pd.Timestamp("2026-07-15")
      and out["AAA"]["Close"].iloc[-1] == 51.7, f"today's bar appended from the quote: {info}")
# update_time is when the delayed quote was SENT: the prices are 15 min older
check(info["delayed_min"] == 15 and info["price_time"] == "12:30 ET", f"delay + price time, as reported: {info}")
for label, q, why in [
    # 2:1 split Yahoo has not absorbed: ours -49%, TradingView's own +1%
    ("2:1 split day", dict(q_ok["AAA"], q_open=25.0, q_high=25.6, q_low=24.9, q_close=25.3, q_change=0.012), "split"),
    ("no TradingView change", dict(q_ok["AAA"], q_change=None), "unverifiable"),
    ("inconsistent", dict(q_ok["AAA"], q_low=52.5), "ohlc"),
    ("yesterday's bar", dict(q_ok["AAA"], q_time=bar_t - 86400), "date"),
]:
    _, inf = sd.apply_live_bars(fr_live, {"AAA": q}, now=sess)
    check(inf["applied"] == 0 and inf["on_last_close"] == 1, f"{label}: not used, the name stays on its last close")
# a REAL +40% earnings gap is consistent with TradingView's own change: kept
gap = {"AAA": dict(q_ok["AAA"], q_open=66.0, q_high=72.0, q_low=65.0, q_close=70.0, q_change=0.40)}
og, ig = sd.apply_live_bars(fr_live, gap, now=sess)
check(ig["applied"] == 1 and og["AAA"]["Close"].iloc[-1] == 70.0, "a genuine big move is not mistaken for a split")
# a history missing yesterday (its download failed) gets no live bar across the hole
spy_l = pd.DataFrame({"Open": 1.0, "High": 1.0, "Low": 1.0, "Close": 1.0, "Volume": 1.0}, index=didx)
holey = {"SPY": spy_l, "BBB": fr_live["AAA"], "CCC": fr_live["AAA"],
         "AAA": fr_live["AAA"].iloc[:-1]}  # AAA ends the session before yesterday
oh, ih = sd.apply_live_bars(holey, q_ok, now=sess)
check(ih["applied"] == 0 and oh["AAA"].index[-1] == pd.Timestamp("2026-07-13"), "no splice across a missing day")
ok_l = {"SPY": spy_l, "AAA": fr_live["AAA"]}
_, ik = sd.apply_live_bars(ok_l, q_ok, now=sess)
check(ik["applied"] == 1, "history ending on the previous session takes the live bar")
# SPY itself stale must not make every current name look stale
stale_spy = {"SPY": spy_l.iloc[:-1], "BBB": fr_live["AAA"], "CCC": fr_live["AAA"], "AAA": fr_live["AAA"]}
_, iss = sd.apply_live_bars(stale_spy, q_ok, now=sess)
check(iss["applied"] == 1, "a stale SPY does not drag the previous session back a day")
# an 11:10 split Yahoo has not applied: ours -9%, TradingView's ~0 -> held back
s1110 = {"AAA": dict(q_ok["AAA"], q_open=45.4, q_high=45.6, q_low=45.2, q_close=45.5, q_change=0.0)}
_, i1110 = sd.apply_live_bars(fr_live, s1110, now=sess)
check(i1110["applied"] == 0, "an 11:10 split is not spliced in as a -9% day")
# a name WITHOUT a usable quote loses today's partial Yahoo bar — never a frozen price
partial = {"AAA": pd.concat([fr_live["AAA"], pd.DataFrame({"Open": 50.0, "High": 50.2, "Low": 49.9, "Close": 50.1,
                                                            "Volume": 1e5}, index=[pd.Timestamp("2026-07-15")])])}
o2, inf2 = sd.apply_live_bars(partial, {}, now=sess)
check(o2["AAA"].index[-1] == pd.Timestamp("2026-07-14"), "a frozen partial bar is dropped: last real close stands")
_, inf3 = sd.apply_live_bars(fr_live, {"AAA": dict(q_ok["AAA"], q_mode="delayed_streaming")}, now=sess)
check(inf3["delayed_min"] is None, "an unrecognised delay mode is 'unknown', not 0 and not a crash")
check(inf3["price_time"] is None, "unknown delay -> unknown price time (the send time is not the price time)")
check(sd._delay_minutes("streaming") == 0 and sd._delay_minutes("delayed_streaming_900") == 15,
      "delay parse")
_, info5 = sd.apply_live_bars(fr_live, q_ok, now=datetime(2026, 7, 15, 22, 0, tzinfo=timezone.utc))
check(info5["applied"] == 0, "after the session the Yahoo close is used, not the quote")

# a NaN in the evidence file reads as absent and still serialises
bad = {"backtests": {"X": {"excess": float("nan"), "t": 1.0, "max_dd": -0.1, "hit": 0.5,
                           "subperiods": [0.1, float("nan"), 0.0, 0.2]}}}
e = sd.evidence({"backtest": "X", "note": "n"}, bad)
check(e["excess"] is None and e["subperiods"][1] is None, "NaN evidence -> None")
json.dumps(e, allow_nan=False)

# shareholder yield: one part unknown -> unknown (TradingView reports 0 for none)
fund2 = dict(fund)
fund2["UP"] = dict(fund["UP"], div_yield=0.02, buyback_yield=None)
fund2["WILD"] = dict(fund["WILD"], div_yield=0.0, buyback_yield=0.01)
df2, _, _, _ = sd.compute(fund2, frames)
check(np.isnan(df2.at["UP", "shareholder_yield"]), "dividend known, buyback unknown -> shareholder yield absent")
check(abs(df2.at["WILD", "shareholder_yield"] - 0.01) < 1e-12, "explicit zeros add up")

# a loss ranks as EXPENSIVE in the value composite, it does not drop out
v = {s: fund_rec(s, mcap=1e9, ev=1e9, ebit=e, net_income=ni, revenue=1e9, ocf=1e8, pb=1.0, total_equity=1e9,
                 div_yield=0.0, buyback_yield=0.0)
     # DOWN matches UP on every ratio but E/P, so only the loss can rank it last
     for s, e, ni in (("UP", 1e8, 1e8), ("DOWN", 1e8, -5e8), ("CALM", 1e8, 1e8), ("WILD", 1e8, 1e8))}
df3, _, _, _ = sd.compute(v, frames)
check(df3.at["DOWN", "value_n"] == 6, "a loss keeps its E/P term (negative), it is not dropped")
# a negative book ranks as EXPENSIVE too (TradingView gives no P/B for it: B/P = equity / market cap)
v2 = dict(v, DOWN=dict(v["DOWN"], net_income=1e8, total_equity=-4e8, pb=None))
df4, _, _, _ = sd.compute(v2, frames)
check(df4.at["DOWN", "value_n"] == 6 and df4.at["DOWN", "value_score"] < df4.at["UP", "value_score"],
      f"negative equity keeps a (negative) B/P term and scores dearer: {df4.at['DOWN', 'value_score']}")
check(df3["value_score"]["DOWN"] < df3["value_score"].drop("DOWN").min(), f"the loss-maker is the most expensive: {df3['value_score'].to_dict()}")

# cache clock: DST-correct close, and intraday fetches expire
from datetime import datetime, timezone
jan_1530_est = datetime(2027, 1, 13, 20, 30, tzinfo=timezone.utc)  # 15:30 EST, Wednesday
check(sd._last_close_utc(jan_1530_est).day == 12, "15:30 EST is before the close (EST, not a fixed UTC-4)")
check(sd.in_session(jan_1530_est), "15:30 EST is in session")
jul_1000 = datetime(2026, 7, 15, 14, 0, tzinfo=timezone.utc)  # 10:00 EDT
check(sd.is_fresh(jul_1000.timestamp() - 60, jul_1000), "a fetch a minute ago is fresh mid-session")
later = datetime(2026, 7, 15, 19, 30, tzinfo=timezone.utc)  # 15:30 EDT
check(sd.is_fresh(jul_1000.timestamp(), later),
      "history fetched this morning is current all session (today's bar comes from the quote)")
check(not sd.is_fresh(datetime(2026, 7, 14, 19, 0, tzinfo=timezone.utc).timestamp(), later),
      "history fetched before yesterday's close is stale")
evening = datetime(2026, 7, 15, 22, 0, tzinfo=timezone.utc)  # 18:00 EDT
check(sd.is_fresh(datetime(2026, 7, 15, 20, 30, tzinfo=timezone.utc).timestamp(), evening),
      "a post-close fetch is fresh for the evening")

# evidence: every backtested strategy's column exists in the exported file
ev_doc = sd.load_evidence()
check(bool(ev_doc.get("backtests")), "screener_evidence.json present and parsed")
for st in sd.STRATEGIES:
    e = sd.evidence(st, ev_doc)
    if st.get("backtest"):
        check(e["tested"] and e["excess"] is not None and len(e["subperiods"]) == 4,
              f"{st['id']}: evidence found for backtest {st['backtest']!r}")
    else:
        check(not e["tested"] and e["note"], f"{st['id']}: untested strategies say so")
check(not sd.evidence({"backtest": "nope", "note": "n"}, ev_doc)["tested"], "unknown column -> untested")
check(not sd.evidence({"backtest": "x", "note": "n"}, {})["tested"], "missing file -> untested, not zeros")

# the clock the cache trusts: a Saturday maps back to Friday's close
from datetime import datetime, timezone
sat = datetime(2026, 10, 17, 18, 0, tzinfo=timezone.utc)
lc = sd._last_close_utc(sat)
check(lc.weekday() == 4 and lc < sat, f"last close before a Saturday is Friday's: {lc}")
mon_morning = datetime(2026, 10, 19, 13, 0, tzinfo=timezone.utc)  # 09:00 ET
check(sd._last_close_utc(mon_morning).weekday() == 4, "Monday pre-open still trusts Friday's close")

# load_prices through a download, with the scan's clock passed in: the
# download loop once rebound `now` to a float timestamp, so the stale count
# after it crashed every scan that fetched anything ('float' object has no
# attribute 'astimezone') — the first scan after every close.
import tempfile
import yfinance as yf
import yfinance_data  # noqa: F401 — it wraps yf.download in its gate on import; patch after
_real_download = yf.download
def _fake_download(tickers, **kw):
    idx = pd.date_range("2026-05-01", periods=40, freq="B")  # _ticker_frame wants >= 30 closes
    one = pd.DataFrame({"Open": 10.0, "High": 11.0, "Low": 9.0, "Close": 10.5, "Volume": 1e6,
                        "Dividends": 0.0, "Stock Splits": 0.0}, index=idx)
    return pd.concat({t: one for t in tickers}, axis=1)
_prior_cache_dir = os.environ.get("FINTERM_CACHE_DIR")
with tempfile.TemporaryDirectory() as tmp:
    os.environ["FINTERM_CACHE_DIR"] = tmp
    yf.download = _fake_download
    try:
        got, oldest, stale = sd.load_prices(["AAA", "BBB"], now=datetime.now(timezone.utc))
        check(set(got) == {"AAA", "BBB", "SPY"} and stale == [] and oldest > 0,
              f"a downloading load_prices returns fresh frames: {sorted(got)} stale={stale}")
        # a cache from before the splits were kept is read again; when that fails it is served, and said to be old
        old_ = sd._read_cache(sd._cache_path())
        old_["frames"]["AAA"] = old_["frames"]["AAA"].drop(columns="Stock Splits")
        with open(sd._cache_path(), "wb") as fh_:
            sd.pickle.dump(old_, fh_)
        asked = []
        def _refused(tickers, **kw):
            asked.append(list(tickers))
            raise OSError("429")
        yf.download = _refused
        got, _, stale = sd.load_prices(["AAA", "BBB"], now=datetime.now(timezone.utc))
        check(asked == [["AAA"]] and "AAA" in got and stale == ["AAA"], f"a frame without splits: {asked} stale={stale}")
    except Exception as e:
        check(False, f"load_prices with a download and a clock raised {type(e).__name__}: {e}")
    finally:
        yf.download = _real_download
        if _prior_cache_dir is None:
            os.environ.pop("FINTERM_CACHE_DIR", None)
        else:
            os.environ["FINTERM_CACHE_DIR"] = _prior_cache_dir

if failures:
    print(f"{len(failures)} failure(s)")
    sys.exit(1)
print("screener: all checks passed")
