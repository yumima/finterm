"""
Rule strategies: the ALGO builder's entry / exit conditions, evaluated on a whole bar history.

One implementation for every place a rule is read - a backtest on any engine (the `rules`
strategy), the ALGO scanner and the live check of a deployed strategy (the last bar):

    entries, exits = rule_signals(bars, {'entry': [...], 'exit': [...],
                                         'entryLogic': 'AND', 'exitLogic': 'OR'})
    met, details = evaluate_last(bars, conditions, 'AND')

`bars` is anything with o / h / l / c / v arrays (the engines' TA / Bars) or a DataFrame with
open / high / low / close / volume columns.

A condition (the builder's JSON, unchanged since the first version):
    {"indicator": "RSI", "params": {"period": 14}, "field": "value",
     "operator": "<", "value": 30}
    {"indicator": "CLOSE", "field": "value", "operator": "crosses_above",
     "compareMode": "indicator", "compareIndicator": "EMA", "compareParams": {"period": 50},
     "compareField": "value"}
    {"indicator": "SMA", "params": {"period": 20}, "field": "value", "operator": "rising",
     "lookback": 5}

Operators: > < >= <= (== is |a - b| < 1e-4), between (value .. value2), crosses_above /
crosses_below (previous bar on or below / above, this bar strictly past), crossed_above_within /
crossed_below_within (a cross in the last `lookback` bars), rising / falling (strictly up / down
over the last `lookback` bars).

Every indicator is causal (bar t uses bars <= t) and NaN until it has its whole window; a
condition on a NaN is False - no warm-up value is invented (the old `fillna=True` / `bfill()`
did, and `bfill` copied later values into earlier bars). The INDICATORS table is the contract
with the builder (AlgoTradingTypes.h algo_indicators()): same ids, parameters, defaults and
fields; a ctest compares the two.
"""

from __future__ import annotations

import copy
from typing import Any, Callable, Dict, List, Sequence, Tuple

import numpy as np

from base.signals import sma as _sma_raw, ema as _ema_raw, rsi_wilder as _rsi_raw


class RulesError(ValueError):
    """A rule the evaluator cannot read (unknown indicator / field / operator, bad parameter)."""


# ── bars ─────────────────────────────────────────────────────────────────────

class _Bars:
    __slots__ = ('o', 'h', 'l', 'c', 'v', 'n')

    def __init__(self, src: Any):
        if hasattr(src, 'c') and hasattr(src, 'h'):
            get = lambda k: getattr(src, k)  # noqa: E731
            cols = ('o', 'h', 'l', 'c', 'v')
        else:
            get = lambda k: src[k]  # noqa: E731
            cols = ('open', 'high', 'low', 'close', 'volume')
        arrs = []
        for k in cols:
            try:
                a = get(k)
            except (KeyError, AttributeError):
                a = None
            arrs.append(None if a is None else np.asarray(getattr(a, 'to_numpy', lambda: a)(), dtype=float))
        o, h, l, c, v = arrs
        if c is None:
            raise RulesError('The bars have no close prices.')
        self.c = c
        self.o = c if o is None else o
        self.h = c if h is None else h
        self.l = c if l is None else l
        self.v = np.zeros(len(c)) if v is None else v
        self.n = len(c)


# ── building blocks (all NaN-aware: a series may start with NaN) ─────────────

def _from_first(fn: Callable[..., np.ndarray], x: np.ndarray, *args) -> np.ndarray:
    """Run `fn` on x from its first finite value on (a series that starts in warm-up)."""
    out = np.full(len(x), np.nan)
    ok = np.flatnonzero(np.isfinite(x))
    if not len(ok):
        return out
    i0 = int(ok[0])
    out[i0:] = fn(x[i0:], *args)
    return out


def sma(x, n):
    return _from_first(_sma_raw, np.asarray(x, dtype=float), int(n))


def ema(x, n):
    return _from_first(_ema_raw, np.asarray(x, dtype=float), int(n))


def rma(x, n):
    """Wilder's smoothing (alpha 1/n), seeded with the mean of the first n values."""
    def _r(v, n):
        out = np.full(len(v), np.nan)
        if len(v) < n:
            return out
        import pandas as pd
        seed = float(np.mean(v[:n]))
        out[n - 1:] = pd.Series(np.concatenate([[seed], v[n:]])).ewm(alpha=1.0 / n, adjust=False).mean().to_numpy()
        return out
    return _from_first(_r, np.asarray(x, dtype=float), int(n))


def wma(x, n):
    def _w(v, n):
        out = np.full(len(v), np.nan)
        if len(v) < n:
            return out
        w = np.arange(1, n + 1, dtype=float)
        out[n - 1:] = np.convolve(v, w[::-1], mode='valid') / w.sum()
        return out
    return _from_first(_w, np.asarray(x, dtype=float), int(n))


