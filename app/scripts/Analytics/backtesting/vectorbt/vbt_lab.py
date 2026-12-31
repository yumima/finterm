"""
STRATEGY › LEARN labs: predict, run, check.

Each lab is an experiment on the reference engine - the same request, data, signals, costs and
simulator as run_backtest - that answers one question a learner first predicts:

  costs      how much of a strategy's profit before costs do the costs take?
  lookahead  what does one bar of peeking at the future do to a rule?
  random     does the strategy beat random strategies with the same trades and holding times?
  holdout    does the best moving-average pair on 70% of the history stay best on the other 30%?
  factor     does 12-month momentum rank 30 large stocks by their next month (QUANT LAB › Indicator Ranking's analysis)?
  checklist  six checks before trusting a strategy (no prediction).

    lab_catalog()            the labs: id, title, goal, question, choices, inputs (the request fields the lab
                             reads: strategy, symbol, years, costs, others); the screen is built from it
    run_lab(req)             req = a run_backtest request (one symbol, strategy "rules") + 'lab'
                             -> {'success', 'data': {lab, values, answer, answerText, explain,
                                 chart?, table?, checklist?}}

A chart is {title, x: 'date' | 'number', xLabel, yLabel, yUnit, series: [{name, x, y, dashed}],
hlines: [{y, label}]}; dates are 'YYYY-MM-DD'. Random draws are seeded: a re-run repeats.
"""

from __future__ import annotations

import copy
import dataclasses
import math
from typing import Any, Dict, List, Optional, Tuple

import numpy as np

import vbt_engine as E
import vbt_strategies as ST

RANDOM_RUNS = 300
SPLIT = 0.7
OTHER_SYMBOLS = ('SPY', 'QQQ', 'IWM', 'DIA', 'EFA')


def lab_catalog() -> List[Dict[str, Any]]:
    return [
        {'id': 'costs', 'title': 'What trading costs take', 'strategy': 'connors-rsi2', 'inputs': ['strategy', 'symbol', 'years', 'costs'],
         'goal': 'Every fill pays: a commission, and slippage — buying a little above the price, selling a little '
                 'below it. A strategy that trades often pays often.',
         'question': "Of the strategy's profit before costs, how much do the costs take?",
         'choices': [{'id': 'small', 'text': 'Under 10%'}, {'id': 'medium', 'text': '10% to 50%'},
                     {'id': 'large', 'text': 'More than half, or all of it'}]},
        {'id': 'lookahead', 'title': 'Seeing tomorrow', 'strategy': 'macd-cross', 'inputs': ['strategy', 'symbol', 'years', 'costs'],
         'goal': 'A backtest has to decide each bar with what was known at its close. A common bug trades at the '
                 'open of the bar whose close made the signal — the order goes in before the information existed. '
                 'Here the same rule is run honestly and with that one-bar peek.',
         'question': 'With the one-bar peek, the return per year would be:',
         'choices': [{'id': 'worse', 'text': 'Worse (2 points or more lower)'},
                     {'id': 'same', 'text': 'About the same (within 2 points)'},
                     {'id': 'better', 'text': 'Somewhat better (2 to 10 points more)'},
                     {'id': 'far', 'text': 'Far better (over 10 points more)'}]},
        {'id': 'random', 'title': 'Luck or skill?', 'strategy': 'bb-bounce', 'inputs': ['strategy', 'symbol', 'years', 'costs'],
         'goal': f'{RANDOM_RUNS} random strategies make a baseline: the same number of trades held for the same '
                 'lengths of time, entered on random days. Rules that cannot beat most of them add nothing a coin '
                 'could not.',
         'question': f'Among the {RANDOM_RUNS} random strategies, the real one ranks:',
         'choices': [{'id': 'top', 'text': 'In the top 5%'}, {'id': 'above', 'text': 'Above the middle, not top 5%'},
                     {'id': 'below', 'text': 'Below the middle'}]},
        {'id': 'holdout', 'title': 'Tuned on the past', 'strategy': None, 'inputs': ['symbol', 'years', 'costs'],
         'goal': 'Try every pair of moving averages (fast 5 to 50, slow 20 to 200) on the first 70% of the history '
                 'and keep the best, as an optimiser would. Then score every pair on the last 30%, which the choice '
                 'never saw.',
         'question': 'On the unseen 30%, the in-sample winner ranks:',
         'choices': [{'id': 'top', 'text': 'In the top quarter'}, {'id': 'middle', 'text': 'In the middle half'},
                     {'id': 'bottom', 'text': 'In the bottom quarter'}]},
        {'id': 'factor', 'title': 'Does momentum rank stocks?', 'strategy': None, 'inputs': ['years'],
         'goal': 'A factor ranks stocks instead of timing one. Every month the 30 stocks are ranked by their '
                 'return over the past 12 months and cut into five groups; does the top group earn more than the '
                 'bottom one the next month? The IC is the rank correlation of the ranking with the next month\'s '
                 'returns; its t-statistic says whether it is more than noise. Build your own in QUANT LAB › FACTORS › Indicator Ranking.',
         'question': 'Over these years, 12-month momentum on these 30 stocks:',
         'choices': [{'id': 'works', 'text': 'Ranks them (IC t-statistic 2 or more)'},
                     {'id': 'noise', 'text': 'Is noise (t between -2 and 2)'},
                     {'id': 'reversed', 'text': 'Ranks them backwards (t -2 or less)'}]},
        {'id': 'checklist', 'title': 'Before you trust it', 'strategy': None,
         'inputs': ['strategy', 'symbol', 'years', 'costs', 'others'],
         'goal': 'Six checks a strategy should pass before paper trading: profit after costs, enough trades, better '
                 'than holding on risk, better than random, still working in the later years, and on other '
                 'markets (the symbols you list; five index funds by default).',
         'question': None, 'choices': []},
    ]


