#!/usr/bin/env python3
"""The ALGO rule engine (scripts/Analytics/backtesting/base/rules.py) against independent
references, on ten years of frozen SPY bars.

1. Every indicator: against the `ta` package where the definitions agree (exact, or after the
   smoothing seeds have converged), else against a slow per-bar loop written from the textbook
   definition. Warm-up bars must be NaN (no invented values), and no value may depend on a
   later bar (the series computed on a truncated history equals the full one's prefix).
2. Operators: crosses, rising / falling, within, between, AND / OR, NaN is False.
3. The contract with the builder: algo_indicators() in AlgoTradingTypes.h lists exactly the
   engine's ids, parameters, defaults and fields.

Runs in the app's venv-numpy2 (ta, pandas); exit 77 = skipped without them.
"""
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BT = ROOT / "scripts" / "Analytics" / "backtesting"
sys.path.insert(0, str(BT))

try:
    import numpy as np
    import pandas as pd
    import ta  # noqa: F401
except ImportError as e:
    print(f"SKIP: {e}")
    sys.exit(77)

from base import rules as R  # noqa: E402

FAILS = []


def check(cond, msg):
    if not cond:
        FAILS.append(msg)


def close_after(name, ours, ref, start, rtol=1e-9, atol=1e-9):
    ours = np.asarray(ours, dtype=float)[start:]
    ref = np.asarray(ref, dtype=float)[start:]
    both = np.isfinite(ours) & np.isfinite(ref)
    check(both.sum() > 100, f"{name}: too few comparable bars ({both.sum()})")
    if both.any():
        err = np.max(np.abs(ours[both] - ref[both]) - (atol + rtol * np.abs(ref[both])))
        check(err <= 0, f"{name}: off by {err + atol:.3g} beyond tolerance")
    check(np.array_equal(np.isfinite(ours), np.isfinite(ref)) or (np.isfinite(ours) | ~np.isfinite(ref)).all(),
          f"{name}: NaN where the reference has a value")


df = pd.read_csv(BT / "tests" / "fixtures" / "SPY_1d.csv")
df.columns = [c.lower() for c in df.columns]
o, h, l, c, v = (df[k].to_numpy(float) for k in ("open", "high", "low", "close", "volume"))
H, L, C, V = df["high"], df["low"], df["close"], df["volume"]
n = len(c)
cache = R._Cache(R._Bars(df))


def ours(ind, field="value", **p):
    return cache.series(ind, p, field)


# ── 1a. against ta ────────────────────────────────────────────────────────────
from ta.trend import SMAIndicator, WMAIndicator, MACD, CCIIndicator, AroonIndicator, IchimokuIndicator  # noqa: E402
from ta.momentum import RSIIndicator, StochasticOscillator, WilliamsRIndicator, ROCIndicator  # noqa: E402
from ta.volatility import BollingerBands, DonchianChannel, AverageTrueRange, KeltnerChannel  # noqa: E402
from ta.volume import ChaikinMoneyFlowIndicator, MFIIndicator  # noqa: E402

close_after("SMA", ours("SMA", period=20), SMAIndicator(C, 20).sma_indicator(), 0)
close_after("WMA", ours("WMA", period=20), WMAIndicator(C, 20).wma(), 0)
close_after("RSI", ours("RSI", period=14), RSIIndicator(C, 14).rsi(), 300, rtol=1e-6, atol=1e-6)
m = MACD(C, 26, 12, 9)
close_after("MACD.line", ours("MACD", "line", fast=12, slow=26, signal=9), m.macd(), 300, rtol=1e-6, atol=1e-6)
close_after("MACD.signal_line", ours("MACD", "signal_line", fast=12, slow=26, signal=9), m.macd_signal(), 300,
            rtol=1e-6, atol=1e-6)
close_after("MACD.histogram", ours("MACD", "histogram", fast=12, slow=26, signal=9), m.macd_diff(), 300,
            rtol=1e-6, atol=1e-6)
st = StochasticOscillator(H, L, C, 14, 3)
close_after("STOCHASTIC.k", ours("STOCHASTIC", "k", k_period=14, d_period=3), st.stoch(), 0)
close_after("STOCHASTIC.d", ours("STOCHASTIC", "d", k_period=14, d_period=3), st.stoch_signal(), 0)
close_after("CCI", ours("CCI", period=20), CCIIndicator(H, L, C, 20).cci(), 0, rtol=1e-7)
close_after("WILLIAMS_R", ours("WILLIAMS_R", period=14), WilliamsRIndicator(H, L, C, 14).williams_r(), 0)
close_after("ROC", ours("ROC", period=12), ROCIndicator(C, 12).roc(), 0)
close_after("ATR", ours("ATR", period=14), AverageTrueRange(H, L, C, 14).average_true_range(), 300,
            rtol=1e-6, atol=1e-6)
