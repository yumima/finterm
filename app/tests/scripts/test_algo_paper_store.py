"""ALGO › PAPER's store (strategy_store.py paper_start / paper_list / paper_stop), through the CLI the app runs.

A paper trade is a FROZEN copy: saving the strategy again or deleting it leaves the paper trade as it
started. Bad input is refused with a sentence and stores nothing: no symbol or a malformed one, a
non-daily strategy, rules that do not run, capital <= 0, a malformed date. Stop removes only that one.
"""

import json
import os
import subprocess
import sys
import tempfile

try:
    import numpy  # noqa: F401  (base/rules.py, which validates the rules)
except ImportError as e:  # the CI's plain Python
    print(f'SKIP: {e}')
    sys.exit(77)

HERE = os.path.dirname(os.path.abspath(__file__))
STORE = os.path.normpath(os.path.join(HERE, '..', '..', 'scripts', 'algo_trading', 'strategy_store.py'))
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def run(db, *args):
    p = subprocess.run([sys.executable, STORE, *args, '--db', db], capture_output=True, text=True, timeout=60)
    try:
        return json.loads(p.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        raise SystemExit(f'no JSON from {args[0]}: {p.stdout!r} {p.stderr[-800:]!r}')


COND = {'indicator': 'SMA', 'params': {'period': 5}, 'operator': 'crosses_above', 'compareMode': 'indicator',
        'compareIndicator': 'SMA', 'compareParams': {'period': 20}}
EXIT = dict(COND, operator='crosses_below')
STRAT = {'id': 's1', 'name': 'Cross', 'timeframe': '1d', 'entry_conditions': [COND], 'exit_conditions': [EXIT],
         'entry_logic': 'AND', 'exit_logic': 'AND', 'stop_loss': 5, 'take_profit': 0, 'trailing_stop': 0}


def start(db, **kw):
    p = {'strategy': STRAT, 'symbol': 'spy', 'costPreset': 'us_equity_retail', 'capital': 50000,
         'started': '2026-12-01'}
    p.update(kw)
    return run(db, 'paper_start', json.dumps(p))


with tempfile.TemporaryDirectory() as tmp:
    db = os.path.join(tmp, 'algo.db')
    check(run(db, 'save', json.dumps(STRAT)).get('success'), 'saving the strategy')
    r = start(db)
    if not (r.get('success') and r.get('id')):
        raise SystemExit(f'FAIL: paper_start: {r}')
    pid = r['id']

    # frozen: change the saved strategy, then delete it — the paper copy is as it started
    changed = dict(STRAT, name='Cross v2', stop_loss=9)
    run(db, 'save', json.dumps(changed))
    run(db, 'delete', 's1')
    lst = run(db, 'paper_list')['paper']
    check(len(lst) == 1, f'one paper trade: {lst}')
    one = lst[0] if lst else {}
    check(one.get('strategy', {}).get('name') == 'Cross' and one['strategy'].get('stop_loss') == 5,
          f'the frozen copy kept the rules it started with: {one.get("strategy")}')
    check(one.get('symbol') == 'SPY' and one.get('capital') == 50000 and one.get('started') == '2026-12-01'
          and one.get('costPreset') == 'us_equity_retail' and one.get('problem') is None, f'fields: {one}')

    # refusals store nothing
    bad = {
        'no symbol': dict(symbol=''),
        'two symbols': dict(symbol='SPY QQQ'),
        'hourly': dict(strategy=dict(STRAT, timeframe='1h')),
        'rules that do not run': dict(strategy=dict(STRAT, entry_conditions=[{'indicator': 'nope'}])),
        'no capital': dict(capital=0),
        'negative capital': dict(capital=-5),
        'bad date': dict(started='12/01/2026'),
        'no strategy': dict(strategy=None),
    }
    for what, kw in bad.items():
        r = start(db, **kw)
        check(r.get('success') is False and r.get('error'), f'{what} refused with a sentence: {r}')
    check(len(run(db, 'paper_list')['paper']) == 1, 'a refused start stored nothing')

    # newest start first; stop removes only that one
    r = start(db, started='2026-12-10', symbol='BRK-B')
    check(r.get('success'), f'BRK-B: {r}')
    pid2 = r.get('id')
    lst = run(db, 'paper_list')['paper']
    check([p['id'] for p in lst] == [pid2, pid], f'newest first: {[p["started"] for p in lst]}')
    check(run(db, 'paper_stop', pid).get('success'), 'stop')
    check([p['id'] for p in run(db, 'paper_list')['paper']] == [pid2], 'stop removed only that one')
    r = run(db, 'paper_stop', pid)
    check(r.get('success') is False and 'not there' in r.get('error', ''), f'stopping it twice: {r}')

if failures:
    print('FAIL:\n  ' + '\n  '.join(failures))
    sys.exit(1)
print('OK: paper trades are frozen copies, bad starts are refused and store nothing, stop removes one')