def _rolling(x, n, how: str):
    import pandas as pd
    r = pd.Series(np.asarray(x, dtype=float)).rolling(int(n), min_periods=int(n))
    return getattr(r, how)().to_numpy()


def _rolling_std(x, n):
    import pandas as pd
    return pd.Series(np.asarray(x, dtype=float)).rolling(int(n), min_periods=int(n)).std(ddof=0).to_numpy()


def _shift(x, k: int):
    x = np.asarray(x, dtype=float)
    out = np.full(len(x), np.nan)
    if k <= 0:
        return x.copy()
    if k < len(x):
        out[k:] = x[:-k]
    return out


def _div(a, b):
    with np.errstate(divide='ignore', invalid='ignore'):
        return np.where(b != 0, a / b, np.nan)


def true_range(b: _Bars):
    pc = _shift(b.c, 1)
    tr = np.fmax(b.h - b.l, np.fmax(np.abs(b.h - pc), np.abs(b.l - pc)))
    tr[0] = b.h[0] - b.l[0]
    return tr


def atr(b: _Bars, n):
    return rma(true_range(b), n)


# ── indicators: id -> (category, [(param, default)], [fields], compute) ──────

def _i(p: Dict[str, Any], k: str, lo: int = 1) -> int:
    v = p[k]
    try:
        f = float(v)
    except (TypeError, ValueError):
        raise RulesError(f'Parameter {k} must be a number, not {v!r}.') from None
    if not np.isfinite(f) or f != int(f) or int(f) < lo:
        raise RulesError(f'Parameter {k} must be a whole number of at least {lo}, not {v!r}.')
    return int(f)


def _f(p: Dict[str, Any], k: str) -> float:
    v = p[k]
    try:
        f = float(v)
    except (TypeError, ValueError):
        raise RulesError(f'Parameter {k} must be a number, not {v!r}.') from None
    if not np.isfinite(f) or f <= 0:
        raise RulesError(f'Parameter {k} must be above 0, not {v!r}.')
    return f


def _macd(b, p):
    f, s, g = _i(p, 'fast'), _i(p, 'slow', 2), _i(p, 'signal')
    if f >= s:
        raise RulesError('MACD: the fast period must be shorter than the slow one.')
    line = ema(b.c, f) - ema(b.c, s)
    sig = ema(line, g)
    return {'line': line, 'signal_line': sig, 'histogram': line - sig}


def _stoch(b, p):
    k_n, d_n = _i(p, 'k_period'), _i(p, 'd_period')
    hh, ll = _rolling(b.h, k_n, 'max'), _rolling(b.l, k_n, 'min')
    k = 100.0 * _div(b.c - ll, hh - ll)
    return {'k': k, 'd': sma(k, d_n)}


def _cci(b, p):
    n = _i(p, 'period')
    tp = (b.h + b.l + b.c) / 3.0
    m = _rolling(tp, n, 'mean')
    md = np.full(b.n, np.nan)
    if b.n >= n:
        from numpy.lib.stride_tricks import sliding_window_view
        w = sliding_window_view(tp, n)
        md[n - 1:] = np.mean(np.abs(w - w.mean(axis=1, keepdims=True)), axis=1)
    return {'value': _div(tp - m, 0.015 * md)}


def _willr(b, p):
    n = _i(p, 'period')
    hh, ll = _rolling(b.h, n, 'max'), _rolling(b.l, n, 'min')
    return {'value': -100.0 * _div(hh - b.c, hh - ll)}


def _mfi(b, p):
    n = _i(p, 'period')
    tp = (b.h + b.l + b.c) / 3.0
    mf = tp * b.v
    d = np.diff(tp, prepend=np.nan)
    pos = np.where(d > 0, mf, 0.0)
    neg = np.where(d < 0, mf, 0.0)
    pos[0] = neg[0] = np.nan  # the first bar has no previous typical price
    ps, ns = _rolling(pos, n, 'sum'), _rolling(neg, n, 'sum')
    with np.errstate(divide='ignore', invalid='ignore'):
        v = np.where(ns == 0, np.where(ps > 0, 100.0, 50.0), 100.0 - 100.0 / (1.0 + ps / ns))
    v[~(np.isfinite(ps) & np.isfinite(ns))] = np.nan
    return {'value': v}


def _roc(b, p):
    n = _i(p, 'period')
    prev = _shift(b.c, n)
    return {'value': 100.0 * _div(b.c - prev, prev)}


def _adx(b, p):
    n = _i(p, 'period')
    up = b.h - _shift(b.h, 1)
    dn = _shift(b.l, 1) - b.l
    pdm = np.where((up > dn) & (up > 0), up, 0.0)
    mdm = np.where((dn > up) & (dn > 0), dn, 0.0)
    tr = true_range(b)
    pdm[0] = mdm[0] = tr[0] = np.nan  # no previous bar
    s_tr, s_p, s_m = rma(tr, n), rma(pdm, n), rma(mdm, n)
    pdi, mdi = 100.0 * _div(s_p, s_tr), 100.0 * _div(s_m, s_tr)
    dx = 100.0 * _div(np.abs(pdi - mdi), pdi + mdi)
    return {'value': rma(dx, n), 'plus_di': pdi, 'minus_di': mdi}


