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

"choose": 10..500 ranks only that many of the given symbols, picked by what was known at the start:
the highest average daily dollar volume (raw close x raw shares) in the year before the first day,
among the stocks that traded on every session of that year. It is refused while the prices of a given
symbol cannot be loaded: whether that one belongs to the choice is not known. A stock Yahoo no longer
has (delisted since) is followed to its last stored price and named in portfolioNotes. Everything below
is then of the chosen stocks, and three keys are added:

- choice: {asked, eligible, listed, symbols}, the symbols with the most traded first.
- wholeList: {names, icT, portfolio}, the same portfolio (as many stocks, decided on the chosen
  portfolio's days) picked from all given symbols, or null.
- spy: {endValue, curve: [{date, value}]}, the same money in SPY over the same dates, or null
  when its prices do not cover them. portfolioNotes says so, and when they are old or miss a few days.

Without "choose" all given symbols are ranked.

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
NOT_TRADED = ('UNKNOWN_SYMBOL', 'NO_DATA_IN_RANGE')   # price store errors that say a stock has no bars
LONGEST_BREAK = 14       # days between two sessions; exchanges close for up to 12 (lunar new year)
EDGE_DAYS = 7            # days at each end of the year before the start in which a closure is told by share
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


def choose_known(closes, volumes, start, count: int):
    """The `count` stocks with the highest average daily dollar volume in the year before `start`, among
    those that traded on every session of it. closes, volumes: DataFrames (dates x symbols) of raw traded
    prices and raw shares; rows outside that year are not looked at. Returns (symbols, number eligible);
    none is eligible when the sessions do not cover the year."""
    import pandas as pd
    if closes.empty:
        return [], 0
    start = pd.Timestamp(start)
    before = start - pd.DateOffset(years=1)
    year = (closes.index >= before) & (closes.index < start)
    dollars = closes[year] * volumes[year]
    dollars = dollars.where(dollars > 0)
    traded = dollars.notna()
    # A session is a day on which at least half of the names listed then trade: one stray bar is not a missed
    # day. Names listed later, or gone by then, have no say, or they would vote away the days they missed.
    listed = traded.cummax() & traded[::-1].cummax()[::-1]
    trading = traded.sum(axis=1)
    session = (trading > 0) & (trading >= listed.sum(axis=1) / 2)
    # In the first and last days of the year a closed name looks like one not listed. A day there on which less
    # than a third of the names that trade in those days do is a closure, not a session.
    days = pd.Timedelta(days=EDGE_DAYS)
    for edge in (traded.index < before + days, traded.index >= start - days):
        session &= ~edge | (trading >= traded[edge].any().sum() / 3)
    dollars = dollars[session]
    ends = pd.DatetimeIndex([before, *dollars.index, start])
    if (ends[1:] - ends[:-1]).max() > pd.Timedelta(days=LONGEST_BREAK):
        return [], 0
    eligible = dollars.loc[:, dollars.notna().all()]
    ranked = (-eligible.mean()).sort_values(kind='stable').index.tolist()
    return ranked[:count], len(ranked)


def topk_targets(score, close, topk: int, n_drop: int, every: int, sellable=None, begin: int = 0):
    """Target weights of qlib's TopkDropoutStrategy, decided every `every` bars on that bar's values.
    score, close: DataFrames of one shape. Returns (weights, first): weights is (n, k), NaN = no order;
    first is the first bar with 2 * topk names that have both a score and a price.
    sellable: bool (n, k), whether a sale can fill on a bar (None = always). A sale that cannot fill at the
    next open is withdrawn with the purchase it pays for, so the account never holds more than topk names.
    begin: no decision before this bar."""
    s, c = score.to_numpy(dtype=float), close.to_numpy(dtype=float)
    usable = np.isfinite(s) & np.isfinite(c)
    enough = usable.sum(axis=1) >= 2 * topk
    enough[:begin] = False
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
           cost_preset: str = 'us_equity_retail', topk: int = None, begin=None) -> Dict[str, Any]:
    """`capital` invested in the top of the ranking (topk_targets), beside every ranked stock held equally
    and rebalanced on the same bars. frames: {symbol: OHLCV DataFrame}; score: DataFrame (dates x symbols).
    topk: stocks held (None = by the number of names); begin: first date of a decision (None = any)."""
    from dataclasses import replace
    import pandas as pd
    from base.costs import CostModel
    from base.execution import align_panel
    from base.metrics import headline
    from base.simulator import Simulator
    panel = align_panel(frames)
    score = score.reindex(index=panel.dates, columns=panel.symbols)
    close = pd.DataFrame(panel.close, index=panel.dates, columns=panel.symbols)
    topk = topk or min(10, max(2, len(panel.symbols) // 4))
    n_drop = max(1, topk // 5)
    sellable = _sellable(panel.tradable)
    bar = 0 if begin is None else int(panel.dates.searchsorted(pd.Timestamp(begin)))
    weights, first = topk_targets(score, close, topk, n_drop, every, sellable, bar)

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


def hold(frame, begin, cost_preset: str, capital: float = 10000.0) -> Dict[str, Any]:
    """`capital` put in one stock (SPY) on the first bar from `begin` on, and held. frame: its OHLCV DataFrame."""
    import pandas as pd
    from base.costs import CostModel
    from base.execution import align_panel
    from base.simulator import Simulator
    panel = align_panel({'SPY': frame[frame.index >= pd.Timestamp(begin)]})
    weights = np.full(panel.close.shape, np.nan)
    weights[0] = 1.0
    res = Simulator(panel, costs=CostModel.preset_named(cost_preset), fill='next_open',
                    initial_capital=capital).run(weights=weights)
    return {'endValue': float(res.equity[-1]),
            'curve': [{'date': d.strftime('%Y-%m-%d'), 'value': float(v)} for d, v in zip(panel.dates, res.equity)]}


def _from_disk(res, symbols, start, end, adjust: str, store) -> Dict[str, str]:
    """Puts the stored bars of the `symbols` that Yahoo no longer has in `res` (a BarsResult), in place of
    their errors. Returns {symbol: date of its last bar} of those."""
    from base.price_store import default_store
    ended = {}
    for s in symbols:
        if s not in res.errors or res.errors[s].code not in NOT_TRADED:
            continue
        got = (store or default_store()).cached(s, start, end, '1d', adjust)
        if got is not None:
            res.frames[s], res.provenance[s] = got
            del res.errors[s]
            ended[s] = got[1]['lastBar']
    return ended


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
    choose = params.get('choose')
    if choose is not None:
        try:
            choose = int(choose)
        except (TypeError, ValueError, OverflowError):
            choose = 0
        if not 10 <= choose <= 500:
            raise FactorError('Choose 10 to 500 stocks.')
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
    cut = pd.Timestamp(today - timedelta(days=int(years * 365.25)))
    from base.price_store import get_bars
    chosen: List[str] = []
    if choose is not None:
        # Raw prices: adjusted ones are scaled by dividends paid after the start. Loaded first, as this
        # may reach further back than the bars below, which the store then serves without a download.
        raw_start, raw_end = min(start, (cut - pd.DateOffset(years=1)).date()), cut.date() - timedelta(days=1)
        raw = get_bars(syms, raw_start, raw_end, interval='1d', adjust='none', progress=False, store=store)
        _from_disk(raw, syms, raw_start, raw_end, 'none', store)
        # A stock that could not be loaded is not one that did not trade. A stale copy ends too early.
        failed = {s: str(e) for s, e in raw.errors.items() if e.code not in NOT_TRADED}
        failed.update({s: str(p.get('staleReason')) for s, p in raw.provenance.items() if p['stale']})
        if failed:
            raise FactorError(f'The most traded stocks cannot be told: {len(failed)} of {len(syms)} could not be '
                              f'loaded ({", ".join(list(failed)[:5])}{", ..." if len(failed) > 5 else ""}). '
                              f'{next(iter(failed.values()))} Try again, or take them off the list.')
        if len({p['currency'] for p in raw.provenance.values()} - {None}) > 1:
            raise FactorError('The list mixes currencies, so traded value cannot be compared: '
                              'use stocks of one currency.')
        known = [s for s in syms if s in raw.frames]
        chosen, eligible = choose_known(pd.DataFrame({s: raw.frames[s]['Close'] for s in known}),
                                        pd.DataFrame({s: raw.frames[s]['Volume'] for s in known}), cut, choose)
        if len(chosen) < MIN_NAMES:
            raise FactorError(f'Only {len(chosen)} stocks of the list traded all through the year before the '
                              'start: add symbols or use another number of years.')
    res = get_bars(syms, start, today, interval='1d', progress=False, store=store)
    ended: Dict[str, str] = {}
    if choose is not None:
        ended = _from_disk(res, syms, start, today, 'split+dividend', store)
        # Leaving a chosen stock out would use what happened later.
        lost = [s for s in chosen if s not in res.frames]
        if lost:
            raise FactorError(f'{len(lost)} of the chosen stocks could not be loaded ({", ".join(lost[:5])}'
                              f'{", ..." if len(lost) > 5 else ""}). {res.errors[lost[0]]} Try again.')
        # The whole list keeps to the chosen stocks' days, warm-up included: a bar that only another stock has
        # would move the rebalances, and shift the window of that stock's factor.
        dates = pd.concat([res.frames[s]['Close'] for s in chosen]).index.unique()
        for s, f in res.frames.items():
            res.frames[s] = f[f.index.isin(dates)]
    frames, closes, scores, skipped = {}, {}, {}, []
    for s in syms:
        if s in res.errors:
            skipped.append({'symbol': s, 'reason': str(res.errors[s])})
            continue
        df = res.frames.get(s)
        # A chosen stock stays however few its bars: dropping it would use what happened later.
        if df is None or (len(df) < warm + horizon + 2 and s not in chosen):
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

    def panel(names):
        """(close, score, frames) of these names from the first day on."""
        close = pd.DataFrame({s: closes[s] for s in names}).sort_index()
        score = pd.DataFrame({s: scores[s] for s in names}).reindex(close.index)
        keep = close.index >= cut
        return close[keep], score[keep], {s: frames[s][frames[s].index >= cut] for s in names}

    # In the list's order, so that equal factor values are ranked alike in both portfolios.
    names = [s for s in closes if choose is None or s in chosen]
    close, score, held = panel(names)
    out = analyse(close, score, horizon, quantiles)
    out.update({'success': True, 'names': len(names), 'skipped': skipped, 'horizon': horizon,
                'quantileCount': quantiles, 'direction': direction,
                'factor': {'indicator': ind, 'params': fparams, 'field': field},
                'notes': [SURVIVORSHIP, 'Returns are close to close over the next period, before costs and '
                          'without the turnover the groups need.']})
    try:
        out['portfolio'] = invest(held, score, horizon)
        out['portfolioNotes'] = [PORTFOLIO_NOTE]
    except FactorError as e:
        out['portfolio'] = None
        out['portfolioNotes'] = [str(e)]
    gone = [s for s in chosen if s in ended] + [s for s in ended if s in closes and s not in chosen]
    if gone:
        listed = ', '.join(f'{s} ({ended[s]})' for s in gone)
        out['portfolioNotes'].append(
            f'Yahoo Finance no longer has the prices of {listed}. They stay in the lists up to their last stored '
            'price. From then on a position in one counts at that price, with no gain, until it is sold at that '
            'price at a rebalance, with costs. What its holders really got is not known and may be less.')
    if choose is None:
        return out

    out.update({'choice': {'asked': choose, 'eligible': eligible, 'listed': len(syms), 'symbols': chosen},
                'wholeList': None, 'spy': None})
    mine = out['portfolio']
    if mine is None:
        return out
    # Both comparisons run over the chosen portfolio's own dates.
    days = pd.DatetimeIndex([p['date'] for p in mine['curve']])
    try:
        close, score, held = panel(list(closes))
        out['wholeList'] = {'names': len(closes), 'icT': analyse(close, score, horizon, quantiles)['icT'],
                            'portfolio': invest({s: f[f.index.isin(days)] for s, f in held.items()}, score, horizon,
                                                topk=mine['topk'], begin=days[0])}
    except FactorError as e:
        out['portfolioNotes'].append(str(e))
    spy = get_bars(['SPY'], start, today, interval='1d', progress=False, store=store)
    frame = spy.frames.get('SPY')
    priced = days[:0] if frame is None else days[days.isin(frame.index)]
    if not len(priced):
        out['portfolioNotes'].append(f"SPY is not shown: {spy.errors.get('SPY', 'it has no bars on these dates')}")
        return out
    span = f'{priced[0]:%Y-%m-%d} to {priced[-1]:%Y-%m-%d}'
    if spy.provenance['SPY']['stale']:
        out['portfolioNotes'].append("SPY's prices are an old copy that could not be updated: "
                                     f"{spy.provenance['SPY'].get('staleReason')}")
    # A price of a few days ago stands in for the last one (a holiday of its exchange); an older one does not.
    if max(priced[0] - days[0], days[-1] - priced[-1]) > pd.Timedelta(days=LONGEST_BREAK):
        out['portfolioNotes'].append(f'SPY is not shown: its prices cover only {span}.')
        return out
    if priced[0] > days[0] or priced[-1] < days[-1]:
        out['portfolioNotes'].append(f'SPY has prices only from {span}: before them its money is cash, '
                                     'after them its last price is repeated.')
    out['spy'] = hold(frame.reindex(days), days[0], mine['costPreset'])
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
