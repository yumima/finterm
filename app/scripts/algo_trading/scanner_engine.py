"""
ALGO scanner: which symbols meet a set of conditions on their latest bar.

    python scanner_engine.py scan '<json>'
    {"conditions": [...], "logic": "AND" | "OR", "symbols": [...], "timeframe": "1d"}

The conditions are the builder's rules, evaluated by base/rules.py - the evaluator a backtest of
the same rules uses - on the bars a backtest reads (base/price_store.py: one cached copy per
symbol and interval, split+dividend adjusted, fetched under one lock with back-off). It loads
bars_to_load(): far more than the warm-up, because EMA, RSI, ATR, ADX and the like remember where
they started — with five warm-ups (at least 500 bars) that start has faded and the scan reads the
values a years-long backtest reads on the same bar. A symbol with fewer than the warm-up is
reported, not matched (Yahoo keeps 60 days of 5-30 minute bars: there the scan has what exists).

Out: {"success": true, "matches": [{symbol, price, asOf, conditions: [...]}], "errors": [...],
      "total_scanned", "match_count", "timeframe", "barsNeeded"}
"""

import argparse
import json
import math
import os
import sys
from datetime import date, timedelta

_HERE = os.path.dirname(os.path.abspath(__file__))
_SCRIPTS = os.path.dirname(_HERE)
for _p in (_SCRIPTS, os.path.join(_SCRIPTS, 'Analytics', 'backtesting')):
    if _p not in sys.path:
        sys.path.insert(0, _p)

from base import rules as RULES  # noqa: E402

TIMEFRAMES = ('1d', '1wk', '1mo', '1h', '30m', '15m', '5m')
# Calendar days that hold one bar of each timeframe, with room for weekends and holidays.
_DAYS_PER_BAR = {'1d': 1.6, '1wk': 7.5, '1mo': 31.0, '1h': 1.6 / 6.5, '30m': 1.6 / 13, '15m': 1.6 / 26,
                 '5m': 1.6 / 78}
# Yahoo serves intraday bars only this far back.
_MAX_DAYS = {'1h': 729, '30m': 59, '15m': 59, '5m': 59}


class ScanError(Exception):
    pass


def bars_to_load(need: int) -> int:
    """Bars to load for conditions that need `need` bars to have a value at all."""
    return max(5 * need, 500)


def history_start(timeframe: str, bars: int, today: date) -> date:
    days = int(math.ceil(bars * _DAYS_PER_BAR[timeframe])) + 10
    return today - timedelta(days=min(days, _MAX_DAYS.get(timeframe, days)))


def scan(params: dict, store=None, today: date = None) -> dict:
    conds = params.get('conditions') or []
    logic = str(params.get('logic') or 'AND').upper()
    tf = str(params.get('timeframe') or '1d')
    syms = []
    for s in params.get('symbols') or []:
        s = str(s).strip().upper()
        if s and s not in syms:
            syms.append(s)
    if tf not in TIMEFRAMES:
        raise ScanError(f'Timeframe {tf} is not offered (use {", ".join(TIMEFRAMES)}).')
    if not syms:
        raise ScanError('Add at least one symbol to scan.')
    rules = {'entry': conds, 'entryLogic': logic}
    try:
        RULES.validate(rules)
    except RULES.RulesError as e:
        raise ScanError(str(e)) from None
    need = RULES.warmup(rules) + 1
    today = today or date.today()
    from base.price_store import get_bars
    res = get_bars(syms, history_start(tf, bars_to_load(need), today), today, interval=tf, progress=False,
                   store=store)
    matches, errors = [], []
    for s in syms:
        if s in res.errors:
            errors.append({'symbol': s, 'error': str(res.errors[s])})
            continue
        df = res.frames.get(s)
        if df is None or not len(df):
            errors.append({'symbol': s, 'error': 'No bars.'})
            continue
        if len(df) < need:
            errors.append({'symbol': s, 'error': f'Only {len(df)} bars; the conditions need {need}.'})
            continue
        bars = {'open': df['Open'], 'high': df['High'], 'low': df['Low'], 'close': df['Close'],
                'volume': df['Volume']}
        met, details = RULES.evaluate_last(bars, conds, logic)
        if met:
            ts = df.index[-1]
            matches.append({'symbol': s, 'price': float(df['Close'].iloc[-1]),
                            'asOf': ts.strftime('%Y-%m-%d' if tf in ('1d', '1wk', '1mo') else '%Y-%m-%d %H:%M'),
                            'conditions': details})
    return {'success': True, 'matches': matches, 'match_count': len(matches), 'total_scanned': len(syms),
            'errors': errors, 'timeframe': tf, 'barsNeeded': need}


def main() -> int:
    ap = argparse.ArgumentParser(description='ALGO scanner')
    ap.add_argument('command', choices=['scan'])
    ap.add_argument('payload')
    a = ap.parse_args()
    try:
        try:
            params = json.loads(a.payload)
        except ValueError as e:
            raise ScanError(f'Invalid JSON: {e}') from None
        out = scan(params if isinstance(params, dict) else {})
    except ScanError as e:
        print(json.dumps({'success': False, 'error': str(e)}))
        return 1
    print(json.dumps(out))
    return 0


if __name__ == '__main__':
    sys.exit(main())