def _supertrend(b, p):
    n, m = _i(p, 'period'), _f(p, 'multiplier')
    a = atr(b, n)
    src = (b.h + b.l) / 2.0
    up_raw, dn_raw = src - m * a, src + m * a
    val = np.full(b.n, np.nan)
    dirn = np.full(b.n, np.nan)
    up = dn = np.nan
    trend = 1.0
    for t in range(b.n):
        if not np.isfinite(a[t]):
            continue
        u, d = up_raw[t], dn_raw[t]
        if np.isfinite(up) and b.c[t - 1] > up:
            u = max(u, up)
        if np.isfinite(dn) and b.c[t - 1] < dn:
            d = min(d, dn)
        if np.isfinite(up):  # not the first valid bar: the trend can flip
            if trend < 0 and b.c[t] > dn:
                trend = 1.0
            elif trend > 0 and b.c[t] < up:
                trend = -1.0
        up, dn = u, d
        val[t] = up if trend > 0 else dn
        dirn[t] = trend
    return {'value': val, 'direction': dirn}


def _aroon(b, p):
    n = _i(p, 'period')
    up = np.full(b.n, np.nan)
    down = np.full(b.n, np.nan)
    if b.n > n:
        from numpy.lib.stride_tricks import sliding_window_view
        wh, wl = sliding_window_view(b.h, n + 1), sliding_window_view(b.l, n + 1)
        # bars since the highest high / lowest low within the last n+1 bars; on a tie the
        # earlier bar counts (argmax / argmin take the first), as in the `ta` package
        since_h = n - np.argmax(wh, axis=1)
        since_l = n - np.argmin(wl, axis=1)
        up[n:] = 100.0 * (n - since_h) / n
        down[n:] = 100.0 * (n - since_l) / n
    return {'up': up, 'down': down}


def _ichimoku(b, p):
    t_n, k_n, s_n = _i(p, 'tenkan'), _i(p, 'kijun'), _i(p, 'senkou')
    mid = lambda n: (_rolling(b.h, n, 'max') + _rolling(b.l, n, 'min')) / 2.0  # noqa: E731
    tenkan, kijun = mid(t_n), mid(k_n)
    # The cloud is drawn kijun bars ahead: the span in force at bar t was computed at t - kijun.
    return {'tenkan_sen': tenkan, 'kijun_sen': kijun,
            'senkou_a': _shift((tenkan + kijun) / 2.0, k_n), 'senkou_b': _shift(mid(s_n), k_n)}


def _bollinger(b, p):
    n, k = _i(p, 'period', 2), _f(p, 'std_dev')
    mid = _rolling(b.c, n, 'mean')
    sd = _rolling_std(b.c, n)
    upper, lower = mid + k * sd, mid - k * sd
    return {'upper': upper, 'middle': mid, 'lower': lower,
            'width': _div(upper - lower, mid), 'pct_b': _div(b.c - lower, upper - lower)}


def _keltner(b, p):
    n, m = _i(p, 'period'), _f(p, 'multiplier')
    mid = ema(b.c, n)
    a = atr(b, n)
    return {'upper': mid + m * a, 'middle': mid, 'lower': mid - m * a}


def _donchian(b, p):
    n = _i(p, 'period')
    return {'upper': _rolling(b.h, n, 'max'), 'lower': _rolling(b.l, n, 'min')}


def _obv(b, p):
    d = np.sign(np.diff(b.c, prepend=b.c[0] if b.n else 0.0))
    return {'value': np.cumsum(d * b.v)}


def _cmf(b, p):
    n = _i(p, 'period')
    mfm = np.where(b.h != b.l, _div((b.c - b.l) - (b.h - b.c), b.h - b.l), 0.0)
    return {'value': _div(_rolling(mfm * b.v, n, 'sum'), _rolling(b.v, n, 'sum'))}


def _vwap(b, p):
    # Over the last `period` bars, not from the first bar loaded: a cumulative VWAP depends on
    # where the history starts, so a scan and a backtest would read different values on one bar.
    n = _i(p, 'period')
    tp = (b.h + b.l + b.c) / 3.0
    return {'value': _div(_rolling(tp * b.v, n, 'sum'), _rolling(b.v, n, 'sum'))}


def _dema(b, p):
    n = _i(p, 'period')
    e1 = ema(b.c, n)
    return 2.0 * e1 - ema(e1, n)


def _tema(b, p):
    n = _i(p, 'period')
    e1 = ema(b.c, n)
    e2 = ema(e1, n)
    return 3.0 * e1 - 3.0 * e2 + ema(e2, n)


def _one(fn):
    return lambda b, p: {'value': fn(b, p)}


