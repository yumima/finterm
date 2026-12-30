"""Strategy Replay (vectorbt_provider.py replay): the bar-by-bar trace is the run itself.

Offline: seeded prices go in as brokerCandles. Checks that the replay's equity and trades ARE
run_backtest's; every condition's true/false follows from the two values it shows; the entry /
exit decisions are rule_signals' and combine the conditions by the set's logic; every signal fill
lands on the bar after the decision at that bar's open (next_open) with its cost; the position
is the running sum of fills; equity = cash + position x close on every bar. Plus describe()'s words
and the refusals (two symbols, a catalogue strategy).
"""

import json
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
for p in (BT, os.path.join(BT, 'vectorbt'), SCRIPTS):
    if p not in sys.path:
        sys.path.insert(0, p)

import vectorbt_provider as VP  # noqa: E402
from base import rules as R  # noqa: E402

FAILURES = []


def check(ok, what):
    if not ok:
        FAILURES.append(what)


def candles(n=700, seed=7):
    rng = np.random.default_rng(seed)
    t = np.arange(n)
    close = 100 * np.exp(np.cumsum(rng.normal(0.0003, 0.012, n))) * (1 + 0.08 * np.sin(t / 40))
    opn = close * (1 + rng.normal(0, 0.004, n))
    hi = np.maximum(opn, close) * (1 + np.abs(rng.normal(0, 0.004, n)))
    lo = np.minimum(opn, close) * (1 - np.abs(rng.normal(0, 0.004, n)))
    start = 1514851200  # 2018-01-02 00:00 UTC
    rows, d = [], 0
    while len(rows) < n:
        ts = start + d * 86400
        if ((ts // 86400) + 3) % 7 < 5:  # Mon..Fri (1970-01-01 was a Thursday)
            i = len(rows)
            rows.append({'t': ts, 'o': opn[i], 'h': hi[i], 'l': lo[i], 'c': close[i], 'v': 1e6})
        d += 1
    return rows


RULES = {
    'entry': [{'indicator': 'EMA', 'params': {'period': 10}, 'field': 'value', 'operator': 'crosses_above',
               'compareMode': 'indicator', 'compareIndicator': 'EMA', 'compareParams': {'period': 30},
               'compareField': 'value'},
              {'indicator': 'RSI', 'params': {'period': 14}, 'field': 'value', 'operator': '<', 'value': 70}],
    'entryLogic': 'AND',
    'exit': [{'indicator': 'EMA', 'params': {'period': 10}, 'field': 'value', 'operator': 'crosses_below',
              'compareMode': 'indicator', 'compareIndicator': 'EMA', 'compareParams': {'period': 30},
              'compareField': 'value'},
             {'indicator': 'RSI', 'params': {'period': 14}, 'field': 'value', 'operator': 'between',
              'value': 65, 'value2': 100}],
    'exitLogic': 'OR',
}

rows = candles()
REQ = {'symbols': ['TEST'], 'startDate': '2018-01-01', 'endDate': '2021-01-01', 'initialCapital': 100000,
       'commission': 0.001, 'slippage': 0.0005, 'brokerCandles': {'TEST': rows},
       'strategy': {'type': 'rules', 'params': {'rules': RULES}}}

rep = VP.dispatch('replay', json.loads(json.dumps(REQ)))
run = VP.dispatch('run_backtest', json.loads(json.dumps(REQ)))
check(rep.get('success'), f'replay failed: {rep}')
check(run.get('success'), f'run_backtest failed: {run}')
if FAILURES:
    print('FAIL:\n  ' + '\n  '.join(FAILURES))
    sys.exit(1)
r = rep['data']['replay']
n = len(r['dates'])
check(n > 500, f'replay has {n} bars')

# The replay IS the run.
curve = run['data']['equity']
check([e['date'] for e in curve] == r['dates'], 'replay bars differ from the run\'s')
check(np.allclose([e['equity'] for e in curve], r['equity'], rtol=1e-9), 'replay equity differs from the run\'s')
check(json.dumps(rep['data']['trades'], sort_keys=True) == json.dumps(run['data']['trades'], sort_keys=True),
      'replay trades differ from run_backtest trades')
check(json.dumps(rep['data']['performance'], sort_keys=True) == json.dumps(run['data']['performance'], sort_keys=True),
      'replay performance differs from run_backtest')

# Each condition's result follows from the values it shows.
for c in r['conditions']:
    a = np.array([np.nan if v is None else v for v in c['a']['values']])
    met = np.array(c['met'], bool)
    if c['b'] is not None:
        b = np.array([np.nan if v is None else v for v in c['b']['values']])
        pa, pb = np.roll(a, 1), np.roll(b, 1)
        pa[0] = pb[0] = np.nan
        with np.errstate(invalid='ignore'):
            if 'crosses above' in c['text']:
                want = (pa <= pb) & (a > b)
            else:
                want = (pa >= pb) & (a < b)
    elif len(c['levels']) == 2:
        with np.errstate(invalid='ignore'):
            want = (a >= c['levels'][0]) & (a <= c['levels'][1])
    else:
        with np.errstate(invalid='ignore'):
            want = a < c['levels'][0]
    check(np.array_equal(met, want), f'{c["text"]}: true/false does not follow from its values '
                                     f'({int((met != want).sum())} bars)')
    check(met.any(), f'{c["text"]} is never true (the test data does not exercise it)')

# Decisions: rule_signals' own, combined by the logic.
ent = np.array(r['entry'], bool)
ex = np.array(r['exit'], bool)
es = [np.array(c['met'], bool) for c in r['conditions'] if c['side'] == 'entry']
xs = [np.array(c['met'], bool) for c in r['conditions'] if c['side'] == 'exit']
check(np.array_equal(ent, np.logical_and.reduce(es)), 'entry is not the AND of its conditions')
check(np.array_equal(ex, np.logical_or.reduce(xs)), 'exit is not the OR of its conditions')
check(r['entryLogic'] == 'AND' and r['exitLogic'] == 'OR', 'logic not reported')
check(ent.sum() >= 3 and ex.sum() >= 3, f'too few decisions to test ({ent.sum()} / {ex.sum()})')

# Fills: the bar after the decision, at that bar's open, with slippage and commission.
opn = np.array(r['open'])
pos = np.zeros(n)
for f in r['fills']:
    i = f['bar']
    q = f['quantity'] if f['side'] == 'buy' else -f['quantity']
    pos[i:] += q
    if f['reason'] == 'signal':
        decided = ent[i - 1] if f['side'] == 'buy' else ex[i - 1]
        check(i > 0 and decided, f'{f["side"]} on {r["dates"][i]} has no decision on the bar before')
        check(abs(f['refPrice'] - opn[i]) < 1e-6 * opn[i], f'fill on {r["dates"][i]} not at the open')
        worse = f['price'] > f['refPrice'] if f['side'] == 'buy' else f['price'] < f['refPrice']
        check(worse, f'{f["side"]} on {r["dates"][i]} paid no slippage')
        check(f['commission'] > 0, f'fill on {r["dates"][i]} paid no commission')
check(len(r['fills']) >= 4, f'only {len(r["fills"])} fills')

position = np.array([0 if v is None else v for v in r['position']])
check(np.allclose(position, pos, rtol=1e-9, atol=1e-9), 'position is not the running sum of fills')
close = np.array(r['close'])
cash = np.array(r['cash'])
equity = np.array(r['equity'])
check(np.allclose(equity, cash + position * close, rtol=1e-8), 'equity != cash + position x close')

# Scales: averages over the price, oscillators in a pane of their own.
scales = {c['a']['label']: c['a']['price'] for c in r['conditions']}
check(scales.get('EMA(10)') is True and scales.get('RSI(14)') is False, f'operand scales wrong: {scales}')
check(R.price_scale('BOLLINGER', 'upper') and not R.price_scale('BOLLINGER', 'pct_b')
      and R.price_scale('CLOSE', None) and not R.price_scale('VOLUME', None), 'price_scale')

# Words.
check(R.describe({'indicator': 'SMA', 'params': {'period': 50}, 'operator': 'crosses_above', 'compareMode': 'indicator',
                  'compareIndicator': 'SMA', 'compareParams': {'period': 200}}) == 'SMA(50) crosses above SMA(200)',
      'describe: cross')
check(R.describe({'indicator': 'RSI', 'operator': '<', 'value': 30}) == 'RSI(14) below 30', 'describe: default period')
check(R.describe({'indicator': 'MACD', 'field': 'histogram', 'operator': '>', 'value': 0})
      == 'MACD(12, 26, 9) histogram above 0', 'describe: field')
check(R.describe({'indicator': 'CLOSE', 'operator': 'rising', 'lookback': 3}) == 'Close rising for 3 bars',
      'describe: rising')

# warmupHistory: the indicators are warmed on bars before the start; the run covers the period only,
# and its signals are the full-history run's from the start on.
late = dict(json.loads(json.dumps(REQ)), startDate='2019-01-02', warmupHistory=True)
w = VP.dispatch('replay', late)
# without it: broker candles are the host's window, so the cold run gets only the bars from the start on
cold_req = dict(json.loads(json.dumps(REQ)), startDate='2019-01-02')
cold_req['brokerCandles'] = {'TEST': [x for x in rows if x['t'] >= 1546387200]}  # 2019-01-02 00:00 UTC
cold = VP.dispatch('replay', cold_req)
check(w.get('success') and cold.get('success'), f'warm-up runs failed: {str(w)[:200]} {str(cold)[:200]}')
if w.get('success') and cold.get('success'):
    wr, cr, fr = w['data']['replay'], cold['data']['replay'], r
    check(wr['dates'][0] == '2019-01-02' and wr['dates'] == cr['dates'], f'warm period: {wr["dates"][:2]} {cr["dates"][:2]}')
    k0 = fr['dates'].index('2019-01-02')
    check(wr['entry'] == fr['entry'][k0:] and wr['exit'] == fr['exit'][k0:], 'warm signals differ from the full run')
    ema30 = next(c['b'] for c in wr['conditions'] if c['b'] and c['b']['label'] == 'EMA(30)')
    cold30 = next(c['b'] for c in cr['conditions'] if c['b'] and c['b']['label'] == 'EMA(30)')
    check(ema30['values'][0] is not None and cold30['values'][0] is None, 'EMA(30) not warm at the first bar')
    check(abs(wr['equity'][0] - 100000) < 1e-6 and all(f['bar'] >= 1 for f in wr['fills']), 'warm run starts flat')
    wd = w['data']
    check(wd['equity'][0]['date'][:10] == '2019-01-02', f'result starts {wd["equity"][0]["date"]}')
    check(any('warmed on' in n for n in wd['assumptions'].get('notes', [])), 'no warm-up note')
    check(wd.get('warmupBars') == 0, f'warmupBars {wd.get("warmupBars")}')
    plain = VP.dispatch('run_backtest', dict(json.loads(json.dumps(REQ)), startDate='2019-01-02', warmupHistory=True))
    check(plain.get('success') and [p['equity'] for p in plain['data']['equity']] == [p['equity'] for p in wd['equity']],
          'run_backtest and replay differ under warmupHistory')

# warmupHistory with too little history before the start (a symbol listed shortly before): the bars
# that still wait are reported, not 0
short_req = dict(json.loads(json.dumps(REQ)), startDate='2019-01-02', warmupHistory=True)
i0 = next(i for i, x in enumerate(rows) if x['t'] >= 1546387200)
short_req['brokerCandles'] = {'TEST': rows[i0 - 10:]}  # 10 bars before the start
sw = VP.dispatch('replay', short_req)
check(sw.get('success'), f'short-history warm run failed: {str(sw)[:200]}')
if sw.get('success'):
    import vbt_strategies as ST
    lead = int(ST.default_warmup('rules', short_req['strategy']['params']))
    check(lead > 10 and sw['data'].get('warmupBars') == lead - 10,
          f'warmupBars {sw["data"].get("warmupBars")} with 10 of {lead} bars before the start')
    check(any('Only 10 bar(s)' in n for n in sw['data']['assumptions'].get('notes', [])), 'no short-history note')

# refreshPrices (paper trading) reaches the price store; a plain run does not ask for it
import base.price_store as PS  # noqa: E402
seen = []
real_get_bars = PS.get_bars


def spy_get_bars(*a, **kw):
    seen.append(kw.get('refresh'))
    raise ValueError('stop here')


PS.get_bars = spy_get_bars
try:
    for flag in (True, None):
        q = {k: v for k, v in json.loads(json.dumps(REQ)).items() if k != 'brokerCandles'}
        if flag:
            q['refreshPrices'] = True
        VP.dispatch('replay', q)
finally:
    PS.get_bars = real_get_bars
check(seen == [True, False], f'refresh passed to the price store: {seen}')

# Refusals.
two = dict(json.loads(json.dumps(REQ)), symbols=['TEST', 'TEST2'])
two['brokerCandles'] = {'TEST': rows, 'TEST2': rows}
out = VP.dispatch('replay', two)
check(not out.get('success') and 'one symbol' in json.dumps(out), f'two symbols not refused: {str(out)[:200]}')
# a period of one bar (a warmed run whose period holds one bar: a paper trade's first day) is refused
# with a sentence — it has no return, no fill, no metric — not a crash
warm_one = dict(json.loads(json.dumps(REQ)), startDate='2019-01-02', warmupHistory=True)
warm_one['brokerCandles'] = {'TEST': [r for r in rows if r['t'] <= 1546387200]}  # through 2019-01-02
for what, req1 in (('one warmed bar', warm_one),):
    for cmd in ('replay', 'run_backtest'):
        out = VP.dispatch(cmd, json.loads(json.dumps(req1)))
        check(out.get('success') is False and out.get('errorCode') == 'DATA' and 'at least 2' in str(out.get('error'))
              and out.get('periodBars') == 1,
              f'{what} ({cmd}) not refused with a sentence: {str(out)[:240]}')
# a period after the last bar: ALGO > PAPER reads this sentence (paper_refusal in PaperRules.cpp)
out = VP.dispatch('replay', dict(json.loads(json.dumps(warm_one)), startDate='2019-01-03'))
check(out.get('errorCode') == 'DATA' and str(out.get('error')).startswith('No bars from 2019-01-03'),
      f'no bar in the period: {str(out)[:240]}')
cat = dict(json.loads(json.dumps(REQ)), strategy={'type': 'sma_crossover', 'params': {}})
out = VP.dispatch('replay', cat)
check(not out.get('success') and 'rule set' in json.dumps(out), f'catalogue strategy not refused: {str(out)[:200]}')

if FAILURES:
    print('FAIL:\n  ' + '\n  '.join(FAILURES))
    sys.exit(1)
print(f'OK: replay of {n} bars, {len(r["fills"])} fills: same run, conditions follow their values, '
      f'fills at the next open with costs, position and equity add up')
