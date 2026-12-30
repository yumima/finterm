"""ALGO › LEARN labs (vectorbt_provider.py lab / lab_catalog), offline on seeded prices.

The catalogue is complete (questions, distinct choices, library strategies). Each lab's answer
follows from its own numbers by the bucket the question states. Costs: what they took = gross
minus net, and no costs take nothing. Look-ahead: the honest run IS run_backtest's. Random: a
random strategy holds exactly the real one's lengths, and the run repeats (seeded). Hold-out: the
in-sample winner is the best in sample, whatever rules the request carries. Factor: planted
momentum is found (t >= 2, the top group ahead) and the answer follows t. Checklist: six checks,
counted right, other markets from the request.
"""

import json
import math
import os
import sys

try:
    import numpy as np
    import pandas  # noqa: F401
except ImportError as e:  # the CI's plain Python: no engine to test
    print(f'SKIP: {e}')
    sys.exit(77)

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.normpath(os.path.join(HERE, '..', '..', 'scripts'))
BT = os.path.join(SCRIPTS, 'Analytics', 'backtesting')
for p in (BT, os.path.join(BT, 'vectorbt'), os.path.join(BT, 'tests'), SCRIPTS):
    if p not in sys.path:
        sys.path.insert(0, p)

import vectorbt_provider as VP  # noqa: E402
import vbt_lab as LAB  # noqa: E402

FAILURES = []


def check(ok, what):
    if not ok:
        FAILURES.append(what)