# ── shared plumbing ──────────────────────────────────────────────────────────

class _Fixed:
    """A SignalBook stand-in that hands simulate() given entry / exit arrays."""

    def __init__(self, book, entries: np.ndarray, exits: np.ndarray):
        self.panel, self.symbols, self.tas, self.rows = book.panel, book.symbols, book.tas, book.rows
        self._ex = (entries, exits)

    def signals(self, *_a, **_k):
        return self._ex


class _Run:
    """One symbol, one rule set: the request's data, panel and signals, ready to simulate variants.
    `rules` replaces the request's rule set, for a lab that builds its own: they decide how much
    history is loaded before the start."""

    def __init__(self, req: Dict[str, Any], rules: Optional[Dict[str, Any]] = None):
        self.spec = E.parse_request(req)
        if self.spec.strategy != 'rules':
            raise E.EngineInputError('A lab runs an ALGO rule set: choose one of the strategies.')
        if len(self.spec.symbols) != 1:
            raise E.EngineInputError('A lab follows one symbol: give exactly one.')
        if rules is not None:
            self.spec = dataclasses.replace(self.spec, params={'rules': rules})
        self.data, self.panel, self.book, wait = E.load_run(self.spec, req)
        # the first bar the rules can act on: after what of their warm-up the period still holds
        if wait is None:
            wait = int(ST.default_warmup(self.spec.strategy, self.spec.params))
        self.ready_from = max(1, wait + 1)
        self.ppy = E.periods_per_year_by_symbol(self.data.frames, self.data.symbols)
        self.per_year = float(self.ppy.get(self.data.symbols[0], 252.0))
        self.entries, self.exits = self.book.signals(self.spec.strategy, self.spec.params, self.spec.custom_code)
        # as replay_block: an intraday bar keeps its time, or a day's bars would share one x
        self.dates = [d.strftime('%Y-%m-%d %H:%M') if (d.hour or d.minute) else d.strftime('%Y-%m-%d')
                      for d in self.panel.dates]

    def simulate(self, entries=None, exits=None, spec=None):
        spec = spec or self.spec
        sim = E.make_simulator(spec, self.panel)
        book = self.book if entries is None else _Fixed(self.book, entries, exits)
        return E.simulate(spec, sim, book, spec.params, ppy=self.ppy, notes=[])

    def gross_spec(self):
        """The same run without trading costs (commission, slippage, spread, impact); interest and
        borrow stay, so the difference is what trading costs."""
        c = dataclasses.replace(self.spec.costs, commission_value=0.0, min_commission=0.0, max_commission_pct=None,
                                slippage_value=0.0, spread_bps=0.0, impact_coef=0.0, preset=None)
        return dataclasses.replace(self.spec, costs=c)


