"""
ALGO factor research: does an indicator sort stocks by their next returns?

    python factor_research.py run '<json>'
    {"factor": {"indicator": "ROC", "params": {"period": 252}, "field": "value"},
     "direction": "high" | "low", "symbols": [...], "years": 10, "horizon": 21, "quantiles": 5}

Every `horizon` bars (non-overlapping periods, so the plain t-statistic holds) the stocks are
ranked by the factor on that day's close, and the ranking is compared with each stock's return
over the next `horizon` bars (close to close, before costs):

- IC: the rank correlation of factor and next return across the stocks, one per period. Its mean
  and t-statistic say whether the ranking carries information; |t| under 2 is noise.
- Quantiles: the stocks cut into equal groups by the factor; each group's average next return,
  per period and a year. A factor that works steps up from the bottom group to the top one.
- Top minus bottom: the top group's return less the bottom group's, period by period, compounded.
- Turnover: the share of the top group that is new each period (a cost the returns above do not pay).

The factor is any scale-free reading of the ALGO indicators (base/rules.py, the evaluator a backtest
uses): RSI, rate of change, %B, ... - not a price level, which says nothing across stocks. Bars come
from base/price_store (gated, cached, split+dividend adjusted).

The universe is today's list of symbols: companies that went bankrupt, were taken over or fell out
of an index are not in it. That survivorship flatters most factors (the losers are missing), and
it is said in the result.

Out: {"success": true, "ic": [{date, ic, names}], "icMean", "icT", "icPositive", "periods",
      "quantiles": [{quantile, perPeriod, annual}], "universe": {perPeriod, annual},
      "spread": [{date, value, cumulative}], "turnover", "names", "skipped": [{symbol, reason}], ...}
"""

import argparse
import json
import math
import os
import sys
from datetime import date, timedelta
from typing import Any, Dict, List

_HERE = os.path.dirname(os.path.abspath(__file__))
_SCRIPTS = os.path.dirname(_HERE)
for _p in (_SCRIPTS, os.path.join(_SCRIPTS, 'Analytics', 'backtesting')):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import numpy as np  # noqa: E402

from base import rules as RULES  # noqa: E402

# (indicator, field) readings that mean the same on any stock (no price level).
SCALE_FREE = {
    ('RSI', 'value'), ('ROC', 'value'), ('STOCHASTIC', 'k'), ('STOCHASTIC', 'd'), ('CCI', 'value'),
    ('WILLIAMS_R', 'value'), ('MFI', 'value'), ('ADX', 'value'), ('ADX', 'plus_di'), ('ADX', 'minus_di'),
    ('AROON', 'up'), ('AROON', 'down'), ('BOLLINGER', 'pct_b'), ('BOLLINGER', 'width'), ('CMF', 'value'),
    ('SUPERTREND', 'direction'),
}
HORIZONS = (5, 21, 63)
MIN_NAMES = 10           # stocks needed on a date for its IC and groups to mean anything
SURVIVORSHIP = ('The universe is today\'s list: companies that went bankrupt, were taken over or left '
                'the index in the period are missing, which flatters most factors.')


class FactorError(Exception):
    pass


def _spearman(a: np.ndarray, b: np.ndarray) -> float:
    """Rank correlation (average ranks for ties)."""
    import pandas as pd
    ra = pd.Series(a).rank().to_numpy()
    rb = pd.Series(b).rank().to_numpy()
    if ra.std() == 0 or rb.std() == 0:
        return float('nan')
    return float(np.corrcoef(ra, rb)[0, 1])


def analyse(close, score, horizon: int, quantiles: int) -> Dict[str, Any]:
    """close, score: DataFrames (dates x symbols) on one calendar; higher score = expected better.
    Pure: no loading, no factor computation (tests feed it any panel)."""
    import pandas as pd
    fwd = close.shift(-horizon) / close - 1.0
    ok_rows = (score.notna() & fwd.notna()).sum(axis=1) >= max(MIN_NAMES, 2 * quantiles)
    if not ok_rows.any():
        raise FactorError(f'No date has {max(MIN_NAMES, 2 * quantiles)} stocks with both a factor value and a '
                          f'{horizon}-bar next return: add symbols or years.')
    first = int(np.argmax(ok_rows.to_numpy()))
    ic_rows, q_rows, spread_rows, turn = [], [], [], []
    universe = []
    prev_top = None
    per_year = 252.0 / horizon
    for i in range(first, len(close.index) - horizon, horizon):
        s, f = score.iloc[i], fwd.iloc[i]
        both = pd.concat([s, f], axis=1, keys=['s', 'f']).dropna()
        if len(both) < max(MIN_NAMES, 2 * quantiles):
            continue
        d = close.index[i]
        ic = _spearman(both['s'].to_numpy(), both['f'].to_numpy())
        # Equal groups by rank (ties broken by order, as pd.qcut on rank(method='first')).
        grp = np.floor(both['s'].rank(method='first').to_numpy() - 1) * quantiles // len(both)
        means = [float(both['f'].to_numpy()[grp == q].mean()) for q in range(quantiles)]
        top = set(both.index[grp == quantiles - 1])
        if prev_top is not None and prev_top:
            turn.append(len(top - prev_top) / len(top))
        prev_top = top
        universe.append(float(both['f'].mean()))
        if math.isfinite(ic):
            ic_rows.append({'date': d.strftime('%Y-%m-%d'), 'ic': ic, 'names': int(len(both))})
        q_rows.append(means)
        spread_rows.append({'date': d.strftime('%Y-%m-%d'), 'value': means[-1] - means[0]})
    if len(ic_rows) < 3:
        raise FactorError(f'Only {len(ic_rows)} periods with enough stocks: add years or symbols.')
    ics = np.array([r['ic'] for r in ic_rows])
    sd = ics.std(ddof=1)
    qm = np.nanmean(np.array(q_rows), axis=0)
    cum = 1.0
    for r in spread_rows:
        cum *= 1.0 + r['value']
        r['cumulative'] = cum - 1.0

    def annual(x):
        return float((1.0 + x) ** per_year - 1.0) if x > -1 else -1.0

    u = float(np.mean(universe))
    return {
        'ic': ic_rows, 'icMean': float(ics.mean()), 'icStd': float(sd),
        'icT': float(ics.mean() / sd * math.sqrt(len(ics))) if sd > 0 else None,
        'icPositive': float((ics > 0).mean()), 'periods': len(ic_rows),
        'quantiles': [{'quantile': q + 1, 'perPeriod': float(qm[q]), 'annual': annual(float(qm[q]))}
                      for q in range(quantiles)],
        'universe': {'perPeriod': u, 'annual': annual(u)},
        'spread': spread_rows,
        'turnover': float(np.mean(turn)) if turn else None,
        'from': close.index[first].strftime('%Y-%m-%d'),
        'to': close.index[min(len(close.index) - 1, first + horizon * len(q_rows))].strftime('%Y-%m-%d'),
    }