INDICATORS: Dict[str, Tuple[str, List[Tuple[str, float]], List[str], Callable]] = {
    'CLOSE': ('stock', [], ['value'], _one(lambda b, p: b.c)),
    'OPEN': ('stock', [], ['value'], _one(lambda b, p: b.o)),
    'HIGH': ('stock', [], ['value'], _one(lambda b, p: b.h)),
    'LOW': ('stock', [], ['value'], _one(lambda b, p: b.l)),
    'VOLUME': ('stock', [], ['value'], _one(lambda b, p: b.v)),
    'VWAP': ('stock', [('period', 20)], ['value'], _vwap),
    'SMA': ('ma', [('period', 20)], ['value'], _one(lambda b, p: sma(b.c, _i(p, 'period')))),
    'EMA': ('ma', [('period', 20)], ['value'], _one(lambda b, p: ema(b.c, _i(p, 'period')))),
    'WMA': ('ma', [('period', 20)], ['value'], _one(lambda b, p: wma(b.c, _i(p, 'period')))),
    'DEMA': ('ma', [('period', 20)], ['value'], _one(_dema)),
    'TEMA': ('ma', [('period', 20)], ['value'], _one(_tema)),
    'RSI': ('momentum', [('period', 14)], ['value'], _one(lambda b, p: _rsi_raw(b.c, _i(p, 'period')))),
    'MACD': ('momentum', [('fast', 12), ('slow', 26), ('signal', 9)], ['line', 'signal_line', 'histogram'], _macd),
    'STOCHASTIC': ('momentum', [('k_period', 14), ('d_period', 3)], ['k', 'd'], _stoch),
    'CCI': ('momentum', [('period', 20)], ['value'], _cci),
    'WILLIAMS_R': ('momentum', [('period', 14)], ['value'], _willr),
    'MFI': ('momentum', [('period', 14)], ['value'], _mfi),
    'ROC': ('momentum', [('period', 12)], ['value'], _roc),
    'ADX': ('trend', [('period', 14)], ['value', 'plus_di', 'minus_di'], _adx),
    'SUPERTREND': ('trend', [('period', 10), ('multiplier', 3.0)], ['value', 'direction'], _supertrend),
    'AROON': ('trend', [('period', 25)], ['up', 'down'], _aroon),
    'ICHIMOKU': ('trend', [('tenkan', 9), ('kijun', 26), ('senkou', 52)],
                 ['tenkan_sen', 'kijun_sen', 'senkou_a', 'senkou_b'], _ichimoku),
    'ATR': ('volatility', [('period', 14)], ['value'], _one(lambda b, p: atr(b, _i(p, 'period')))),
    'BOLLINGER': ('volatility', [('period', 20), ('std_dev', 2.0)], ['upper', 'middle', 'lower', 'width', 'pct_b'],
                  _bollinger),
    'KELTNER': ('volatility', [('period', 20), ('multiplier', 2.0)], ['upper', 'middle', 'lower'], _keltner),
    'DONCHIAN': ('volatility', [('period', 20)], ['upper', 'lower'], _donchian),
    'OBV': ('volume', [], ['value'], _obv),
    'CMF': ('volume', [('period', 20)], ['value'], _cmf),
}

OPERATORS = ('>', '<', '>=', '<=', '==', 'between', 'crosses_above', 'crosses_below',
             'crossed_above_within', 'crossed_below_within', 'rising', 'falling')


def catalogue() -> List[Dict[str, Any]]:
    """The indicator table as JSON (the builder's contract)."""
    return [{'id': k, 'category': c, 'params': [{'name': n, 'default': d} for n, d in ps], 'fields': list(fs)}
            for k, (c, ps, fs, _) in INDICATORS.items()]


# ── evaluation ───────────────────────────────────────────────────────────────

class _Cache:
    def __init__(self, bars: _Bars):
        self.bars = bars
        self.memo: Dict[Tuple, Dict[str, np.ndarray]] = {}

    def series(self, ind: Any, params: Any, field: Any) -> np.ndarray:
        iid = str(ind or '').strip().upper()
        if iid not in INDICATORS:
            raise RulesError(f'Unknown indicator {ind!r}.')
        _, spec, fields, fn = INDICATORS[iid]
        given = params if isinstance(params, dict) else {}
        p = {n: given.get(n, d) for n, d in spec}
        unknown = sorted(set(given) - {n for n, _ in spec})
        if unknown:
            raise RulesError(f'{iid} has no parameter {", ".join(unknown)} (it takes '
                             f'{", ".join(n for n, _ in spec) or "none"}).')
        fld = str(field or 'value')
        if fld not in fields:
            raise RulesError(f'{iid} has no field {fld!r} (it has {", ".join(fields)}).')
        key = (iid, tuple(sorted((k, float(v) if isinstance(v, (int, float)) else str(v)) for k, v in p.items())))
        if key not in self.memo:
            self.memo[key] = fn(self.bars, p)
        return np.asarray(self.memo[key][fld], dtype=float)