def _stats(eq: np.ndarray, per_year: float, a: int = 0, b: Optional[int] = None) -> Dict[str, float]:
    e = np.asarray(eq, dtype=float)[a:b]
    if len(e) < 2 or not (e[0] > 0):
        return {'total': math.nan, 'cagr': math.nan, 'sharpe': math.nan, 'maxdd': math.nan}
    r = e[1:] / e[:-1] - 1.0
    years = len(r) / per_year
    total = float(e[-1] / e[0] - 1.0)
    cagr = float((e[-1] / e[0]) ** (1.0 / years) - 1.0) if years > 0 and e[-1] > 0 else math.nan
    sd = float(np.std(r, ddof=1)) if len(r) > 2 else 0.0
    sharpe = float(np.mean(r) / sd * math.sqrt(per_year)) if sd > 0 else 0.0
    peak = np.maximum.accumulate(e)
    return {'total': total, 'cagr': cagr, 'sharpe': sharpe, 'maxdd': float(np.max(1.0 - e / peak))}


def _closed_trades(res) -> int:
    return sum(1 for t in res.trades() if t.get('exitReason') != 'open')


def _holdings(res) -> List[Tuple[int, Optional[int]]]:
    """(entry fill bar, exit fill bar or None) of each long round trip."""
    fa = res.fill_arrays
    out, open_at = [], None
    for b, q in zip(fa['bar'], fa['qty']):
        if q > 0 and open_at is None:
            open_at = int(b)
        elif q < 0 and open_at is not None:
            out.append((open_at, int(b)))
            open_at = None
    if open_at is not None:
        out.append((open_at, None))
    return out


def _v(label: str, value: Any, decimals: int = 2, unit: str = '') -> Dict[str, Any]:
    if isinstance(value, float) and not math.isfinite(value):
        value = None
    return {'label': label, 'value': value, 'decimals': decimals, 'unit': unit}


def _p(label: str, frac: float, decimals: int = 1) -> Dict[str, Any]:
    return _v(label, frac * 100 if math.isfinite(frac) else math.nan, decimals, '%')


def _series(name: str, xs, ys, dashed: bool = False) -> Dict[str, Any]:
    return {'name': name, 'x': list(xs),
            'y': [float(f'{v:.10g}') if math.isfinite(v) else None for v in np.asarray(ys, dtype=float)],
            'dashed': dashed}


def _pct(x: float) -> str:
    return f'{x * 100:+.1f}%' if math.isfinite(x) else '-'


# ── labs ─────────────────────────────────────────────────────────────────────

def _lab_costs(run: _Run) -> Dict[str, Any]:
    net = run.simulate()
    gross = run.simulate(spec=run.gross_spec())
    cap = float(net.equity[0])
    g_profit = float(gross.equity[-1]) - cap
    n_profit = float(net.equity[-1]) - cap
    taken = g_profit - n_profit
    trades = _closed_trades(net)
    if g_profit <= 0:
        answer, share = 'large', math.nan
        why = 'It lost money even before costs, so the costs only made a loss bigger.'
    else:
        share = taken / g_profit
        answer = 'small' if share < 0.10 else ('medium' if share <= 0.50 else 'large')
        why = f'Costs took {share * 100:.0f}% of the {g_profit:,.0f} it made before costs.'
    return {
        'values': [_p('Return before costs', g_profit / cap), _p('Return after costs', n_profit / cap),
                   _v('Paid in costs', taken, 0), _v('Closed trades', trades, 0),
                   _p('Share of the profit taken', share, 0)],
        'answer': answer,
        'explain': f'{why} Each of its {trades} round trips pays twice (in and out); fewer, longer trades keep '
                   f'more of the profit. Try a slower rule, or the None costs setting, and compare.',
        'chart': {'title': 'Equity before and after costs', 'x': 'date', 'yLabel': 'Equity',
                  'series': [_series('Before costs', run.dates, gross.equity),
                             _series('After costs', run.dates, net.equity)]},
    }