def candles(seed, n=900, drift=0.0004):
    rng = np.random.default_rng(seed)
    t = np.arange(n)
    close = 100 * np.exp(np.cumsum(rng.normal(drift, 0.011, n))) * (1 + 0.06 * np.sin(t / 35))
    opn = close * (1 + rng.normal(0, 0.004, n))
    hi = np.maximum(opn, close) * 1.003
    lo = np.minimum(opn, close) * 0.997
    rows, d = [], 0
    while len(rows) < n:
        ts = 1420070400 + d * 86400  # 2015-01-01
        if ((ts // 86400) + 3) % 7 < 5:
            i = len(rows)
            rows.append({'t': ts, 'o': opn[i], 'h': hi[i], 'l': lo[i], 'c': close[i], 'v': 1e6})
        d += 1
    return rows


LIB = {s['id']: s for s in json.load(open(os.path.join(SCRIPTS, '..', 'resources', 'algo',
                                                        'strategy_library.json')))['strategies']}


def rules(sid):
    s = LIB[sid]
    return {k: s[k] for k in ('entry', 'exit', 'entryLogic', 'exitLogic')}


BARS = {'TEST': candles(3), 'AAA': candles(4), 'BBB': candles(5, drift=-0.0004)}


def req(lab, sid='macd-cross', **kw):
    r = {'symbols': ['TEST'], 'startDate': '2015-01-01', 'endDate': '2019-01-01', 'initialCapital': 100000,
         'commission': 0.001, 'slippage': 0.0005, 'brokerCandles': {'TEST': BARS['TEST']},
         'strategy': {'type': 'rules', 'params': {'rules': rules(sid)}}, 'lab': lab}
    r.update(kw)
    return r


def lab(lab_id, **kw):
    out = VP.dispatch('lab', json.loads(json.dumps(req(lab_id, **kw))))
    check(out.get('success'), f'{lab_id} failed: {str(out)[:300]}')
    return out.get('data', {})


def val(d, label):
    for v in d.get('values', []):
        if v['label'] == label:
            return v['value']
    FAILURES.append(f'{d.get("lab")}: no value {label!r}')
    return math.nan


# ── catalogue ────────────────────────────────────────────────────────────────
cat = VP.dispatch('lab_catalog', {})
labs = cat['data']['labs']
check([c['id'] for c in labs] == ['costs', 'lookahead', 'random', 'holdout', 'factor', 'checklist'], 'lab ids / order')
for c in labs:
    check(set(c.get('inputs', [])) <= {'strategy', 'symbol', 'years', 'costs', 'others'} and c.get('inputs'),
          f'{c["id"]}: inputs {c.get("inputs")}')
    check(('strategy' in c['inputs']) == (c['strategy'] is not None or c['id'] == 'checklist'),
          f'{c["id"]}: a strategy input without a strategy, or the reverse')
    if c['id'] != 'checklist':
        ids = [x['id'] for x in c['choices']]
        check(c['question'] and len(ids) >= 3 and len(set(ids)) == len(ids), f'{c["id"]}: question / choices')
    check(c['strategy'] is None or c['strategy'] in LIB, f'{c["id"]}: strategy {c["strategy"]} not in the library')
    check(c['title'] and c['goal'], f'{c["id"]}: title / goal')

# ── costs ────────────────────────────────────────────────────────────────────
d = lab('costs')
before, after, paid = val(d, 'Return before costs'), val(d, 'Return after costs'), val(d, 'Paid in costs')
check(before > after and paid > 0, f'costs: before {before} after {after} paid {paid}')
check(abs((before - after) / 100 * 100000 - paid) < 0.01, 'costs: paid != (before - after) x capital')
share = val(d, 'Share of the profit taken')
if before > 0:
    want = 'small' if share < 10 else ('medium' if share <= 50 else 'large')
    check(d['answer'] == want, f'costs: answer {d["answer"]} for a share of {share}%')
free = lab('costs', commission=0.0, slippage=0.0)
check(abs(val(free, 'Paid in costs')) < 1e-9, 'costs: no costs still paid something')

# ── look-ahead ───────────────────────────────────────────────────────────────
d = lab('lookahead')
run = VP.dispatch('run_backtest', json.loads(json.dumps(req('lookahead'))))
eq = [p['equity'] for p in run['data']['equity']]
own = LAB._stats(np.array(eq), float(run['data']['periodsPerYear']))
check(abs(val(d, 'Honest: return a year') - own['cagr'] * 100) < 1e-6, 'lookahead: honest run is not run_backtest')
diff = val(d, 'Difference a year')
want = 'same' if abs(diff) <= 2 else ('worse' if diff < 0 else ('better' if diff <= 10 else 'far'))
check(d['answer'] == want, f'lookahead: answer {d["answer"]} for {diff} points')
check(abs(val(d, 'With a one-bar peek') - val(d, 'Honest: return a year')) > 1e-9, 'lookahead: the peek changed nothing')

# warmupHistory reaches the labs (one loader): the period starts at the start date, warmed
d = lab('costs', startDate='2016-01-04', warmupHistory=True)
xs = d.get('chart', {}).get('series', [{}])[0].get('x', [])
check(xs[:1] == ['2016-01-04'], f'warm lab starts {xs[:1]}')

# ── random ───────────────────────────────────────────────────────────────────
rng = np.random.default_rng(1)
lengths = [5, 17, 3, 40, 9]
for _ in range(50):
    e, x = LAB.random_signals(400, lengths, 30, rng)
    ent = np.flatnonzero(e[:, 0]) + 1          # fill bars
    ext = np.flatnonzero(x[:, 0]) + 1
    check(len(ent) == len(lengths) and ent.min() >= 30 and ext.max() < 400, 'random_signals: placement')
    check(sorted((ext - ent).tolist()) == sorted(lengths), f'random_signals: lengths {sorted(ext - ent)}')
    check(all(ent[i + 1] > ext[i] for i in range(len(ent) - 1)), 'random_signals: trades overlap')
check(LAB.random_signals(50, [30, 30], 1, rng) is None, 'random_signals: trades that cannot fit')
e, x = LAB.random_signals(100, [0, 4], 10, rng)  # a trade stopped on its entry bar is held one bar
ent, ext = np.flatnonzero(e[:, 0]) + 1, np.flatnonzero(x[:, 0]) + 1
check(len(ent) == 2 and sorted((ext - ent).tolist()) == [1, 4], f'random_signals: a 0-bar trade ({ext - ent})')
d = lab('random', sid='bb-bounce')
again = lab('random', sid='bb-bounce')
check(d.get('values') == again.get('values'), 'random: not repeatable (seeded)')
beats = val(d, 'Beats')
want = 'top' if beats >= 95 else ('above' if beats >= 50 else 'below')
check(d['answer'] == want, f'random: answer {d["answer"]} for beating {beats}%')
ys = d['chart']['series'][0]['y']
check(len(ys) == LAB.RANDOM_RUNS and ys == sorted(ys), 'random: chart is not the sorted runs')

# ── hold-out ─────────────────────────────────────────────────────────────────
d = lab('holdout')
pairs = sum(1 for f in range(5, 55, 5) for s in range(20, 220, 20) if f < s)
check(val(d, 'Pairs tried') == pairs, 'holdout: pair count')
rows = d['table']['rows']
check(rows[0][2] == max(r[2] for r in rows), 'holdout: the winner is not the best in sample')
place = rows[0][4]
where = (place - 1) / max(1, pairs - 1)
want = 'top' if where <= 0.25 else ('middle' if where <= 0.75 else 'bottom')
check(d['answer'] == want, f'holdout: answer {d["answer"]} for place {place}')
# every pair is warm at the start, whatever rules the request carries (LEARN sends its first lesson's).
# Injected candles come whole; here they are cut at the start the engine asks for, as the price store does.
load_data, warmed = LAB.E.load_data, []


def load_from_start(spec, r, **kw):
    t0 = pandas.Timestamp(spec.start).timestamp()
    bars = [b for b in BARS['TEST'] if b['t'] >= t0]
    warmed.append(sum(1 for b in bars if b['t'] < pandas.Timestamp('2016-01-04').timestamp()))
    return load_data(spec, dict(r, brokerCandles={'TEST': bars}), **kw)


LAB.E.load_data = load_from_start
try:
    short, long = (lab('holdout', sid=s, startDate='2016-01-04', warmupHistory=True)
                   for s in ('macd-cross', 'golden-cross'))
finally:
    LAB.E.load_data = load_data
check(len(warmed) == 2 and min(warmed) >= 200, f'holdout: bars loaded before the start {warmed}, SMA(200) needs 200')
for k in ('values', 'table', 'answer'):
    check(short.get(k) == long.get(k), f'holdout: {k} depends on the rules sent: {short.get(k)} / {long.get(k)}')

# ── factor ───────────────────────────────────────────────────────────────────
import tempfile  # noqa: E402
from datetime import date  # noqa: E402
from pathlib import Path  # noqa: E402

import pandas as pd  # noqa: E402
from base.price_store import PriceStore  # noqa: E402
from helpers import FakeYahoo, yahoo_layout  # noqa: E402

with tempfile.TemporaryDirectory() as tmp:
    today = date(2026, 6, 30)
    days = pd.bdate_range(end=pd.Timestamp(today), periods=1700)
    frng = np.random.default_rng(11)
    frames = {}
    for i in range(20):  # each stock keeps its own drift: past winners keep winning (momentum is real here)
        c = np.exp(np.cumsum(frng.normal(-0.0012 + 0.00012 * i, 0.012, len(days)))) * 50
        frames[f'S{i}'] = yahoo_layout(pd.DataFrame({'Open': c, 'High': c * 1.01, 'Low': c * 0.99, 'Close': c,
                                                     'Volume': 1e6}, index=days))
    fake = FakeYahoo(frames, today=str(today))
    store = PriceStore(root=Path(tmp), fetcher=fake, offline=False, clock=fake.clock)
    freq = {'startDate': '2021-06-30', 'endDate': '2026-06-30', 'factorSymbols': list(frames)}
    d = LAB._lab_factor(freq, store, today)
    t = val(dict(d, lab='factor'), 'IC t-statistic')
    want = 'noise' if abs(t) < 2 else ('works' if t > 0 else 'reversed')
    check(d['answer'] == want, f'factor: answer {d["answer"]} for t {t}')
    check(t >= 2, f'factor: planted momentum not found (t {t})')
    rows = d['table']['rows']
    check(len(rows) == 5 and float(rows[-1][2].rstrip('%')) > float(rows[0][2].rstrip('%')),
          f'factor: top group not ahead {rows}')
    check(val(dict(d, lab='factor'), 'Stocks ranked') == 20, 'factor: names')
    check('today' in d['explain'], 'factor: no survivorship note')

# ── checklist ────────────────────────────────────────────────────────────────
d = lab('checklist', sid='trend-pullback', otherSymbols=['AAA', 'BBB'],
        brokerCandles={'TEST': BARS['TEST'], 'AAA': BARS['AAA'], 'BBB': BARS['BBB']})
items = d.get('checklist', [])
check(len(items) == 6, f'checklist: {len(items)} items')
n_pass = sum(1 for c in items if c['passed'])
check(val(d, 'Checks passed') == f'{n_pass} of 6', 'checklist: count')
markets = items[-1]['detail'] if items else ''
check('AAA' in markets and 'BBB' in markets and 'SPY' not in markets, f'checklist: other markets {markets}')

check(LAB.other_markets({'otherSymbols': []}, 'SPY') == ['QQQ', 'IWM', 'DIA', 'EFA'], 'blank other markets: no default')
check(LAB.other_markets({'otherSymbols': ['spy', ' aaa ', '']}, 'SPY') == ['AAA'], 'other markets: cleaning')

# ── intraday: a lab's dates keep the bar's time ──────────────────────────────
hourly, t = [], 1735828200  # 2025-01-02 14:30 UTC
hrng = np.random.default_rng(9)
px = 100.0
while len(hourly) < 1400:
    if ((t // 86400) + 3) % 7 < 5 and 14 * 3600 + 1800 <= t % 86400 <= 20 * 3600 + 1800:
        px *= float(np.exp(hrng.normal(0, 0.004)))
        hourly.append({'t': t, 'o': px, 'h': px * 1.002, 'l': px * 0.998, 'c': px, 'v': 1e5})
    t += 3600
d = lab('costs', interval='1h', symbols=['HR'], brokerCandles={'HR': hourly}, startDate='2025-01-01',
        endDate='2026-01-01')
xs = d.get('chart', {}).get('series', [{}])[0].get('x', [])
check(len(xs) > 100 and len(set(xs)) == len(xs) and ':' in xs[1], f'intraday dates collapse: {xs[:3]}')

# ── refusals ─────────────────────────────────────────────────────────────────
out = VP.dispatch('lab', dict(req('nope')))
check(not out.get('success') and 'Unknown lab' in json.dumps(out), 'unknown lab not refused')
out = VP.dispatch('lab', dict(req('costs'), strategy={'type': 'sma_crossover', 'params': {}}))
check(not out.get('success') and 'rule set' in json.dumps(out), 'catalogue strategy not refused')

if FAILURES:
    print('FAIL:\n  ' + '\n  '.join(FAILURES))
    sys.exit(1)
print('OK: 6 labs: answers follow their numbers, the honest run is the backtest, random strategies hold the '
      'same lengths, the checklist counts')
