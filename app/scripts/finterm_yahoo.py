"""
Yahoo daily / intraday bars for the AI Quant Lab and Analytics scripts, from ONE cache.

    import finterm_yahoo as fy
    fy.download(["SPY", "QQQ"], start="2020-01-01", end="2024-01-01", auto_adjust=True)
    fy.ticker_history("AAPL", period="2y", auto_adjust=True)
    fy.yf()   # the yfinance module (for callers that need its exception types)

download / ticker_history have yfinance's shapes (yf.download's (Price, Ticker) MultiIndex,
Ticker.history's flat frame) but are served by the backtesting price store
(Analytics/backtesting/base/price_store.py): one on-disk cache shared with every backtest
engine, fetched one symbol at a time with Ticker.history. Nothing here calls yf.download, whose
concurrent calls hand one caller another caller's tickers.

Adapted from FinceptTerminal's scripts/fincept_yahoo.py (AGPL-3.0): the frame / download /
ticker_history slice, on finterm's store and its freshness rule (FINTERM_PRICE_CACHE_TTL_S).
"""

from __future__ import annotations

import os
import re
import sys
import threading
from datetime import date, datetime, timedelta, timezone

_HERE = os.path.dirname(os.path.abspath(__file__))
_store_obj = None
_store_lock = threading.Lock()


def _price_store_module():
    bt = os.path.join(_HERE, "Analytics", "backtesting")
    if bt not in sys.path:
        sys.path.append(bt)
    from base import price_store
    return price_store


def yf():
    """The yfinance module."""
    import yfinance as yf_mod
    return yf_mod


def store():
    """The process's price store (the files every backtest engine reads)."""
    global _store_obj
    if _store_obj is None:
        with _store_lock:
            if _store_obj is None:
                _store_obj = _price_store_module().PriceStore()
    return _store_obj


def bars(symbols, start, end, interval="1d", adjust="split+dividend", refresh=False):
    if isinstance(symbols, str):
        symbols = [symbols]
    return store().get(list(symbols), start, end, interval=interval, adjust=adjust, refresh=refresh,
                       progress=False)


_PERIOD_RE = re.compile(r"^(\d+)(d|wk|mo|y)$")


def period_start(period, today=None):
    """(start date, session count) for a Yahoo period string: 'Nd' counts trading sessions,
    'Nwk' / 'Nmo' / 'Ny' are calendar spans, 'ytd' is Jan 1, 'max' 1900-01-01."""
    today = today or date.today()
    p = str(period or "1mo").strip().lower()
    if p == "max":
        return date(1900, 1, 1), None
    if p == "ytd":
        return date(today.year, 1, 1), None
    m = _PERIOD_RE.match(p)
    if not m:
        raise ValueError(f"invalid period {period!r}")
    n, unit = int(m.group(1)), m.group(2)
    if unit == "d":
        return today - timedelta(days=int(n * 7 / 5) + 10), n
    if unit == "wk":
        return today - timedelta(days=7 * n), None
    if unit == "mo":
        y, mo = today.year, today.month - n
        while mo <= 0:
            mo += 12
            y -= 1
        return date(y, mo, min(today.day, 28)), None
    return date(today.year - n, today.month, min(today.day, 28)), None


def _localize(idx, tz_name):
    """tz-naive exchange wall times -> tz-aware (exchange zone; UTC when unknown)."""
    try:
        return idx.tz_localize(tz_name or "UTC", ambiguous="NaT", nonexistent="shift_forward")
    except Exception:
        return idx.tz_localize("UTC")


def _as_date(v):
    return v if isinstance(v, date) and not isinstance(v, datetime) else date.fromisoformat(str(v)[:10])


def frame(symbol, period=None, interval="1d", start=None, end=None, adjust="split+dividend"):
    """(DataFrame, provenance) of one symbol: tz-naive exchange wall-time index; columns Open High
    Low Close Volume (+ Dividends Splits for adjust='none'). Raises price_store.PriceDataError."""
    ps = _price_store_module()
    today = datetime.now(timezone.utc).date()
    sessions = None
    if start is None:
        s, sessions = period_start(period or "1mo", today)
    else:
        s = _as_date(start)
    e = today if end is None else _as_date(end)
    if e < s:
        e = s
    res = bars([symbol], s, e, interval=interval, adjust=adjust)
    sym = ps.normalize_symbol(symbol)
    if sym in res.errors:
        raise res.errors[sym]
    df = res.frames[sym]
    prov = res.provenance[sym]
    if sessions:
        days = df.index.normalize().unique()
        if len(days) > sessions:
            df = df[df.index >= days[-sessions]]
    return df, prov