def _lab_lookahead(run: _Run) -> Dict[str, Any]:
    honest = run.simulate()
    # The peek: each bar decides with the signal the NEXT bar's close produces.
    peek_e = np.zeros_like(run.entries)
    peek_x = np.zeros_like(run.exits)
    peek_e[:-1] = run.entries[1:]
    peek_x[:-1] = run.exits[1:]
    peek = run.simulate(peek_e, peek_x)
    h, p = _stats(honest.equity, run.per_year), _stats(peek.equity, run.per_year)
    diff = (p['cagr'] - h['cagr']) * 100 if math.isfinite(p['cagr']) and math.isfinite(h['cagr']) else math.nan
    if not math.isfinite(diff) or abs(diff) <= 2:
        answer = 'same'
    else:
        answer = 'worse' if diff < 0 else ('better' if diff <= 10 else 'far')
    if answer == 'worse':
        why = ('Here the peek hurt: this rule signals after a move against it (a dip it buys), so trading at '
               'that bar\'s open buys before the fall. A look-ahead bug does not always flatter a test: it changes '
               'what the test measures, in a direction nobody chose.')
    elif answer == 'same':
        why = ('Here the peek barely matters: the rule trades so rarely, and so long after the move started, that '
               'one bar is a small part of each trade. The bug is still there — it waits for a faster rule.')
    else:
        why = ('The rule signals while the price is moving its way (a cross forms on an up day), so trading at that '
               'bar\'s open buys before the rise it reads. The more often a rule trades, the more the peek pays. A '
               'result this good and this smooth is the first thing to suspect.')
    return {
        'values': [_p('Honest: return a year', h['cagr']), _p('With a one-bar peek', p['cagr']),
                   _v('Difference a year', diff, 1, 'points'), _p('Honest: worst fall', h['maxdd']),
                   _p('Peeking: worst fall', p['maxdd'])],
        'answer': answer,
        'explain': (f'One bar of peeking changes the return by {diff:+.1f} points a year. ' if math.isfinite(diff)
                    else 'The two returns could not both be measured. ') + why,
        'chart': {'title': 'Honest against peeking one bar ahead', 'x': 'date', 'yLabel': 'Equity',
                  'series': [_series('Honest', run.dates, honest.equity),
                             _series('Peeking', run.dates, peek.equity, dashed=True)]},
    }


def random_signals(n: int, lengths: List[int], first: int, rng) -> Optional[Tuple[np.ndarray, np.ndarray]]:
    """Entry / exit signals (n, 1) of one random strategy: the given holding lengths in random
    order, entered on random bars from `first` on, at least one bar apart; each entry is decided
    the bar before it fills (next_open) and each exit `length` bars after its entry. A trade that
    ended on its entry bar (a stop) is held one bar: a signal cannot open and close on one bar.
    None when the trades do not fit."""
    lengths = [max(1, int(x)) for x in lengths]
    k = len(lengths)
    free = (n - first) - sum(lengths) - k
    if k == 0 or free < 0:
        return None
    order = rng.permutation(lengths)
    gaps = np.diff(np.concatenate([[0], np.sort(rng.integers(0, free + 1, size=k))]))
    ent = np.zeros((n, 1), dtype=bool)
    ext = np.zeros((n, 1), dtype=bool)
    at = first - 1
    for g, length in zip(gaps, order):
        at += int(g) + 1                      # the entry fills on bar `at`
        ent[at - 1, 0] = True
        if at + length < n:
            ext[at + length - 1, 0] = True    # the exit fills on bar at + length
        at += int(length)
    return ent, ext


def _random_returns(run: _Run, res, seed: int = 7) -> np.ndarray:
    """Total returns of RANDOM_RUNS strategies holding as long, as often, as `res` (random_signals),
    after the rules' warm-up; a trade still open at the end is held to the end. They run with the
    same costs and sizing but no stops: a stop would cut their holding times short of `res`'s."""
    n = run.panel.n
    spec = dataclasses.replace(run.spec, stop_loss=0.0, take_profit=0.0, trailing_stop=0.0)
    lengths = [(x if x is not None else n) - e for e, x in _holdings(res)]
    first = run.ready_from
    rng = np.random.default_rng(seed)
    out = []
    for _ in range(RANDOM_RUNS):
        sig = random_signals(n, lengths, first, rng)
        if sig is None:
            return np.array([])
        out.append(float(run.simulate(*sig, spec=spec).equity[-1] / run.spec.initial_capital - 1.0))
    return np.array(out)