bb = BollingerBands(C, 20, 2)
for f, ref in (("upper", bb.bollinger_hband()), ("middle", bb.bollinger_mavg()), ("lower", bb.bollinger_lband()),
               ("width", bb.bollinger_wband() / 100.0), ("pct_b", bb.bollinger_pband())):
    close_after(f"BOLLINGER.{f}", ours("BOLLINGER", f, period=20, std_dev=2), ref, 0, rtol=1e-7)
dc = DonchianChannel(H, L, C, 20)
close_after("DONCHIAN.upper", ours("DONCHIAN", "upper", period=20), dc.donchian_channel_hband(), 0)
close_after("DONCHIAN.lower", ours("DONCHIAN", "lower", period=20), dc.donchian_channel_lband(), 0)
kc = KeltnerChannel(H, L, C, 20, 20, original_version=False, multiplier=2)
close_after("KELTNER.middle", ours("KELTNER", "middle", period=20, multiplier=2), kc.keltner_channel_mband(), 300,
            rtol=1e-6, atol=1e-6)
close_after("CMF", ours("CMF", period=20), ChaikinMoneyFlowIndicator(H, L, C, V, 20).chaikin_money_flow(), 0,
            rtol=1e-7)
# ta counts bar 0 (no previous price, so no flow) inside the first window: its first value is one
# bar early. Ours starts when 14 price changes exist.
close_after("MFI", ours("MFI", period=14), MFIIndicator(H, L, C, V, 14).money_flow_index(), 14, rtol=1e-7,
            atol=1e-7)
ar = AroonIndicator(H, L, 25)
close_after("AROON.up", ours("AROON", "up", period=25), ar.aroon_up(), 0)
close_after("AROON.down", ours("AROON", "down", period=25), ar.aroon_down(), 0)
ich = IchimokuIndicator(H, L, 9, 26, 52, visual=False)
close_after("ICHIMOKU.tenkan_sen", ours("ICHIMOKU", "tenkan_sen", tenkan=9, kijun=26, senkou=52),
            ich.ichimoku_conversion_line(), 0)
close_after("ICHIMOKU.kijun_sen", ours("ICHIMOKU", "kijun_sen", tenkan=9, kijun=26, senkou=52),
            ich.ichimoku_base_line(), 0)
close_after("ICHIMOKU.senkou_a", ours("ICHIMOKU", "senkou_a", tenkan=9, kijun=26, senkou=52),
            ich.ichimoku_a().shift(26), 0)
# ta fills senkou B from partial windows (before 52 bars); ours waits for the whole window.
close_after("ICHIMOKU.senkou_b", ours("ICHIMOKU", "senkou_b", tenkan=9, kijun=26, senkou=52),
            ich.ichimoku_b().shift(26), 51 + 26)


# ── 1b. against textbook loops (definitions ta does not share) ─────────────────
def loop_ema(x, k):
    out = [math.nan] * len(x)
    i0 = next(i for i, y in enumerate(x) if not math.isnan(y))
    if i0 + k > len(x):
        return np.array(out)
    e = sum(x[i0:i0 + k]) / k
    out[i0 + k - 1] = e
    a = 2.0 / (k + 1)
    for i in range(i0 + k, len(x)):
        e = a * x[i] + (1 - a) * e
        out[i] = e
    return np.array(out)


e20 = loop_ema(list(c), 20)
close_after("EMA", ours("EMA", period=20), e20, 0, rtol=1e-9)
e2 = loop_ema(list(e20), 20)
close_after("DEMA", ours("DEMA", period=20), 2 * e20 - e2, 0, rtol=1e-9)
close_after("TEMA", ours("TEMA", period=20), 3 * e20 - 3 * e2 + loop_ema(list(e2), 20), 0, rtol=1e-9)


def loop_wilder(x, k):
    out = [math.nan] * len(x)
    i0 = next(i for i, y in enumerate(x) if not math.isnan(y))
    s = sum(x[i0:i0 + k]) / k
    out[i0 + k - 1] = s
    for i in range(i0 + k, len(x)):
        s = s + (x[i] - s) / k
        out[i] = s
    return out