def _split_adjusted_actions(raw):
    """(dividends per share in today's split-adjusted units, split ratio with 0 = none) from an
    adjust='none' frame (yfinance's Dividends / Stock Splits convention)."""
    import numpy as np
    spl = raw["Splits"].astype(float).to_numpy()
    after = np.ones(len(spl))
    if len(spl) > 1:
        after[:-1] = np.cumprod(spl[::-1])[::-1][1:]
    div = raw["Dividends"].astype(float) / after
    splits = raw["Splits"].astype(float).where(raw["Splits"].astype(float) != 1.0, 0.0)
    return div, splits


def _one(symbol, period, interval, start, end, auto_adjust, actions):
    """One symbol in yfinance's columns (dates index still tz-naive), and its provenance."""
    if auto_adjust:
        df, prov = frame(symbol, period, interval, start, end, "split+dividend")
        out = df[["Open", "High", "Low", "Close", "Volume"]].copy()
    else:
        df, prov = frame(symbol, period, interval, start, end, "split")
        adj, _p = frame(symbol, period, interval, start, end, "split+dividend")
        out = df[["Open", "High", "Low", "Close"]].copy()
        out["Adj Close"] = adj["Close"].reindex(out.index)
        out["Volume"] = df["Volume"]
    if actions:
        raw, _p2 = frame(symbol, period, interval, start, end, "none")
        div, spl = _split_adjusted_actions(raw)
        out["Dividends"] = div.reindex(out.index).fillna(0.0)
        out["Stock Splits"] = spl.reindex(out.index).fillna(0.0)
    return out, prov


def _exclusive_end(start, end):
    """yfinance's end is exclusive; the store's is inclusive."""
    import pandas as pd
    if start is not None and end is not None:
        return (pd.Timestamp(end) - pd.Timedelta(days=1)).date()
    return end


def ticker_history(symbol, period=None, interval="1d", start=None, end=None, auto_adjust=True, actions=True,
                   **_ignored):
    """yf.Ticker(symbol).history(...) from the cache. An empty frame when Yahoo has nothing (as
    yfinance does); rate limits and network errors raise."""
    import pandas as pd
    ps = _price_store_module()
    try:
        out, prov = _one(symbol, period, interval, start, _exclusive_end(start, end), auto_adjust, actions)
    except ps.PriceDataError as e:
        if e.code in ("RATE_LIMITED", "NETWORK"):
            raise
        return pd.DataFrame(columns=["Open", "High", "Low", "Close", "Volume"])
    out.index = _localize(out.index, prov.get("exchangeTz"))
    out = out[~out.index.isna()]
    out.index.name = "Datetime" if ps.is_intraday(interval) else "Date"
    return out


def download(tickers, start=None, end=None, period=None, interval="1d", auto_adjust=True, actions=False,
             group_by="column", multi_level_index=True, **_ignored):
    """yf.download(...) from the cache: columns (Price, Ticker), or (Ticker, Price) with
    group_by='ticker'. Symbols that failed are all-NaN columns; an empty frame when none has
    bars. Failures are left in yfinance.shared._ERRORS, where yf.download reports them."""
    import pandas as pd
    ps = _price_store_module()
    if isinstance(tickers, str):
        tickers = tickers.replace(",", " ").split()
    tickers = list(dict.fromkeys(str(t).strip() for t in tickers if str(t).strip()))
    if period is None and start is None:
        period = "1mo"
    end = _exclusive_end(start, end)
    intraday = ps.is_intraday(interval)
    errors, frames = {}, {}
    for t in tickers:
        try:
            f, prov = _one(t, period, interval, start, end, auto_adjust, actions)
            if intraday:
                f.index = _localize(f.index, prov.get("exchangeTz")).tz_convert("UTC")
                f = f[~f.index.isna()]
            frames[t] = f
        except ps.PriceDataError as e:
            errors[t.upper()] = str(e)
        except ValueError as e:
            errors[t.upper()] = "No price data found: " + str(e)
    try:
        from yfinance import shared as _sh
        _sh._ERRORS = dict(errors)
    except Exception:
        pass
    fields = ["Open", "High", "Low", "Close", "Volume"] if auto_adjust else \
        ["Open", "High", "Low", "Close", "Adj Close", "Volume"]
    if actions:
        fields += ["Dividends", "Stock Splits"]
    if not any(len(f) for f in frames.values()):
        return pd.DataFrame()
    parts = []
    for t in tickers:
        f = frames.get(t, pd.DataFrame(columns=fields, dtype=float)).reindex(columns=fields)
        f.columns = pd.MultiIndex.from_tuples([(t, c) for c in f.columns], names=["Ticker", "Price"])
        parts.append(f)
    out = pd.concat(parts, axis=1).sort_index()
    out.index.name = "Datetime" if intraday else "Date"
    if group_by != "ticker":
        out = out.swaplevel(0, 1, axis=1)
        out.columns.names = ["Price", "Ticker"]
        out = out.reindex(columns=pd.MultiIndex.from_product([sorted(fields), tickers], names=["Price", "Ticker"]))
    if not multi_level_index and len(tickers) == 1:
        out.columns = out.columns.droplevel(0 if group_by == "ticker" else 1)
    return out