def _lab_random(run: _Run) -> Dict[str, Any]:
    res = run.simulate()
    real = float(res.equity[-1] / res.equity[0] - 1.0)
    rnd = _random_returns(run, res)
    if not len(rnd):
        raise E.EngineInputError('The strategy made no trade in this period: nothing to compare with random. '
                                 'Try more years or another symbol.')
    pct = float(np.mean(rnd < real))
    answer = 'top' if pct >= 0.95 else ('above' if pct >= 0.5 else 'below')
    srt = np.sort(rnd)
    xs = [round(100.0 * (i + 0.5) / len(srt), 2) for i in range(len(srt))]
    return {
        'values': [_p('The strategy', real), _p('Random: median', float(np.median(rnd))),
                   _p('Random: best 5% start at', float(np.quantile(rnd, 0.95))),
                   _v('Beats', pct * 100, 0, '% of random'), _v('Trades', len(_holdings(res)), 0)],
        'answer': answer,
        'explain': ('Beating 95% of random timing is the usual bar for "the rules add something". '
                    if answer != 'top' else 'It clears the usual bar of 95%. ') +
                   'Random strategies here hold for exactly as long and as often, so what is left is the timing. '
                   'One symbol and one period are one draw: check others before believing it.',
        'chart': {'title': f'{RANDOM_RUNS} random strategies, worst to best', 'x': 'number',
                  'xLabel': 'Percentile', 'yLabel': 'Return', 'yUnit': '%',
                  'series': [_series('Random', xs, srt * 100)],
                  'hlines': [{'y': real * 100, 'label': f'Strategy {_pct(real)}'}]},
    }


HOLDOUT_FAST = range(5, 55, 5)
HOLDOUT_SLOW = range(20, 220, 20)


def _sma_rules(fast: int, slow: int) -> Dict[str, Any]:
    def cond(op):
        return {'indicator': 'SMA', 'params': {'period': fast}, 'field': 'value', 'operator': op,
                'compareMode': 'indicator', 'compareIndicator': 'SMA', 'compareParams': {'period': slow},
                'compareField': 'value'}
    return {'entry': [cond('crosses_above')], 'exit': [cond('crosses_below')], 'entryLogic': 'AND',
            'exitLogic': 'AND'}


def _lab_holdout(run: _Run) -> Dict[str, Any]:
    n = run.panel.n
    split = int(n * SPLIT)
    rows = []
    for fast in HOLDOUT_FAST:
        for slow in HOLDOUT_SLOW:
            if fast >= slow:
                continue
            spec = dataclasses.replace(run.spec, params={'rules': _sma_rules(fast, slow)})
            e, x = run.book.signals('rules', spec.params)
            eq = run.simulate(e, x, spec=spec).equity
            rows.append((fast, slow, _stats(eq, run.per_year, 0, split)['sharpe'],
                         _stats(eq, run.per_year, split - 1)['sharpe']))
    ins = sorted(rows, key=lambda r: -r[2])
    oos_rank = {(r[0], r[1]): i for i, r in enumerate(sorted(rows, key=lambda r: -r[3]))}
    best = ins[0]
    rank = oos_rank[(best[0], best[1])]
    where = rank / max(1, len(rows) - 1)
    answer = 'top' if where <= 0.25 else ('middle' if where <= 0.75 else 'bottom')
    med_oos = float(np.median([r[3] for r in rows]))
    return {
        'values': [_v('Pairs tried', len(rows), 0), _v('Best in sample', f'{best[0]} / {best[1]}', 0),
                   _v('Its Sharpe in sample', best[2], 2), _v('Its Sharpe out of sample', best[3], 2),
                   _v('Median pair out of sample', med_oos, 2),
                   _v('Its place out of sample', f'{rank + 1} of {len(rows)}', 0)],
        'answer': answer,
        'explain': f'In sample is {run.dates[0]} to {run.dates[split - 1]}; out of sample {run.dates[split]} to '
                   f'{run.dates[-1]}. The best in-sample pair is partly the luckiest one: picking it from '
                   f'{len(rows)} tries fits the noise of that period, which does not repeat. Walk-forward testing '
                   f'(BACKTEST › WALK-FWD) does this split again and again.',
        'table': {'title': 'The ten best pairs in sample', 'columns': ['Fast', 'Slow', 'Sharpe in sample',
                                                                         'Sharpe out of sample', 'Place out of sample'],
                  'rows': [[r[0], r[1], round(r[2], 2), round(r[3], 2), oos_rank[(r[0], r[1])] + 1]
                           for r in ins[:10]]},
    }


FACTOR_UNIVERSE = ('AAPL', 'AMGN', 'AMZN', 'AXP', 'BA', 'CAT', 'CRM', 'CSCO', 'CVX', 'DIS', 'GS', 'HD', 'HON',
                   'IBM', 'JNJ', 'JPM', 'KO', 'MCD', 'MMM', 'MRK', 'MSFT', 'NKE', 'NVDA', 'PG', 'SHW', 'TRV',
                   'UNH', 'V', 'VZ', 'WMT')