def _lookback(cond: Dict[str, Any]) -> int:
    try:
        n = int(float(cond.get('lookback', 5)))
    except (TypeError, ValueError):
        raise RulesError(f'lookback must be a whole number, not {cond.get("lookback")!r}.') from None
    if n < 2:
        raise RulesError('lookback must be at least 2 bars.')
    return n


def _number(cond: Dict[str, Any], key: str) -> float:
    v = cond.get(key)
    try:
        f = float(v)
    except (TypeError, ValueError):
        raise RulesError(f'The condition needs a number for {key}, not {v!r}.') from None
    if not np.isfinite(f):
        raise RulesError(f'The condition needs a finite number for {key}.')
    return f


def _rolling_all(ok: np.ndarray, k: int) -> np.ndarray:
    """True where the last k values of `ok` are all True."""
    out = np.zeros(len(ok), dtype=bool)
    if k <= 0 or len(ok) < k:
        return out
    c = np.cumsum(np.insert(ok.astype(np.int64), 0, 0))
    out[k - 1:] = (c[k:] - c[:-k]) == k
    return out


def _rolling_any(ok: np.ndarray, k: int) -> np.ndarray:
    out = np.zeros(len(ok), dtype=bool)
    if k <= 0 or not len(ok):
        return out
    c = np.cumsum(np.insert(ok.astype(np.int64), 0, 0))
    idx = np.arange(1, len(ok) + 1)
    out[:] = (c[idx] - c[np.maximum(idx - k, 0)]) > 0
    return out


def condition_series(cond: Dict[str, Any], cache: _Cache) -> np.ndarray:
    """The condition on every bar (False where an input is NaN)."""
    if not isinstance(cond, dict):
        raise RulesError(f'A condition must be an object, not {cond!r}.')
    op = str(cond.get('operator') or '>').strip()
    if op not in OPERATORS:
        raise RulesError(f'Unknown operator {op!r} (use {", ".join(OPERATORS)}).')
    a = cache.series(cond.get('indicator'), cond.get('params'), cond.get('field'))
    n = len(a)
    if op in ('rising', 'falling'):
        k = _lookback(cond)
        d = np.diff(a, prepend=np.nan)
        step = (d > 0) if op == 'rising' else (d < 0)
        return _rolling_all(step & np.isfinite(d), k - 1)
    if str(cond.get('compareMode') or 'value') == 'indicator':
        if not cond.get('compareIndicator'):
            raise RulesError('compareIndicator is required when compareMode is "indicator".')
        b = cache.series(cond.get('compareIndicator'), cond.get('compareParams'), cond.get('compareField'))
    elif op == 'between':
        lo, hi = _number(cond, 'value'), _number(cond, 'value2')
        lo, hi = min(lo, hi), max(lo, hi)
        with np.errstate(invalid='ignore'):
            return np.isfinite(a) & (a >= lo) & (a <= hi)
    else:
        b = np.full(n, _number(cond, 'value'))
    ok = np.isfinite(a) & np.isfinite(b)
    with np.errstate(invalid='ignore'):
        if op == '>':
            return ok & (a > b)
        if op == '<':
            return ok & (a < b)
        if op == '>=':
            return ok & (a >= b)
        if op == '<=':
            return ok & (a <= b)
        if op == '==':
            return ok & (np.abs(a - b) < 1e-4)
        if op == 'between':  # between two indicators makes no sense
            raise RulesError('between compares with two numbers (value, value2), not an indicator.')
        pa, pb = _shift(a, 1), _shift(b, 1)
        pok = ok & np.isfinite(pa) & np.isfinite(pb)
        above = pok & (pa <= pb) & (a > b)
        below = pok & (pa >= pb) & (a < b)
        if op == 'crosses_above':
            return above
        if op == 'crosses_below':
            return below
        k = _lookback(cond)
        return _rolling_any(above if op == 'crossed_above_within' else below, k)


def _conditions(items: Any) -> Tuple[List[Dict[str, Any]], str]:
    """A list of conditions; an "AND" / "OR" string inside it (the old scanner format) sets the logic."""
    conds, logic = [], None
    for it in items or []:
        if isinstance(it, str) and it.strip().upper() in ('AND', 'OR'):
            logic = it.strip().upper()
        elif isinstance(it, dict):
            conds.append(it)
        else:
            raise RulesError(f'A condition must be an object, not {it!r}.')
    return conds, logic


def _logic(v: Any, default: str) -> str:
    s = str(v or default).strip().upper()
    if s not in ('AND', 'OR'):
        raise RulesError(f'Logic must be AND or OR, not {v!r}.')
    return s


def group_series(items: Any, logic: Any, cache: _Cache) -> np.ndarray:
    conds, inline = _conditions(items)
    lg = _logic(logic or inline, 'AND')
    if not conds:
        return np.zeros(cache.bars.n, dtype=bool)
    out = condition_series(conds[0], cache)
    for c in conds[1:]:
        s = condition_series(c, cache)
        out = (out | s) if lg == 'OR' else (out & s)
    return out