def run(params: Dict[str, Any], store=None, today: date = None) -> Dict[str, Any]:
    import pandas as pd
    fac = params.get('factor') or {}
    ind = str(fac.get('indicator') or '').upper()
    field = str(fac.get('field') or 'value')
    fparams = fac.get('params') or {}
    if (ind, field) not in SCALE_FREE:
        raise FactorError(f'{ind} {field} is a price level, not comparable across stocks: pick one of '
                          + ', '.join(sorted({i for i, _ in SCALE_FREE})) + '.')
    direction = str(params.get('direction') or 'high')
    horizon = int(params.get('horizon') or 21)
    if horizon not in HORIZONS:
        raise FactorError(f'Horizon {horizon} is not offered ({", ".join(map(str, HORIZONS))} bars).')
    quantiles = int(params.get('quantiles') or 5)
    if not 2 <= quantiles <= 10:
        raise FactorError('Use 2 to 10 groups.')
    years = float(params.get('years') or 10)
    if not 1 <= years <= 25:
        raise FactorError('Use 1 to 25 years.')
    syms: List[str] = []
    for s in params.get('symbols') or []:
        s = str(s).strip().upper()
        if s and s not in syms:
            syms.append(s)
    if len(syms) < MIN_NAMES:
        raise FactorError(f'Add at least {MIN_NAMES} symbols: a ranking of fewer says little.')
    rule = {'entry': [{'indicator': ind, 'params': fparams, 'field': field, 'operator': '>', 'value': 0}]}
    try:
        RULES.validate(rule)
    except RULES.RulesError as e:
        raise FactorError(str(e)) from None
    warm = RULES.warmup(rule)
    today = today or date.today()
    start = today - timedelta(days=int(years * 365.25 + warm * 1.6 + 30))
    from base.price_store import get_bars
    res = get_bars(syms, start, today, interval='1d', progress=False, store=store)
    closes, scores, skipped = {}, {}, []
    for s in syms:
        if s in res.errors:
            skipped.append({'symbol': s, 'reason': str(res.errors[s])})
            continue
        df = res.frames.get(s)
        if df is None or len(df) < warm + horizon + 2:
            skipped.append({'symbol': s, 'reason': f'only {0 if df is None else len(df)} bars'})
            continue
        bars = {'open': df['Open'], 'high': df['High'], 'low': df['Low'], 'close': df['Close'],
                'volume': df['Volume']}
        v = RULES._Cache(RULES._Bars(bars)).series(ind, fparams, field)
        closes[s] = df['Close'].astype(float)
        scores[s] = pd.Series(v if direction == 'high' else -v, index=df.index)
    if len(closes) < MIN_NAMES:
        raise FactorError(f'Only {len(closes)} symbols loaded; {MIN_NAMES} are needed.')
    close = pd.DataFrame(closes).sort_index()
    score = pd.DataFrame(scores).reindex(close.index)
    cut = pd.Timestamp(today - timedelta(days=int(years * 365.25)))
    keep = close.index >= cut
    out = analyse(close[keep], score[keep], horizon, quantiles)
    out.update({'success': True, 'names': len(closes), 'skipped': skipped, 'horizon': horizon,
                'quantileCount': quantiles, 'direction': direction,
                'factor': {'indicator': ind, 'params': fparams, 'field': field},
                'notes': [SURVIVORSHIP, 'Returns are close to close over the next period, before costs and '
                          'without the turnover the groups need.']})
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description='ALGO factor research')
    ap.add_argument('command', choices=['run'])
    ap.add_argument('payload')
    a = ap.parse_args()
    try:
        try:
            params = json.loads(a.payload)
        except ValueError as e:
            raise FactorError(f'Invalid JSON: {e}') from None
        out = run(params if isinstance(params, dict) else {})
    except FactorError as e:
        print(json.dumps({'success': False, 'error': str(e)}))
        return 1
    print(json.dumps(out))
    return 0


if __name__ == '__main__':
    sys.exit(main())