def _request_years(req: Dict[str, Any]) -> float:
    from datetime import date
    try:
        a = date.fromisoformat(str(req.get('startDate'))[:10])
        b = date.fromisoformat(str(req.get('endDate'))[:10])
    except ValueError:
        raise E.EngineInputError('Give a start and an end date.') from None
    return max(1.0, min(25.0, (b - a).days / 365.25))


def _f(x: Any) -> float:
    try:
        return float(x)
    except (TypeError, ValueError):
        return math.nan


def _lab_factor(req: Dict[str, Any], store=None, today=None) -> Dict[str, Any]:
    import os
    import sys
    algo = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'algo_trading'))
    if algo not in sys.path:
        sys.path.insert(0, algo)
    import factor_research as F
    syms = req.get('factorSymbols') if isinstance(req.get('factorSymbols'), list) else list(FACTOR_UNIVERSE)
    try:
        out = F.run({'factor': {'indicator': 'ROC', 'params': {'period': 252}, 'field': 'value'},
                     'direction': 'high', 'symbols': syms, 'years': _request_years(req), 'horizon': 21,
                     'quantiles': 5}, store, today)
    except F.FactorError as e:
        raise E.EngineInputError(str(e)) from None
    t = _f(out.get('icT'))
    answer = 'noise' if not math.isfinite(t) or abs(t) < 2 else ('works' if t > 0 else 'reversed')
    qs = out.get('quantiles') or []
    top = _f(qs[-1]['annual']) if qs else math.nan
    bottom = _f(qs[0]['annual']) if qs else math.nan
    spread = out.get('spread') or []
    period = f"{spread[0]['date']} to {spread[-1]['date']}" if spread else ''
    return {
        'values': [_v('Stocks ranked', out.get('names'), 0), _v('Months', out.get('periods'), 0),
                   _v('IC, average', _f(out.get('icMean')), 3), _v('IC t-statistic', t, 2),
                   _p('Top group a year', top), _p('Bottom group a year', bottom),
                   _p('All stocks a year', _f((out.get('universe') or {}).get('annual'))),
                   _p('Top group turnover a month', _f(out.get('turnover')), 0)],
        'answer': answer,
        'explain': ('Here the ranking carries information. ' if answer == 'works' else
                    'Here the ranking is backwards: last year\'s losers did better. ' if answer == 'reversed' else
                    'Here the ranking is not distinguishable from noise. ') +
                   f'{len(syms)} stocks is a small sample: each group is a handful of names ({", ".join(syms)}). ' +
                   ' '.join(out.get('notes') or []),
        'chart': {'title': 'Top group minus bottom group, compounded', 'x': 'date', 'yLabel': 'Return', 'yUnit': '%',
                  'series': [_series('Top minus bottom', [p['date'] for p in spread],
                                     [p['cumulative'] * 100 for p in spread])],
                  'hlines': [{'y': 0.0, 'label': ''}]},
        'table': {'title': 'Each group a year, lowest momentum first', 'columns': ['Group', 'Per month', 'A year'],
                  'rows': [[q['quantile'], f"{q['perPeriod'] * 100:+.2f}%", f"{q['annual'] * 100:+.1f}%"]
                           for q in qs]},
        'symbol': f'{out.get("names")} stocks',
        'period': period,
    }


def other_markets(req: Dict[str, Any], symbol: str) -> List[str]:
    """The checklist's other markets: the request's otherSymbols (up to 6, the tested symbol left
    out), or OTHER_SYMBOLS when it gives none."""
    asked = req.get('otherSymbols')
    pool = [str(x).strip().upper() for x in asked if str(x).strip()] if isinstance(asked, list) else []
    return [s for s in (pool or list(OTHER_SYMBOLS)) if s != symbol][:6]