def rule_signals(bars: Any, rules: Dict[str, Any]) -> Tuple[np.ndarray, np.ndarray]:
    """Entry and exit arrays of a rule set (exit rules are optional: stops / the end then close)."""
    if not isinstance(rules, dict):
        raise RulesError('The rules strategy needs params.rules = {entry: [...], exit: [...]}.')
    entry, _ = _conditions(rules.get('entry'))
    if not entry:
        raise RulesError('The rules strategy needs at least one entry condition (write one in STRATEGY › BUILD).')
    cache = _Cache(_Bars(bars))
    ent = group_series(rules.get('entry'), rules.get('entryLogic'), cache)
    ex = group_series(rules.get('exit'), rules.get('exitLogic'), cache)
    return ent, ex


# ── words and a trace: what each condition read on every bar (Strategy Replay) ────────────────

_PRICE = {'CLOSE': 'Close', 'OPEN': 'Open', 'HIGH': 'High', 'LOW': 'Low', 'VOLUME': 'Volume'}
_FIELD_WORDS = {'signal_line': 'signal', 'histogram': 'histogram', 'line': 'line', 'plus_di': '+DI',
                'minus_di': '-DI', 'pct_b': '%B', 'tenkan_sen': 'tenkan', 'kijun_sen': 'kijun',
                'senkou_a': 'span A', 'senkou_b': 'span B'}


def _g(v: Any) -> str:
    try:
        return f'{float(v):g}'
    except (TypeError, ValueError):
        return str(v)


def operand_label(ind: Any, params: Any, field: Any) -> str:
    """'SMA(50)', 'MACD(12, 26, 9) signal', 'Close': an indicator as the builder shows it."""
    iid = str(ind or '').strip().upper()
    if iid in _PRICE:
        return _PRICE[iid]
    spec = INDICATORS.get(iid)
    given = params if isinstance(params, dict) else {}
    nums = ', '.join(_g(given.get(n, d)) for n, d in (spec[1] if spec else []))
    text = f'{iid}({nums})' if nums else iid
    fld = str(field or 'value')
    if fld != 'value':
        text += ' ' + _FIELD_WORDS.get(fld, fld)
    return text


def describe(cond: Dict[str, Any]) -> str:
    """One condition in words: 'SMA(50) crosses above SMA(200)', 'RSI(14) below 30'."""
    a = operand_label(cond.get('indicator'), cond.get('params'), cond.get('field'))
    op = str(cond.get('operator') or '>').strip()
    if op in ('rising', 'falling'):
        return f'{a} {op} for {_g(cond.get("lookback", 5))} bars'
    if op == 'between':
        return f'{a} between {_g(cond.get("value"))} and {_g(cond.get("value2"))}'
    if str(cond.get('compareMode') or 'value') == 'indicator':
        b = operand_label(cond.get('compareIndicator'), cond.get('compareParams'), cond.get('compareField'))
    else:
        b = _g(cond.get('value'))
    words = {'>': 'above', '<': 'below', '>=': 'at or above', '<=': 'at or below', '==': 'equal to',
             'crosses_above': 'crosses above', 'crosses_below': 'crosses below'}
    if op in words:
        return f'{a} {words[op]} {b}'
    k = _g(cond.get('lookback', 5))
    return f'{a} crossed {"above" if op == "crossed_above_within" else "below"} {b} in the last {k} bars'


_PRICE_SCALE_IDS = ('CLOSE', 'OPEN', 'HIGH', 'LOW', 'VWAP', 'SMA', 'EMA', 'WMA', 'DEMA', 'TEMA', 'ICHIMOKU',
                    'KELTNER', 'DONCHIAN')


def price_scale(ind: Any, field: Any) -> bool:
    """True for a reading in the price's own units (drawn over the price), False for an oscillator,
    a volume or a ratio (drawn in a pane of its own)."""
    iid = str(ind or '').strip().upper()
    fld = str(field or 'value')
    if iid in _PRICE_SCALE_IDS:
        return True
    if iid == 'BOLLINGER':
        return fld in ('upper', 'middle', 'lower')
    return iid == 'SUPERTREND' and fld == 'value'


def _operand(cache: _Cache, ind: Any, params: Any, field: Any) -> Dict[str, Any]:
    return {'label': operand_label(ind, params, field), 'indicator': str(ind or '').strip().upper(),
            'price': price_scale(ind, field), 'values': cache.series(ind, params, field)}