tr = [h[0] - l[0]] + [max(h[i] - l[i], abs(h[i] - c[i - 1]), abs(l[i] - c[i - 1])) for i in range(1, n)]
pdm, mdm = [math.nan], [math.nan]
for i in range(1, n):
    up, dn = h[i] - h[i - 1], l[i - 1] - l[i]
    pdm.append(up if up > dn and up > 0 else 0.0)
    mdm.append(dn if dn > up and dn > 0 else 0.0)
str_, sp, sm = loop_wilder([math.nan] + tr[1:], 14), loop_wilder(pdm, 14), loop_wilder(mdm, 14)
pdi = [100 * a / b if b else math.nan for a, b in zip(sp, str_)]
mdi = [100 * a / b if b else math.nan for a, b in zip(sm, str_)]
dx = [100 * abs(a - b) / (a + b) if (a + b) else math.nan for a, b in zip(pdi, mdi)]
close_after("ADX.plus_di", ours("ADX", "plus_di", period=14), pdi, 0, rtol=1e-9)
close_after("ADX.minus_di", ours("ADX", "minus_di", period=14), mdi, 0, rtol=1e-9)
close_after("ADX", ours("ADX", period=14), loop_wilder(dx, 14), 0, rtol=1e-9)

# SuperTrend (TradingView's definition: hl2 -/+ m·ATR, bands ratchet while price holds them).
atr10 = loop_wilder(tr, 10)
st_v, st_d = [math.nan] * n, [math.nan] * n
up = dn = None
trend = 1
for i in range(n):
    if math.isnan(atr10[i]):
        continue
    u, d = (h[i] + l[i]) / 2 - 3 * atr10[i], (h[i] + l[i]) / 2 + 3 * atr10[i]
    if up is not None:
        if c[i - 1] > up:
            u = max(u, up)
        if c[i - 1] < dn:
            d = min(d, dn)
        if trend == -1 and c[i] > dn:
            trend = 1
        elif trend == 1 and c[i] < up:
            trend = -1
    up, dn = u, d
    st_v[i], st_d[i] = (up if trend == 1 else dn), trend
close_after("SUPERTREND", ours("SUPERTREND", period=10, multiplier=3), st_v, 0, rtol=1e-9)
close_after("SUPERTREND.direction", ours("SUPERTREND", "direction", period=10, multiplier=3), st_d, 0)
check(set(np.unique(st_d[100:])) == {1, -1}, "SUPERTREND: the trend never flipped on ten years of SPY")

obv = [0.0]
for i in range(1, n):
    obv.append(obv[-1] + (v[i] if c[i] > c[i - 1] else -v[i] if c[i] < c[i - 1] else 0.0))
close_after("OBV", ours("OBV"), obv, 0)
tp = (h + l + c) / 3
vw = np.full(n, np.nan)
for i in range(19, n):
    vw[i] = (tp[i - 19:i + 1] * v[i - 19:i + 1]).sum() / v[i - 19:i + 1].sum()
close_after("VWAP", ours("VWAP"), vw, 19, rtol=1e-9)
# Same value on a bar whatever bar the history starts on (a scan loads less than a backtest).
late = R._Cache(R._Bars(df.iloc[700:]))
close_after("VWAP (history from bar 700)", late.series("VWAP", {}, "value"), vw[700:], 19, rtol=1e-9)

# ── 1b'. a scan reads what a long backtest reads ─────────────────────────────
# The scanner loads bars_to_load(need) bars, not ten years: EMA, RSI, ADX… remember their start,
# so that window must be long enough for the start to have faded from the last bar's value.
sys.path.insert(0, str(BT.parent.parent / "algo_trading"))
import scanner_engine as SCAN  # noqa: E402
for ind, field, p in (("EMA", "value", {"period": 200}), ("RSI", "value", {"period": 14}),
                      ("ADX", "value", {"period": 14}), ("MACD", "signal_line", {}), ("ATR", "value", {"period": 14}),
                      ("KELTNER", "upper", {}), ("TEMA", "value", {"period": 50}), ("SUPERTREND", "value", {})):
    rule = {"entry": [{"indicator": ind, "params": p, "field": field, "operator": ">", "value": 0}]}
    load = SCAN.bars_to_load(R.warmup(rule) + 1)
    tail = R._Cache(R._Bars(df.iloc[-load:])).series(ind, p, field)[-1]
    full = cache.series(ind, p, field)[-1]
    check(abs(tail - full) <= 1e-6 * abs(full), f"scan window {load} bars: {ind}.{field} {tail} vs {full}")