def _lab_checklist(run: _Run, req: Dict[str, Any]) -> Dict[str, Any]:
    res = run.simulate()
    st = _stats(res.equity, run.per_year)
    c = run.panel.close[:, 0]
    first = int(np.argmax(np.isfinite(c)))
    hold = _stats(np.where(np.isfinite(c), c, np.nan)[first:], run.per_year)
    trades = _closed_trades(res)
    rnd = _random_returns(run, res)
    beats = float(np.mean(rnd < st['total'])) if len(rnd) else 0.0
    split = int(run.panel.n * SPLIT)
    early = _stats(res.equity, run.per_year, 0, split)
    late = _stats(res.equity, run.per_year, split - 1)
    others = other_markets(req, run.data.symbols[0])
    candles = req.get('brokerCandles') if isinstance(req.get('brokerCandles'), dict) else {}
    wins, tried, notes = 0, 0, []
    for sym in others:
        r2 = copy.deepcopy(req)
        r2['symbols'] = [sym]
        r2.pop('brokerCandles', None)
        if sym in candles:
            r2['brokerCandles'] = {sym: candles[sym]}
        try:
            o = _Run(r2).simulate()
        except Exception as e:  # noqa: BLE001 - a symbol that fails to load is reported, not fatal
            notes.append(f'{sym}: {e}')
            continue
        tried += 1
        ret = float(o.equity[-1] / o.equity[0] - 1.0)
        wins += ret > 0
        notes.append(f'{sym} {_pct(ret)}')
    late_ok = late['sharpe'] > 0 and (early['sharpe'] <= 0 or late['sharpe'] >= 0.5 * early['sharpe'])
    checks = [
        {'item': 'Makes money after costs', 'passed': st['total'] > 0,
         'detail': f'{_pct(st["total"])} over the period, costs included'},
        {'item': 'Enough trades to judge', 'passed': trades >= 30,
         'detail': f'{trades} closed trades (30 or more: fewer is mostly luck)'},
        {'item': 'Better than holding, for the risk', 'passed': st['sharpe'] >= hold['sharpe'],
         'detail': f'Sharpe {st["sharpe"]:.2f} against {hold["sharpe"]:.2f} for holding the symbol'},
        {'item': 'Better than random timing', 'passed': beats >= 0.95,
         'detail': f'beats {beats * 100:.0f}% of {RANDOM_RUNS} random strategies with the same trades (95% needed)'},
        {'item': 'Still works in the later years', 'passed': bool(late_ok),
         'detail': f'Sharpe {early["sharpe"]:.2f} in the first 70%, {late["sharpe"]:.2f} in the last 30%'},
        {'item': 'Works on other markets', 'passed': tried > 0 and wins >= math.ceil(0.75 * tried),
         'detail': f'profitable on {wins} of {tried}: ' + ', '.join(notes)},
    ]
    passed = sum(1 for k in checks if k['passed'])
    return {
        'values': [_v('Checks passed', f'{passed} of {len(checks)}', 0)],
        'answer': None,
        'explain': ('All six pass: worth paper trading next, with the same rules and costs, before any money.'
                    if passed == len(checks) else
                    'Not yet: each failed check is a way this result could be luck or a quirk of the period. '
                    'Change the rules in the builder and run the checklist again.'),
        'checklist': checks,
    }


def run_lab(req: Dict[str, Any]) -> Dict[str, Any]:
    lab = str(req.get('lab') or '')
    known = {c['id'] for c in lab_catalog()}
    if lab not in known:
        raise E.EngineInputError(f'Unknown lab {lab!r} (one of {", ".join(sorted(known))}).')
    if lab == 'factor':
        out = _lab_factor(req)
        cat = next(c for c in lab_catalog() if c['id'] == lab)
        out['lab'] = lab
        out['answerText'] = next((c['text'] for c in cat['choices'] if c['id'] == out['answer']), None)
        return {'success': True, 'data': out}
    # hold-out tries its own pairs: warm up for the slowest, or the slow ones sit out the first bars
    run = _Run(req, _sma_rules(HOLDOUT_FAST[-1], HOLDOUT_SLOW[-1]) if lab == 'holdout' else None)
    if lab == 'costs':
        out = _lab_costs(run)
    elif lab == 'lookahead':
        out = _lab_lookahead(run)
    elif lab == 'random':
        out = _lab_random(run)
    elif lab == 'holdout':
        out = _lab_holdout(run)
    else:
        out = _lab_checklist(run, req)
    cat = next(c for c in lab_catalog() if c['id'] == lab)
    out['lab'] = lab
    out['answerText'] = next((c['text'] for c in cat['choices'] if c['id'] == out.get('answer')), None)
    out['symbol'] = run.data.symbols[0]
    out['period'] = f'{run.dates[0]} to {run.dates[-1]}'
    return {'success': True, 'data': out}