def trace(bars: Any, rules: Dict[str, Any]) -> Dict[str, Any]:
    """Every condition of a rule set on every bar, as rule_signals reads it:
    {'conditions': [{'side': 'entry'|'exit', 'text', 'operator', 'lookback', 'a': operand, 'b': operand | None,
    'levels': [numbers] | None, 'met': bool array}], 'entryLogic', 'exitLogic', 'entry', 'exit'}.
    An operand is {'label', 'indicator', 'price' (drawn over the price), 'values'}. 'entry' / 'exit'
    are rule_signals' own arrays."""
    ent, ex = rule_signals(bars, rules)
    cache = _Cache(_Bars(bars))
    out: List[Dict[str, Any]] = []
    logic = {}
    for side in ('entry', 'exit'):
        conds, inline = _conditions(rules.get(side))
        logic[side] = _logic(rules.get(side + 'Logic') or inline, 'AND')
        for c in conds:
            op = str(c.get('operator') or '>').strip()
            a = _operand(cache, c.get('indicator'), c.get('params'), c.get('field'))
            b, levels = None, None
            if op in ('rising', 'falling'):
                pass
            elif op == 'between':
                levels = sorted([_number(c, 'value'), _number(c, 'value2')])
            elif str(c.get('compareMode') or 'value') == 'indicator':
                b = _operand(cache, c.get('compareIndicator'), c.get('compareParams'), c.get('compareField'))
            else:
                levels = [_number(c, 'value')]
            out.append({'side': side, 'text': describe(c), 'operator': op, 'lookback': _lookback(c)
                        if op in _LOOKBACK_OPS else None, 'a': a, 'b': b, 'levels': levels,
                        'met': condition_series(c, cache)})
    return {'conditions': out, 'entryLogic': logic['entry'], 'exitLogic': logic['exit'], 'entry': ent, 'exit': ex}


def evaluate_last(bars: Any, items: Any, logic: Any = None) -> Tuple[bool, List[Dict[str, Any]]]:
    """The conditions on the last bar: (met, one detail per condition with the values it read)."""
    cache = _Cache(_Bars(bars))
    conds, inline = _conditions(items)
    lg = _logic(logic or inline, 'AND')
    details = []
    for c in conds:
        d: Dict[str, Any] = {'indicator': c.get('indicator'), 'field': c.get('field', 'value'),
                             'operator': c.get('operator', '>')}
        try:
            s = condition_series(c, cache)
            d['met'] = bool(s[-1]) if len(s) else False
            v = cache.series(c.get('indicator'), c.get('params'), c.get('field'))
            d['computed_value'] = float(v[-1]) if len(v) and np.isfinite(v[-1]) else None
            if str(c.get('compareMode') or 'value') == 'indicator':
                t = cache.series(c.get('compareIndicator'), c.get('compareParams'), c.get('compareField'))
                d['target'] = float(t[-1]) if len(t) and np.isfinite(t[-1]) else None
            else:
                d['target'] = c.get('value')
        except RulesError as e:
            d['met'] = False
            d['error'] = str(e)
        details.append(d)
    flags = [d['met'] for d in details]
    met = bool(flags) and (any(flags) if lg == 'OR' else all(flags))
    return met, details


def _synthetic(n: int) -> Dict[str, np.ndarray]:
    t = np.arange(n, dtype=float)
    c = 100.0 + np.sin(t / 7.0) * 5.0 + t * 0.05
    return {'open': c, 'high': c + 1.0, 'low': c - 1.0, 'close': c, 'volume': np.full(n, 1e6)}


def validate(rules: Dict[str, Any]) -> None:
    """Raise RulesError for a rule set that cannot run (names, fields, parameters, operators)."""
    rule_signals(_synthetic(50), rules)


def warmup(rules: Dict[str, Any]) -> int:
    """Bars before the rule set's first possible signal: the longest indicator warm-up its conditions
    read (+1 for a cross, + lookback for within / rising / falling). 0 for a set that cannot run."""
    try:
        conds = [c for k in ('entry', 'exit') for c in _conditions((rules or {}).get(k))[0]]
    except RulesError:
        return 0
    need = 0
    n = 64
    while True:
        cache = _Cache(_Bars(_synthetic(n)))
        try:
            for c in conds:
                reads = [(c.get('indicator'), c.get('params'), c.get('field'))]
                if str(c.get('compareMode') or 'value') == 'indicator':
                    reads.append((c.get('compareIndicator'), c.get('compareParams'), c.get('compareField')))
                firsts = []
                for ind, prm, fld in reads:
                    v = cache.series(ind, prm, fld)
                    ok = np.flatnonzero(np.isfinite(v))
                    firsts.append(int(ok[0]) if len(ok) else n)
                first = max(firsts or [0])
                op = str(c.get('operator') or '>')
                if op in ('crosses_above', 'crosses_below'):
                    first += 1
                elif op in ('crossed_above_within', 'crossed_below_within', 'rising', 'falling'):
                    first += _lookback(c) if op.startswith('crossed') else _lookback(c) - 1
                need = max(need, first)
        except RulesError:
            return 0
        if need < n - 1 or n >= 1 << 16:
            return int(min(need, n))
        n *= 4


