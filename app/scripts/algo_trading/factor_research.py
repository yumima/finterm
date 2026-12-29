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
- Portfolio: 10,000 invested in the top of the ranking by the top-k with dropout rule of Microsoft's
  qlib (TopkDropoutStrategy): hold the k best, replace at most n_drop of them at each rebalance. It
  runs on base/simulator.py (decided on a close, filled at the next open, with costs) beside every
  ranked stock held equally. A name that does not trade at the next open keeps its place, and its
  replacement waits; one that has not traded for STOPPED_BARS bars is sold at its last price.

The factor is any scale-free reading of the ALGO indicators (base/rules.py, the evaluator a backtest
uses): RSI, rate of change, %B, ... - not a price level, which says nothing across stocks. Bars come
from base/price_store (gated, cached, split+dividend adjusted).

The universe is today's list of symbols: companies that went bankrupt, were taken over or fell out
of an index are not in it. That survivorship flatters most factors (the losers are missing), and
it is said in the result.

Out: {"success": true, "ic": [{date, ic, names}], "icMean", "icT", "icPositive", "periods",
      "quantiles": [{quantile, perPeriod, annual}], "universe": {perPeriod, annual},
      "spread": [{date, value, cumulative}], "turnover", "names", "skipped": [{symbol, reason}],
      "portfolio": {capital, topk, nDrop, every, costPreset, endValue, benchmarkEndValue, totalReturn,
                    cagr, maxDrawdown, sharpeRatio, costs, fills, curve: [{date, value, benchmark}],
                    holdings: [{symbol, value}]} or null,
      "portfolioNotes": [how the portfolio trades, or why there is none], ...}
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
STOPPED_BARS = 10        # bars without a trade after which a held stock counts as gone
PORTFOLIO_NOTE = ('The portfolio decides on a close and fills at the next open, with costs. Every rebalance '
                  'brings the kept stocks back to equal weight. A stock that has not traded for '
                  f'{STOPPED_BARS} bars is sold at its last price, at a rebalance.')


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


def topk_targets(score, close, topk: int, n_drop: int, every: int, sellable=None):
    """Target weights of qlib's TopkDropoutStrategy, decided every `every` bars on that bar's values.
    score, close: DataFrames of one shape. Returns (weights, first): weights is (n, k), NaN = no order;
    first is the first bar with 2 * topk names that have both a score and a price.
    sellable: bool (n, k), whether a sale can fill on a bar (None = always). A sale that cannot fill at the
    next open is withdrawn with the purchase it pays for, so the account never holds more than topk names."""
    s, c = score.to_numpy(dtype=float), close.to_numpy(dtype=float)
    usable = np.isfinite(s) & np.isfinite(c)
    enough = usable.sum(axis=1) >= 2 * topk
    if not enough.any():
        raise FactorError(f'No portfolio: no date has {2 * topk} stocks with a factor value and a price.')
    first = int(np.argmax(enough))
    n, k = s.shape
    weights = np.full((n, k), np.nan)
    held: List[int] = []
    for i in range(first, n - 1, every):
        if not enough[i]:
            continue
        cols = np.flatnonzero(usable[i])
        rank = cols[np.argsort(-s[i, cols], kind='stable')].tolist()
        place = np.full(k, k)                      # unusable names rank last
        place[rank] = np.arange(len(rank))
        last = sorted(held, key=place.__getitem__)
        today = [j for j in rank if j not in held][:n_drop + topk - len(last)]
        comb = sorted(last + today, key=place.__getitem__)
        worst = comb[len(comb) - n_drop:]
        sell = [j for j in last if j in worst and (sellable is None or sellable[i + 1, j])]
        buy = today[:len(sell) + topk - len(last)]
        held = [j for j in last if j not in sell] + buy
        weights[i, sell] = 0.0
        weights[i, held] = 1.0 / topk
    return weights, first


def _sellable(tradable: np.ndarray) -> np.ndarray:
    """Bars on which a sale can fill: the name trades, or its last trade is STOPPED_BARS or more bars back
    (known on that bar, so no later price is used)."""
    trades = np.cumsum(tradable, axis=0)
    before = np.zeros_like(trades)
    before[STOPPED_BARS:] = trades[:-STOPPED_BARS]
    return tradable | ((trades > 0) & (trades == before))


def invest(frames, score, every: int, capital: float = 10000.0,
           cost_preset: str = 'us_equity_retail') -> Dict[str, Any]:
    """`capital` invested in the top of the ranking (topk_targets), beside every ranked stock held equally
    and rebalanced on the same bars. frames: {symbol: OHLCV DataFrame}; score: DataFrame (dates x symbols)."""
    from dataclasses import replace
    import pandas as pd
    from base.costs import CostModel
    from base.execution import align_panel
    from base.metrics import headline
    from base.simulator import Simulator
    panel = align_panel(frames)
    score = score.reindex(index=panel.dates, columns=panel.symbols)
    close = pd.DataFrame(panel.close, index=panel.dates, columns=panel.symbols)
    topk = min(10, max(2, len(panel.symbols) // 4))
    n_drop = max(1, topk // 5)
    sellable = _sellable(panel.tradable)
    weights, first = topk_targets(score, close, topk, n_drop, every, sellable)

    ranked = np.isfinite(score.to_numpy(dtype=float)) & panel.tradable
    equal = np.full(weights.shape, np.nan)
    for i in np.flatnonzero(np.isfinite(weights).any(axis=1)):
        equal[i] = ranked[i] / max(1, ranked[i].sum())

    def simulate(w):
        # The simulator fills only where a name trades: open the bar after the sale of a stopped name, whose
        # price there is its last close. Its other orders stay unfilled.
        tradable = panel.tradable.copy()
        tradable[1:] |= (w[:-1] == 0.0) & sellable[1:]
        return Simulator(replace(panel, tradable=tradable), costs=CostModel.preset_named(cost_preset),
                         fill='next_open', initial_capital=capital).run(weights=w)

    res, bench = simulate(weights), simulate(equal)

    def num(x):
        return float(x) if x is not None and math.isfinite(x) else None

    dates = panel.dates[first:]
    perf = headline(res.equity[first:], dates)
    paid = res.costs_summary()
    holdings = [{'symbol': p['symbol'], 'value': num(p['marketValue'])} for p in res.open_positions()]
    return {
        'capital': float(capital), 'topk': topk, 'nDrop': n_drop, 'every': int(every), 'costPreset': cost_preset,
        'endValue': num(res.equity[-1]), 'benchmarkEndValue': num(bench.equity[-1]),
        'totalReturn': num(perf['totalReturn']), 'cagr': num(perf['cagr']),
        'maxDrawdown': num(perf['maxDrawdown']), 'sharpeRatio': num(perf['sharpeRatio']),
        'costs': num(paid['totalCommission'] + paid['totalSlippage']), 'fills': paid['fills'],
        'curve': [{'date': d.strftime('%Y-%m-%d'), 'value': num(v), 'benchmark': num(b)}
                  for d, v, b in zip(dates, res.equity[first:], bench.equity[first:])],
        'holdings': sorted(holdings, key=lambda h: h['value'] or 0.0, reverse=True),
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
    frames, closes, scores, skipped = {}, {}, {}, []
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
        frames[s] = df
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
    try:
        out['portfolio'] = invest({s: f[f.index >= cut] for s, f in frames.items()}, score[keep], horizon)
        out['portfolioNotes'] = [PORTFOLIO_NOTE]
    except FactorError as e:
        out['portfolio'] = None
        out['portfolioNotes'] = [str(e)]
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