# ── 1b''. the strategy library: every example is valid and trades ─────────────
import json  # noqa: E402
lib = json.loads((ROOT / "resources" / "algo" / "strategy_library.json").read_text(encoding="utf-8"))["strategies"]
check(len(lib) >= 30, f"strategy library has {len(lib)} examples")
check(len({t["id"] for t in lib}) == len(lib), "strategy library ids repeat")
seen_signals = {}
first_lesson = None
for t in lib:
    tag = f"library {t['id']}"
    check(t["timeframe"] in SCAN.TIMEFRAMES, f"{tag}: bars {t['timeframe']} not offered")
    check(len(t.get("note", "")) > 20 and t.get("name") and t.get("category"), f"{tag}: name, category and note")
    rs = {"entry": t["entry"], "exit": t["exit"], "entryLogic": t["entryLogic"], "exitLogic": t["exitLogic"]}
    try:
        R.validate(rs)
    except R.RulesError as e:
        check(False, f"{tag}: {e}")
        continue
    for k in ("stopLossPct", "trailingStopPct"):
        check(0 <= t[k] < 100, f"{tag}: {k}")
    if t["timeframe"] != "1d":
        continue  # the fixture is daily
    e, x = R.rule_signals(df, rs)
    check(e.sum() > 0 and (x.sum() > 0 or t["stopLossPct"] or t["takeProfitPct"] or t["trailingStopPct"]),
          f"{tag}: {int(e.sum())} buy / {int(x.sum())} sell signals on ten years of SPY")
    sig = (tuple(np.flatnonzero(e)), tuple(np.flatnonzero(x)))
    check(sig not in seen_signals, f"{tag}: the same signals as {seen_signals.get(sig)}")
    seen_signals[sig] = t["id"]
    if t.get("learn", {}).get("order") == 1:
        # LEARN opens on this one: it must buy within any year, or the first demo shows no trade
        first_lesson = t["id"]
        fewest = min(int(e[i:i + 252].sum()) for i in range(200, n - 252 + 1))
        check(fewest >= 3, f"{tag}: opens LEARN but gives {fewest} buy signals in its quietest 252 bars of SPY")
check(first_lesson, "strategy library: no daily example has learn.order 1")

# ── 1c. causal: a truncated history gives the same prefix ──────────────────────
cut = 1500
short = R._Cache(R._Bars(df.iloc[:cut]))
for ind, (_, ps, fields, _) in R.INDICATORS.items():
    for f in fields:
        full = cache.series(ind, {}, f)[:cut]
        part = short.series(ind, {}, f)
        same = np.allclose(full, part, rtol=1e-9, atol=1e-9, equal_nan=True)
        check(same, f"{ind}.{f}: the value at a bar changes when later bars are added (look-ahead)")
        # warm-up is NaN, never a filled value
        if ps:
            check(not np.isfinite(full[0]) or ind in ("SUPERTREND",), f"{ind}.{f}: bar 0 has a value in warm-up")

# ── 2. operators ──────────────────────────────────────────────────────────────
x = {"open": np.array([1, 2, 3, 2, 1, 2, 3, 4, 5, 4.]), "high": np.array([1, 2, 3, 2, 1, 2, 3, 4, 5, 4.]),
     "low": np.array([1, 2, 3, 2, 1, 2, 3, 4, 5, 4.]), "close": np.array([1, 2, 3, 2, 1, 2, 3, 4, 5, 4.]),
     "volume": np.ones(10)}
xc = R._Cache(R._Bars(x))


def cond(**k):
    base = {"indicator": "CLOSE", "field": "value"}
    base.update(k)
    return R.condition_series(base, xc).tolist()


check(cond(operator=">", value=2.5) == [False, False, True, False, False, False, True, True, True, True], "op >")
check(cond(operator="crosses_above", value=2.5) == [False, False, True, False, False, False, True, False, False,
                                                     False], "op crosses_above (first bar never)")
check(cond(operator="crosses_below", value=2.5) == [False, False, False, True, False, False, False, False, False,
                                                     False], "op crosses_below")
check(cond(operator="rising", lookback=3) == [False, False, True, False, False, False, True, True, True, False],
      "op rising over 3 bars")
check(cond(operator="falling", lookback=2) == [False, False, False, True, True, False, False, False, False, True],
      "op falling over 2 bars")
check(cond(operator="crossed_above_within", value=2.5, lookback=3) == [False, False, True, True, True, False, True,
                                                                       True, True, False], "op within 3 bars")