__all__: Sequence[str] = ('INDICATORS', 'OPERATORS', 'RulesError', 'catalogue', 'rule_signals',
                          'evaluate_last', 'validate', 'warmup', 'condition_series', 'group_series', 'trace',
                          'describe', 'operand_label', 'price_scale')


# ── tunable numbers: a rule set's parameters for optimisation / walk-forward ──────────────────

KNOB_PREFIX = 'rule.'
_SIDE_NAME = {'entry': 'Buy', 'exit': 'Sell'}
_LEVEL_OPS = ('>', '<', '>=', '<=', '==', 'crosses_above', 'crosses_below', 'crossed_above_within',
              'crossed_below_within')
_LOOKBACK_OPS = ('crossed_above_within', 'crossed_below_within', 'rising', 'falling')


def _param_knobs(kid: str, label: str, ind: Any, params: Any) -> List[Dict[str, Any]]:
    spec = INDICATORS.get(str(ind or '').upper())
    if not spec or not isinstance(params, dict):
        return []
    out = []
    for name, dflt in spec[1]:
        if name not in params:
            continue
        try:
            v = float(params[name])
        except (TypeError, ValueError):
            continue
        is_int = not isinstance(dflt, float)
        out.append({'id': f'{kid}.{name}', 'label': f'{label} {name.replace("_", " ")}',
                    'type': 'int' if is_int else 'float', 'default': int(v) if is_int else v,
                    'min': 1 if is_int else 0.01, 'max': max(500, 4 * v) if is_int else max(10.0, 4 * v),
                    'step': 1 if is_int else 0.1})
    return out


def knobs(rules: Any) -> List[Dict[str, Any]]:
    """Every number in a rule set that a search can vary, as flat parameters: an indicator's
    parameters ("rule.entry.0.period"), the indicator it is compared with ("rule.entry.0.cmp.period"),
    the level ("rule.entry.0.value", "value2" for between) and the lookback. Index = the condition's
    position among the side's conditions. `resolve` applies such parameters to the rule set."""
    out: List[Dict[str, Any]] = []
    for side in ('entry', 'exit'):
        try:
            conds = _conditions((rules or {}).get(side) if isinstance(rules, dict) else None)[0]
        except RulesError:
            continue
        for i, c in enumerate(conds):
            kid, who = f'{KNOB_PREFIX}{side}.{i}', f'{_SIDE_NAME[side]} {i + 1}:'
            ind = str(c.get('indicator') or '').upper()
            out += _param_knobs(kid, f'{who} {ind}', ind, c.get('params'))
            op = str(c.get('operator') or '>').strip()
            if op in _LOOKBACK_OPS and c.get('lookback') is not None:
                out.append({'id': f'{kid}.lookback', 'label': f'{who} lookback', 'type': 'int',
                            'default': int(float(c['lookback'])), 'min': 2, 'max': 250, 'step': 1})
            if op in ('rising', 'falling'):
                continue
            if str(c.get('compareMode') or 'value') == 'indicator':
                cmp = str(c.get('compareIndicator') or '').upper()
                out += _param_knobs(f'{kid}.cmp', f'{who} vs {cmp}', cmp, c.get('compareParams'))
                continue
            for key, what in (('value', 'level'), ('value2', 'upper level')):
                if key == 'value2' and op != 'between':
                    break
                if key == 'value' and op not in _LEVEL_OPS + ('between',):
                    break
                try:
                    v = float(c.get(key))
                except (TypeError, ValueError):
                    continue
                if not np.isfinite(v):
                    continue
                span = max(abs(v), 1.0)
                out.append({'id': f'{kid}.{key}', 'label': f'{who} {ind} {what}', 'type': 'float', 'default': v,
                            'min': v - 10 * span, 'max': v + 10 * span, 'step': 0.01})
    return out


def resolve(params: Any) -> Any:
    """params['rules'] with the flat "rule.…" parameters of a search applied (a copy; the original is
    returned when there are none). An id that names no number of the rule set is a RulesError."""
    rules = (params or {}).get('rules') if isinstance(params, dict) else None
    over = {k: v for k, v in (params or {}).items() if isinstance(k, str) and k.startswith(KNOB_PREFIX)} \
        if isinstance(params, dict) else {}
    if not over:
        return rules
    known = {k['id']: k for k in knobs(rules)}
    out = copy.deepcopy(rules)
    for key, v in over.items():
        if key not in known:
            raise RulesError(f'{key} is not a number of this rule set.')
        side, idx, *rest = key[len(KNOB_PREFIX):].split('.')
        cond = _conditions(out.get(side))[0][int(idx)]
        if known[key]['type'] == 'int':
            v = int(round(float(v)))
        if rest[0] == 'cmp':
            cond['compareParams'] = dict(cond.get('compareParams') or {}, **{rest[1]: v})
        elif rest[0] in ('value', 'value2', 'lookback'):
            cond[rest[0]] = v
        else:
            cond['params'] = dict(cond.get('params') or {}, **{rest[0]: v})
    return out