check(cond(operator="between", value=3, value2=2) == [False, True, True, True, False, True, True, False, False,
                                                       False], "op between (either order)")
sma3 = R.condition_series({"indicator": "CLOSE", "operator": ">", "compareMode": "indicator",
                           "compareIndicator": "SMA", "compareParams": {"period": 3}}, xc).tolist()
check(sma3[:2] == [False, False], "a comparison with a NaN (SMA warm-up) is False")
check(sma3 == [False, False, True, False, False, True, True, True, True, False], "op > indicator")
a = {"indicator": "CLOSE", "operator": ">", "value": 3.5}
b = {"indicator": "CLOSE", "operator": "<", "value": 1.5}
e_and, _ = R.rule_signals(x, {"entry": [a, b], "entryLogic": "AND"})
e_or, _ = R.rule_signals(x, {"entry": [a, b], "entryLogic": "OR"})
check(not e_and.any(), "AND of two exclusive conditions is never true")
check(e_or.tolist() == [True, False, False, False, True, False, False, True, True, True], "OR is either")
e_inline, _ = R.rule_signals(x, {"entry": [a, "OR", b]})
check(e_inline.tolist() == e_or.tolist(), "the old inline \"OR\" string still sets the logic")
for bad, why in (({"entry": []}, "no entry"),
                 ({"entry": [{"indicator": "NOPE"}]}, "unknown indicator"),
                 ({"entry": [{"indicator": "RSI", "field": "line"}]}, "unknown field"),
                 ({"entry": [{"indicator": "RSI", "params": {"length": 3}}]}, "unknown parameter"),
                 ({"entry": [{"indicator": "RSI", "params": {"period": 0}}]}, "period 0"),
                 ({"entry": [{"indicator": "RSI", "operator": "~"}]}, "unknown operator")):
    try:
        R.validate(bad)
        FAILS.append(f"validate accepted a rule set with {why}")
    except R.RulesError:
        pass
met, det = R.evaluate_last(x, [a, b], "OR")
check(met and det[0]["met"] and not det[1]["met"] and det[0]["computed_value"] == 4.0, "evaluate_last")

# ── 3. the builder's table (AlgoTradingTypes.h) is the engine's ────────────────
hdr = (ROOT / "src" / "services" / "algo_trading" / "AlgoTradingTypes.h").read_text()
body = hdr[hdr.index("algo_indicators()"):]
body = body[:body.index("};")]
body = re.sub(r"//[^\n]*", "", body[body.index("return {") + len("return {"):])


def top_level(text):
    """The {...} groups at brace depth 1 of `text`."""
    out, depth, start = [], 0, None
    for i, ch in enumerate(text):
        if ch == "{":
            depth += 1
            if depth == 1:
                start = i + 1
        elif ch == "}":
            if depth == 1:
                out.append(text[start:i])
            depth -= 1
    return out


cpp = {}
for entry in top_level(body):
    head = re.match(r'\s*"(\w+)",\s*"[^"]*",\s*"(\w+)",', entry)
    groups = top_level(entry)
    if not head or len(groups) != 2:
        FAILS.append(f"cannot read the C++ entry {entry.strip()[:60]!r}")
        continue
    params = [(p, float(d)) for p, d in re.findall(r'\{"(\w+)",\s*([\d.]+)\}', groups[0])]
    cpp[head.group(1)] = (head.group(2), params, re.findall(r'"(\w+)"', groups[1]))
eng = {k: (cat, [(p, float(d)) for p, d in ps], list(fs)) for k, (cat, ps, fs, _) in R.INDICATORS.items()}
check(set(cpp) == set(eng), f"indicator ids differ: C++ only {sorted(set(cpp) - set(eng))}, "
                            f"engine only {sorted(set(eng) - set(cpp))}")
for k in set(cpp) & set(eng):
    check(cpp[k] == eng[k], f"{k}: C++ {cpp[k]} != engine {eng[k]}")
# algo_param_is_whole (C++) calls a parameter fractional by name: exactly the float defaults here
frac = {p for _, ps, _, _ in R.INDICATORS.values() for p, d in ps if isinstance(d, float)}
check(frac == {"multiplier", "std_dev"}, f"fractional parameters {sorted(frac)}: update algo_param_is_whole")

if FAILS:
    print("FAIL:\n  " + "\n  ".join(FAILS))
    sys.exit(1)
print(f"ok: {len(R.INDICATORS)} indicators, operators, contract")
