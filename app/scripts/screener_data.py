"""
Stock screener — universe, metrics and the strategy screens for the SCREENER tab.

    screener_data.py scan '{"min_mcap": 2e9, "force": false}'

stdout: one JSON document. stderr: progress lines, `PROGRESS <done> <total> <text>`.

Where the strategies come from, and what they are worth
-------------------------------------------------------
Read plans/research/screener_research_2026-10.md before changing a rule. In
short: the screens are the published, rule-exact versions of strategies from
investing-competition winners (Minervini, CAN SLIM, Kullamaggie) and from the
academic literature (momentum, Magic Formula, Piotroski, Novy-Marx, Trending
Value, low volatility), Buffett's letters and Lynch's ratio made exact.
Measured on point-in-time S&P 500 membership 2010-2026 none beat the
equal-weighted index with statistical significance but Peter Lynch Value
(t 3.0 on the months it held names, one or two stocks at a time: read
plans/research/lynch_screen_2026-11.md before quoting it). Every strategy
therefore carries its measured record in EVIDENCE, and the tab shows it next
to the list. A screen finds the names a method would look at. It is not
evidence the method pays — do not relabel any of these "winning".

Data
----
- Universe and fundamentals: one TradingView scanner request for every US
  primary common stock above the market-cap floor (incl. a computed Piotroski
  score). TradingView reports ratios as PERCENTAGES; they are converted to the
  app's fraction contract here, at the producer, once.
- Prices: Yahoo daily bars, two years, bulk download in chunks. This runs as
  its own process, so it is the only yfinance user in it and the daemon's
  download gate does not apply; yfinance_data is imported for its split
  repair (the day after a split Yahoo returns the old bars — see
  _repair_unadjusted_splits), which also installs that gate harmlessly.
- Absent is null, never 0. A vendor null that becomes 0.0 is this repo's
  recurring silent-corruption seam: a missing EBIT must not rank, a missing
  ROE must not fail a test it was never measured on.

price_signals() is the single definition of every price metric: the backtest
(plans/research/screener_backtest/backtest.py) imports it, so the numbers on
the evidence card were measured with this code.
"""

import json
import math
import os
import pickle
import re
import sys
import time
from datetime import datetime, timedelta, timezone

import numpy as np
import pandas as pd

from finterm_paths import cache_dir

CACHE_VERSION = 1
PRICE_PERIOD = "3y"   # 252 + 21 bars for 12-1; three years so a spin-off stays in sight (SPIN_DAYS)
CHUNK = 100
TV_URL = "https://scanner.tradingview.com/america/scan"
BENCHMARK = "SPY"

# TradingView column -> (output key, scale). scale 0.01 converts a percentage
# to a fraction; None leaves the value as reported.
TV_COLUMNS = {
    "name": ("tv_name", None),
    "description": ("name", None),
    "sector": ("sector", None),
    "industry": ("industry", None),
    "exchange": ("exchange", None),
    "market_cap_basic": ("mcap", None),
    "enterprise_value_current": ("ev", None),
    "ebit_ttm": ("ebit", None),
    "ebitda_ttm": ("ebitda", None),
    "gross_profit_ttm": ("gross_profit", None),
    "total_assets_fq": ("total_assets", None),
    "total_revenue_ttm": ("revenue", None),
    "net_income_ttm": ("net_income", None),
    "cash_f_operating_activities_ttm": ("ocf", None),
    "total_debt_fq": ("total_debt", None),
    # common shareholders' equity (no minority interest), as the backtest's
    # StockholdersEquity and the P/B's book
    "shrhldrs_equity_fq": ("total_equity", None),
    # the fiscal-year score: Piotroski's tests are on annual statements, as is
    # the SEC backtest; the TTM score differs by several points (KO 9 vs 7)
    "piotroski_f_score_fy": ("piotroski", None),
    # Greenblatt's capital: net working capital + net fixed assets. The scanner
    # has no net PP&E; it is TTM revenue / its fixed-asset turnover, which is a
    # TTM ratio: checked against 10-Q/10-K net PP&E 2026-11-26, XOM within 1%,
    # AAPL 2%, KO 8% (not the 4x a quarterly ratio would give).
    "working_capital_fq": ("working_capital", None),
    "fixed_assets_turnover_fq": ("fa_turnover", None),
    "return_on_invested_capital_fq": ("roic", 0.01),
    "return_on_equity_fq": ("roe", 0.01),
    "gross_margin_ttm": ("gross_margin", 0.01),
    "earnings_per_share_diluted_yoy_growth_fq": ("eps_growth_q", 0.01),
    "earnings_per_share_diluted_yoy_growth_fy": ("eps_growth_fy", 0.01),
    "total_revenue_yoy_growth_ttm": ("rev_growth", 0.01),
    "price_earnings_ttm": ("pe", None),
    "price_book_fq": ("pb", None),
    "price_sales_current": ("ps", None),
    "enterprise_value_ebitda_ttm": ("ev_ebitda", None),
    "dividends_yield_current": ("div_yield", 0.01),
    "buyback_yield": ("buyback_yield", 0.01),
    "average_volume_30d_calc": ("avg_volume_30d", None),
    "earnings_release_next_date": ("next_earnings", None),
    "fiscal_period_end_fy": ("fy_end", None),  # unix: the last day of the newest reported fiscal year
    # today's bar, for intraday refreshes without a Yahoo request per name.
    # TradingView marks it "delayed_streaming_900": 15 minutes behind.
    "open": ("q_open", None),
    "high": ("q_high", None),
    "low": ("q_low", None),
    "close": ("q_close", None),
    "volume": ("q_volume", None),
    "time": ("q_time", None),          # the bar's session open, unix
    "update_time": ("q_update", None),  # when the (delayed) quote was last SENT, unix — not the price's time
    "update_mode": ("q_mode", None),
    "change": ("q_change", 0.01),       # TradingView's own % change vs ITS previous close
}

# Annual histories, newest first (USD; up to 20 fiscal years). Lists, not numbers.
TV_HISTORY = {
    "net_income_fy_h": "ni_h", "free_cash_flow_fy_h": "fcf_h",
    "gross_profit_fy_h": "gp_h", "total_revenue_fy_h": "rev_h",
    "fiscal_period_fy_h": "fy_h",
}

# Sectors where EBIT / enterprise value / gross profit do not mean what the
# formulas assume (Greenblatt excludes both; banks have no gross profit).
NON_OPERATING_SECTORS = {"Finance", "Utilities"}


def log_progress(done, total, text):
    print(f"PROGRESS {done} {total} {text}", file=sys.stderr, flush=True)


def _num(v):
    """A vendor value as a float, or None. Never 0 for absent."""
    if v is None or isinstance(v, bool):
        return None
    try:
        f = float(v)
    except (TypeError, ValueError):
        return None
    return f if math.isfinite(f) else None


# ── Universe + fundamentals ──────────────────────────────────────────────────

def fetch_universe(min_mcap):
    import urllib.request
    payload = {
        "filter": [
            {"left": "market_cap_basic", "operation": "greater", "right": float(min_mcap)},
            {"left": "type", "operation": "equal", "right": "stock"},
            {"left": "subtype", "operation": "equal", "right": "common"},
            {"left": "exchange", "operation": "in_range", "right": ["NASDAQ", "NYSE", "AMEX"]},
        ],
        "columns": list(TV_COLUMNS) + list(TV_HISTORY) + ["is_primary"],
        "sort": {"sortBy": "market_cap_basic", "sortOrder": "desc"},
        "range": [0, 6000],
    }
    req = urllib.request.Request(
        TV_URL, data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json", "User-Agent": "Mozilla/5.0"})
    data = json.loads(urllib.request.urlopen(req, timeout=60).read())
    return parse_universe(data.get("data") or [])


FUND_KEEP_DAYS = 35


def _universe_path(min_mcap):
    # v2: Greenblatt's capital and the fiscal-year F-score — a kept answer
    # without them would empty the Magic Formula when the scanner is down
    return os.path.join(str(cache_dir("screener")), f"universe_v2_{int(min_mcap)}.json")


def _kept_universe(path):
    with open(path, encoding="utf-8") as fh:
        doc = json.load(fh)
    if not (isinstance(doc, dict) and isinstance(doc.get("fund"), dict) and isinstance(doc.get("at"), (int, float))
            and isinstance(doc.get("day"), str) and all(isinstance(r, dict) for r in doc["fund"].values())):
        raise ValueError("not a kept universe")
    return doc


def load_universe(min_mcap, now=None):
    """(fundamentals, the day they are from when they are not today's). The
    scanner is the only source of them and not a public one: its last answer is
    kept, and used for up to FUND_KEEP_DAYS when it does not answer — earnings
    and balance sheets change once a quarter; prices are Yahoo's and today's.
    Raises as fetch_universe does when there is nothing kept."""
    now, path = now or time.time(), _universe_path(min_mcap)
    try:
        fund = fetch_universe(min_mcap)
        if not fund:
            raise ValueError("TradingView scanner returned no stocks")
    except Exception as e:
        try:
            doc = _kept_universe(path)
        except (OSError, ValueError):
            raise e from None
        if now - doc["at"] > FUND_KEEP_DAYS * 86400:
            raise
        print(f"scanner: {type(e).__name__}: {e}; using its answer of {doc['day']}", file=sys.stderr)
        return doc["fund"], doc["day"]
    try:
        kept = _kept_universe(path)["fund"]
    except (OSError, ValueError):
        kept = {}
    if len(fund) < 0.5 * len(kept):
        return fund, None  # a short answer is not worth more than the whole one kept
    try:
        tmp = f"{path}.{os.getpid()}.tmp"
        with open(tmp, "w", encoding="utf-8") as fh:
            json.dump({"at": now, "day": datetime.fromtimestamp(now, _et()).strftime("%Y-%m-%d"), "fund": fund}, fh,
                      default=_clean)
        os.replace(tmp, path)
        old = os.path.join(os.path.dirname(path), f"universe_{int(min_mcap)}.json")  # before v2
        if os.path.exists(old):
            os.remove(old)
    except OSError as e:
        print(f"universe not kept: {e}", file=sys.stderr)
    return fund, None


def age_universe(fund, frames, day):
    """Kept fundamentals of @day at today's prices: market cap and the ratios
    move with the price since the one they were computed at. When that one is
    nowhere near its session's close in today's split-adjusted history a split
    lies between, and the adjusted close stands for it. A name without a close
    of that session (or the few before it) has no market cap, and so no ratio,
    rather than a wrong one."""
    out = {}
    for s, r in fund.items():
        r = dict(r)
        f = frames.get(s)
        c = f["Close"].dropna() if f is not None else pd.Series(dtype=float)
        if len(c) and c.index.tz is not None:
            c = c.tz_localize(None)
        t = r.get("q_time")  # the session of the price, which a fetch before the open predates
        then = pd.Timestamp(datetime.fromtimestamp(t, timezone.utc).astimezone(_et()).date() if t else day)
        at = c[c.index.normalize() <= then] if len(c) else c
        k = None
        if len(at) and (then - at.index[-1].normalize()).days <= 5 and at.iloc[-1] > 0:
            base, was = float(at.iloc[-1]), r.get("q_close")
            if was and 1 / 1.2 < was / base < 1.2:
                base = was
            k = float(c.iloc[-1]) / base
        if k is None:
            for x in ("mcap", "ev", "pe", "pb", "ps", "ev_ebitda", "q_close", "div_yield", "buyback_yield"):
                r[x] = None
        else:
            mcap, ev = r.get("mcap"), r.get("ev")
            if mcap and ev:
                r["ev"] = ev + mcap * (k - 1)
                if r.get("ev_ebitda") is not None and ev > 0:
                    r["ev_ebitda"] *= r["ev"] / ev
            for x in ("mcap", "pe", "pb", "ps"):
                if r.get(x) is not None:
                    r[x] *= k
            for x in ("div_yield", "buyback_yield"):
                if r.get(x) is not None:
                    r[x] /= k
            r["q_close"] = float(c.iloc[-1])
        for x in ("q_open", "q_high", "q_low", "q_volume", "q_time", "q_update", "q_mode", "q_change", "next_earnings"):
            r[x] = None  # that day's quote, not today's
        out[s] = r
    return out


def yahoo_symbol(tv_name):
    """TradingView 'BRK.B' -> Yahoo 'BRK-B'."""
    return tv_name.replace(".", "-").replace("/", "-")


_CLASS_SUFFIX = re.compile(
    r"\s*[-,(]?\s*\b(class|series|cl\.?)\s+[a-z0-9]\b\)?|\s+(ordinary|common)\s+shares?\b",
    re.IGNORECASE)


def company_key(name):
    """'Berkshire Hathaway Inc. Class A' and '... Class B' -> one company."""
    return _CLASS_SUFFIX.sub("", name).strip().lower()


def parse_universe(rows):
    """TradingView scanner rows -> {yahoo symbol: fundamentals dict}.

    One row per company: share classes (GOOG/GOOGL, BRK.A/BRK.B) are the same
    business and would be ranked twice, so the class with the most DOLLAR
    volume is kept (shares traded would favour the cheap class: BRK-A trades
    few shares of $700k). Only companies with a primary US listing count: a
    non-primary row is another class of one of them, or a company listed
    first abroad (Enbridge, Cameco), which is left out. A row without the
    is_primary column counts as primary.
    """
    cols = list(TV_COLUMNS)
    by_company, primary = {}, set()
    for r in rows:
        vals = r.get("d") or []
        rec = {}
        for col, v in zip(cols, vals):
            key, scale = TV_COLUMNS[col]
            if key in ("tv_name", "name", "sector", "industry", "exchange", "q_mode"):
                rec[key] = v if isinstance(v, str) else None
                continue
            f = _num(v)
            rec[key] = f * scale if (f is not None and scale is not None) else f
        for col, v in zip(TV_HISTORY, vals[len(cols):len(cols) + len(TV_HISTORY)]):
            rec[TV_HISTORY[col]] = [_num(x) for x in v] if isinstance(v, list) else None
        is_primary = vals[len(cols) + len(TV_HISTORY)] if len(vals) > len(cols) + len(TV_HISTORY) else True
        if not rec.get("tv_name"):
            continue
        rec["symbol"] = yahoo_symbol(rec["tv_name"])
        company = company_key(rec.get("name") or rec["symbol"])
        if is_primary is not False:
            primary.add(company)
        prev = by_company.get(company)
        # a quoted class beats an unquoted one; between quoted ones the most
        # dollars, between unquoted ones the most shares
        traded = lambda x: (1, (x.get("avg_volume_30d") or 0) * x["q_close"]) if x.get("q_close") \
            else (0, x.get("avg_volume_30d") or 0)
        if prev is None or traded(rec) > traded(prev):
            by_company[company] = rec
    return {rec["symbol"]: rec for company, rec in by_company.items() if company in primary}


# ── Prices ───────────────────────────────────────────────────────────────────

# ── Spin-offs ────────────────────────────────────────────────────────────────
#
# After a spin-off the price, the market cap and the newest balance sheet are
# the smaller company's; the trailing twelve months, the last fiscal year and
# the histories are still the old one's. Corteva after 1 Oct 2026: a $5B market
# cap over $1.3B of earnings, most of them the seed business it had given away,
# read as a P/E of 4 and a place on the Lynch list. Yahoo files the price
# adjustment of a spin-off as a "split" of an odd ratio (CTVA 6.665, FDX 1.241,
# DD 2.39); a real split is a simple fraction.

SPIN_MIN = 1.11    # the parent's price adjusted by at least this: 10% or more of the value left
SPIN_YEAR = 360    # days of the newest fiscal year that must lie after it: a whole one, a 52-week year included
SPIN_DAYS = 820    # when the fiscal year's end is unknown: the longest wait, two years and the annual report
# What still describes one company afterwards: the price side and the newest balance sheet.
SPIN_KEEP = {"tv_name", "name", "sector", "industry", "exchange", "symbol", "mcap", "ev", "total_assets", "total_debt",
             "total_equity", "working_capital", "pb", "avg_volume_30d", "next_earnings", "q_open", "q_high", "q_low",
             "q_close", "q_volume", "q_time", "q_update", "q_mode", "q_change"}


def is_spin_ratio(r):
    """A "split" ratio that is no split: not a simple fraction (2, 1.5, 0.1,
    1.05), and large enough to matter. Under 1 an odd ratio is a spin-off and
    a reverse split in one (HON 0.9535): its size is not known, so it counts.
    A distribution of another share class looks the same (Astronics' Class B,
    1.253) and is left out with them: a name missing, never a wrong ratio."""
    if not (r and math.isfinite(r) and r > 0):
        return False
    big = max(r, 1 / r)
    simple = (round(big * q) / q for q in (1, 2, 3, 4, 5, 10, 20))
    if any(abs(r - (x if r >= 1 else 1 / x)) <= 6e-5 for x in simple):
        return False
    return r < 1 or r >= SPIN_MIN


def spun_off(frames, now=None, fund=None):
    """{symbol: ISO date} of the names whose accounts are still, in part, those
    of the company before a spin-off: until a fiscal year that began after it
    is reported. The last fiscal year is the slowest figure the screens read
    (F-score, yearly EPS growth); the trailing twelve months are clean by then.
    A fixed number of days brought a calendar-year company spun in October back
    two months before its first whole year."""
    day = pd.Timestamp((now or datetime.now(timezone.utc)).astimezone(_et()).date())
    out = {}
    for s, f in frames.items():
        if f is None or "Stock Splits" not in f.columns:
            continue
        x = f["Stock Splits"].fillna(0)
        for t in x.index[x != 0]:
            d = pd.Timestamp(t.date())
            if d > day or not is_spin_ratio(float(x[t])):
                continue
            end = ((fund or {}).get(s) or {}).get("fy_end")
            if (pd.Timestamp(end, unit="s") - d).days < SPIN_YEAR if end else (day - d).days <= SPIN_DAYS:
                out[s] = d.strftime("%Y-%m-%d")
    return out


def _cache_path():
    return os.path.join(str(cache_dir("screener")), f"prices_v{CACHE_VERSION}.pkl")


ET = None


def _et():
    global ET
    if ET is None:
        from zoneinfo import ZoneInfo
        ET = ZoneInfo("America/New_York")
    return ET


def _last_close_utc(now=None):
    """The most recent US cash close (16:15 ET, weekdays) as a UTC instant.

    America/New_York, so DST is right both sides of the change (a fixed
    UTC-4 put the winter close an hour early and cached a 15:15 bar as final).
    Holidays are not modelled: on one the cache refetches and gets the same
    bars, which costs a download and never shows a wrong number.
    """
    now = (now or datetime.now(timezone.utc)).astimezone(_et())
    close = now.replace(hour=16, minute=15, second=0, microsecond=0)
    if now < close:
        close -= timedelta(days=1)
    while close.weekday() >= 5:
        close -= timedelta(days=1)
    return close.astimezone(timezone.utc)


def in_session(now=None):
    """Weekday 09:30-16:15 ET: today's bar is still moving."""
    now = (now or datetime.now(timezone.utc)).astimezone(_et())
    if now.weekday() >= 5:
        return False
    return (now.hour, now.minute) >= (9, 30) and now < now.replace(hour=16, minute=15, second=0, microsecond=0)


def is_fresh(fetched_ts, now=None):
    """Yahoo HISTORY is current once fetched after the last close: it changes
    once a day. During the session today's bar comes from TradingView's quote
    (apply_live_bars), so a mid-session refresh costs no Yahoo request per
    name — before, every name was re-downloaded every 15 minutes."""
    now = now or datetime.now(timezone.utc)
    return fetched_ts >= _last_close_utc(now).timestamp()


def _locked(path):
    """An exclusive advisory lock beside the cache: a universe switch can leave
    two scans running, and both rewrite the same file."""
    import file_lock
    fh = file_lock.open_lock_file(path + ".lock")
    file_lock.lock(fh)
    return fh


def _read_cache(path):
    try:
        with open(path, "rb") as fh:
            c = pickle.load(fh)
        if isinstance(c, dict) and "frames" in c and "fetched" in c:
            return c
    except Exception:
        pass
    return {"frames": {}, "fetched": {}}


def _mtime(path):
    """The file's identity: os.replace installs a new inode on every write, so
    (inode, mtime, size) changes even when two writes share a coarse mtime."""
    try:
        st = os.stat(path)
        return (st.st_ino, st.st_mtime_ns, st.st_size)
    except OSError:
        return None


def _persist(cache, path, state):
    """Merge into the on-disk cache under the lock (newest fetch per symbol
    wins — including over ours, when a concurrent scan fetched later) and write
    atomically. The file is re-read only if another process changed it since
    we last read or wrote it: it holds every universe's frames, and a second
    full unpickle per write was most of a warm refresh's I/O."""
    try:
        lock = _locked(path)
        try:
            if _mtime(path) != state["mtime"]:
                disk = _read_cache(path)
                for s, ts in disk["fetched"].items():
                    if ts > cache["fetched"].get(s, 0) and s in disk["frames"]:
                        cache["frames"][s], cache["fetched"][s] = disk["frames"][s], ts
            tmp = f"{path}.{os.getpid()}.tmp"
            with open(tmp, "wb") as fh:
                pickle.dump(cache, fh)
            os.replace(tmp, path)
            state["mtime"] = _mtime(path)
            state["saved"] = time.time()
        finally:
            import file_lock

            file_lock.unlock(lock)  # before close: Windows frees a closed handle's lock late
            lock.close()
    except Exception as e:
        print(f"price cache not written: {e}", file=sys.stderr)


def load_prices(symbols, force=False, now=None):
    """{symbol: DataFrame(Open, High, Low, Close, Volume, Stock Splits)} for `symbols` + SPY.

    Cached on disk (is_fresh decides); only stale or missing symbols are
    downloaded. The write MERGES under a lock, newest fetch per symbol wins, so
    a concurrent scan's frames are kept rather than overwritten.
    Returns (frames, oldest fetch timestamp among them, count served stale).
    """
    import yfinance as yf
    import yfinance_data as yd

    path = _cache_path()
    # force starts from nothing but must still MERGE on write — the file holds
    # every universe's frames — so it never claims to have read the disk.
    state = {"mtime": None if force else _mtime(path), "saved": time.time()}
    cache = {"frames": {}, "fetched": {}} if force else _read_cache(path)
    want = list(dict.fromkeys(list(symbols) + [BENCHMARK]))
    # Once per close (is_fresh). Measured: Yahoo's cost is the request per
    # name, not the payload — a month of bars took as long as two years (300
    # names: 6.7 s vs 6.2 s) — so an incremental "append the last month" path
    # bought nothing and was removed; 100-name chunks beat 300 (5.6 s vs 13.4 s).
    # (A frame from before the splits were kept is read again.)
    todo = [s for s in want if not is_fresh(cache["fetched"].get(s, 0), now)
            or "Stock Splits" not in cache["frames"][s].columns]
    total = len(todo)
    dirty = False
    for i in range(0, total, CHUNK):
        chunk = todo[i:i + CHUNK]
        log_progress(i, total, f"Downloading prices {i}/{total}")
        try:
            data = yf.download(chunk, period=PRICE_PERIOD, interval="1d", auto_adjust=True,
                               actions=True, group_by="ticker", threads=True, progress=False)
        except Exception as e:
            print(f"download failed for chunk at {i}: {e}", file=sys.stderr)
            continue
        fetched_at = time.time()  # not `now`: that is the caller's clock, a datetime
        for s in chunk:
            frame = _ticker_frame(data, s)
            if frame is None:
                continue
            frame = yd._repair_unadjusted_splits(frame, s)
            keep = frame[["Open", "High", "Low", "Close", "Volume"]].copy()
            keep["Stock Splits"] = frame["Stock Splits"] if "Stock Splits" in frame.columns else 0.0
            cache["frames"][s] = keep
            cache["fetched"][s] = fetched_at
            dirty = True
        # Persist every 90 s, not only at the end: a cold $300M universe can
        # hit the screen's 10-minute timeout, and a kill before a single write
        # threw every chunk away, so each retry started from zero. Time, not
        # chunk count: each write pickles every universe's frames.
        if dirty and time.time() - state["saved"] >= 90:
            _persist(cache, path, state)
            dirty = False
    log_progress(total, total, "Prices ready")
    if dirty:
        _persist(cache, path, state)
    got = {s: cache["frames"][s] for s in want if s in cache["frames"]}
    oldest = min((cache["fetched"].get(s, 0) for s in got), default=0)
    # served from cache although not current: their chunk's download failed
    # (or are from before the splits were kept, so a spin-off would go unseen)
    stale = sorted(s for s in got if not is_fresh(cache["fetched"].get(s, 0), now)
                   or "Stock Splits" not in got[s].columns)
    return got, oldest, stale


def _ticker_frame(data, sym):
    """One ticker's frame from a bulk download. group_by="ticker" returns a
    (Ticker, Price) MultiIndex even for ONE ticker, so look the ticker up on
    either level; a slice is copied before anything writes to it."""
    if data is None or data.empty:
        return None
    cols = data.columns
    try:
        if isinstance(cols, pd.MultiIndex):
            if sym in cols.get_level_values(0):
                f = data[sym]
            elif sym in cols.get_level_values(1):
                f = data.xs(sym, axis=1, level=1)
            else:
                return None
        else:
            f = data
        f = f.dropna(how="all").copy()
    except Exception:
        return None
    if f.empty or "Close" not in f.columns or f["Close"].notna().sum() < 30:
        return None
    return f


def panels(frames):
    """Aligned (close, high, low, volume) panels, columns = symbols."""
    def p(col):
        d = {s: f[col] for s, f in frames.items() if col in f.columns}
        out = pd.DataFrame(d).sort_index()
        out.index = pd.to_datetime(out.index)
        if out.index.tz is not None:
            out.index = out.index.tz_localize(None)
        return out
    close = p("Close")
    return close, p("High").reindex(close.index), p("Low").reindex(close.index), \
        p("Volume").reindex(close.index)


# ── Price signals — the ONE definition, shared with the backtest ────────────

def price_signals(close, high, low, volume=None):
    """Every price metric the screens use, as panels shaped like `close`.

    Highs/lows over 52 weeks are taken on closes, as in the backtest.

    Interior gaps of up to 5 sessions are carried forward first. Every window
    here needs a FULL window (min_periods = length) on a union-date panel, so
    one missing bar — a halt, a Yahoo hole — would otherwise blank a stock's
    52-week and moving-average signals for up to a year and silently drop it
    from every trend screen. A plain carry-forward, deliberately: deciding
    by whether a LATER bar exists would be look-ahead in the backtest (a halt
    that ends in a delisting would be treated differently from one that
    resumes). A series that ended is carried 5 sessions and then goes NaN;
    the backtest's eligibility still requires a real bar on the date.
    Returns (hence volatility) use the UNFILLED close: a carried bar is not a
    0% day.
    """
    ret = close.pct_change(fill_method=None)
    # ADR on real bars too: a carried bar would repeat the previous day's
    # range. The mean of the real bars among the last 20, at least 15 of them.
    adr = (high / low - 1).rolling(20, min_periods=15).mean()
    close, high, low = close.ffill(limit=5), high.ffill(limit=5), low.ffill(limit=5)
    s = {}
    s["sma10"] = close.rolling(10, min_periods=10).mean()
    s["sma20"] = close.rolling(20, min_periods=20).mean()
    s["sma50"] = close.rolling(50, min_periods=50).mean()
    s["sma150"] = close.rolling(150, min_periods=150).mean()
    s["sma200"] = close.rolling(200, min_periods=200).mean()
    s["hi52"] = close.rolling(252, min_periods=252).max()
    s["lo52"] = close.rolling(252, min_periods=252).min()
    for k, n in (("r1m", 21), ("r3m", 63), ("r6m", 126), ("r9m", 189), ("r12m", 252)):
        s[k] = close / close.shift(n) - 1
    s["mom12_1"] = close.shift(21) / close.shift(252) - 1
    # Relative strength as William O'Neil + Co. publishes it: the last 12
    # months' price change with "a 40% weight ... [on] the latest three-month
    # period; the remaining three quarters each receive 20%" — each QUARTER's
    # own return. (Weighting the cumulative 3/6/9/12-month returns, a common
    # reconstruction and this code's first form, puts about 1.0/0.6/0.4/0.2 on
    # the quarters.) Ranked within this universe, not against all stocks.
    q = [close.shift(63 * i) / close.shift(63 * (i + 1)) - 1 for i in range(4)]
    s["rs_raw"] = 0.4 * q[0] + 0.2 * (q[1] + q[2] + q[3])
    s["vol252"] = ret.rolling(252, min_periods=200).std() * np.sqrt(252)
    s["vol60"] = ret.rolling(60, min_periods=50).std() * np.sqrt(252)
    s["adr20"] = adr
    s["off_high"] = close / s["hi52"] - 1
    s["above_low"] = close / s["lo52"] - 1
    sma200_up = s["sma200"] > s["sma200"].shift(21)
    crit = [
        close > s["sma150"], close > s["sma200"],              # 1
        s["sma150"] > s["sma200"],                              # 2
        sma200_up,                                              # 3
        (s["sma50"] > s["sma150"]) & (s["sma50"] > s["sma200"]),  # 4
        close > s["sma50"],                                     # 5
        close >= 1.30 * s["lo52"],                              # 6
        close >= 0.75 * s["hi52"],                              # 7
    ]
    # criterion 1 is two comparisons; count it once
    c1 = crit[0] & crit[1]
    parts = [c1] + crit[2:]
    for i, c in enumerate(parts):  # the 7 price criteria, in TT_RULES order (the setting-up list names the miss)
        s[f"tt_p{i}"] = c
    s["tt_core"] = parts[0]
    for c in parts[1:]:
        s["tt_core"] = s["tt_core"] & c
    s["tt_count"] = sum(c.astype(float) for c in parts)  # 0..7 price criteria
    if volume is not None:
        s["dollar_vol50"] = (close * volume).rolling(50, min_periods=40).mean()
    s.update(pullback_signals(close, high, low))
    return s


# Martin Luk's pullback (US Investing Champion 2025, +969.8%), mechanically, on
# daily bars. His trigger is intraday (dip, turn, break the prior candle's
# high on a short intraday chart); the daily proxy is a buy stop at today's high,
# filled when the next session trades through it. Leadership (top 25% by
# 1/3/6-month return and up 30%+) is cross-sectional, so the CALLER ranks it
# over its own universe; these are the per-stock parts.
PULLBACK_MAX_RISK = 0.03   # our cap; Luk: stops "1-5% (mostly)", "over 80% ... <3.5%" (his 2024 review)
PULLBACK_MIN_RISK = 0.01   # a stop closer than 1% is inside a normal day's noise


def pullback_leaders(S, universe):
    """Step 1, cross-sectional: top 25% of `universe` (a boolean panel) by the
    combined 1/3/6-month return rank, up 30%+ over one of them, 50-day dollar
    volume >= $20M. Returns (leader panel, combined rank panel)."""
    def xrank(df):
        return df.where(universe).rank(axis=1, pct=True)
    # rank the COMBINED score again: an average of three uniform ranks bunches
    # toward 0.5, so ">= 0.75" on the average passed far fewer than a quarter
    combo = xrank((xrank(S["r1m"]) + xrank(S["r3m"]) + xrank(S["r6m"])) / 3)
    up30 = (S["r1m"] >= 0.30) | (S["r3m"] >= 0.30) | (S["r6m"] >= 0.30)
    liquid = S["dollar_vol50"] >= 20e6 if "dollar_vol50" in S else True
    return (combo >= 0.75) & up30 & liquid & universe, combo


def pullback_signals(close, high, low):
    out = {}
    ema = {n: close.ewm(span=n, adjust=False, min_periods=n).mean() for n in (9, 21, 50)}
    out["ema9"], out["ema21"], out["ema50"] = ema[9], ema[21], ema[50]
    rng = high / low - 1
    # resting, not falling: each pullback low higher than the last, swings
    # getting smaller, back above the 9 and 21 EMAs, the trend still up
    higher_lows = low.rolling(10, min_periods=10).min() > low.shift(10).rolling(10, min_periods=10).min()
    contracting = rng.rolling(10, min_periods=8).mean() < rng.rolling(30, min_periods=24).mean()
    above = (close > ema[9]) & (close > ema[21])
    trend = ema[21] > ema[50]
    # the zone: on one of the last 3 sessions the low reached THAT day's 21
    # EMA (within 2%) and held above that day's 50. (Comparing the 3-day low
    # with TODAY's EMA let a fast riser "touch" support it never visited: the
    # average had climbed up to an old low — KOD, 2026-10-19.)
    pb_low = low.rolling(3, min_periods=3).min()
    touch_day = (low <= ema[21] * 1.02) & (low >= ema[50] * 0.98)
    touched = touch_day.astype(float).rolling(3, min_periods=3).max() > 0
    entry = high                                     # buy stop: break today's high
    # just under the pullback low — never inside the pullback. A low more than
    # 3% under the entry is not his trade (stop "within 2.5 to 3%"): skipped,
    # not tightened (a clamp put the stop above the low it is meant to sit
    # under). Under 1% it is widened to 1%.
    stop = (pb_low * 0.999).clip(upper=entry * (1 - PULLBACK_MIN_RISK))
    tight_enough = stop >= entry * (1 - PULLBACK_MAX_RISK)
    out["pb_rest"] = higher_lows & contracting & above & trend & touched & tight_enough
    out["pb_entry"], out["pb_stop"] = entry, stop
    # the parts, for the worked example (the same series, not a re-derivation)
    out.update({"pb_higher_lows": higher_lows, "pb_contracting": contracting, "pb_above": above,
                "pb_trend": trend, "pb_touched": touched, "pb_tight": tight_enough, "pb_low": pb_low,
                "pb_rng10": rng.rolling(10, min_periods=8).mean(),
                "pb_rng30": rng.rolling(30, min_periods=24).mean(),
                "pb_low10": low.rolling(10, min_periods=10).min(),
                "pb_low10_prev": low.shift(10).rolling(10, min_periods=10).min()})
    return out


# ── Quality at a fair price (Buffett) ────────────────────────────────────────
#
# Buffett publishes no screen. These are tests he has written about, with
# thresholds of our own (marked "ours"); each one's origin is in the rules and in
# plans/research/buffett_screen_2026-11.md. The definitions below are the only
# ones: fund_backtest.py imports them.
BUFFETT = {
    "years": 10,           # consecutive fiscal years of earnings and free cash flow
    "fcf_misses": 1,       # years of negative free cash flow allowed
    "growth": 0.03,        # ours: a year, earnings, first three years' average to the last three's
    "roe": 0.15, "roic": 0.12,  # ours (15% after the Fortune study the 1987 letter cites)
    "debt_years": 4.0,     # ours: total debt in years of 3-year average earnings
    "gm_low": 0.80,        # ours: the worst year's gross margin against the median year's
    "trend": 0.80,         # ours: the last year's earnings against the 3-year average
    "growth_cap": 0.08,    # ours: the most growth the value assumes, for ten years
    "terminal": 0.03,      # ours: and after them
    "discount": 0.10,      # the rate in the 1991 letter's media example (a hypothetical)
    "n": 30,
}


def buffett_multiple(growth):
    """What one dollar of owner earnings is worth: ten years at `growth`
    (between 0 and the cap), then the terminal rate, discounted."""
    b = BUFFETT
    g, r, t = min(max(growth, 0.0), b["growth_cap"]), b["discount"], b["terminal"]
    q = (1 + g) / (1 + r)
    return sum(q ** k for k in range(1, 11)) + q ** 10 * (1 + t) / (r - t)


def _fiscal_run(cap, periods, *series):
    """How many fiscal years, newest first and at most `cap`, every series
    reports, consecutively: a missing year ends the run (it is never read as
    zero), and so does a skipped fiscal period when `periods` is given (None =
    the caller's years are consecutive already, as the SEC records are)."""
    n = 0
    for i in range(min([cap] + [len(x or []) for x in series])):
        if any(x[i] is None for x in series):
            break
        if periods is not None and i and (i >= len(periods) or periods[i] is None or periods[i - 1] is None
                                          or periods[i] != periods[i - 1] - 1):
            break
        n += 1
    return n


def buffett_facts(ni, fcf, gp, rev, periods=None, latest_ni=None, min_years=None):
    """One company's history as the numbers the rules test, or {} when it has
    fewer than `min_years` consecutive fiscal years of earnings AND free cash
    flow. Lists are newest first; a missing year ends the history — it is
    never read as zero."""
    b = BUFFETT
    n, need = _fiscal_run(b["years"], periods, ni, fcf), min_years or b["years"]
    if n < need:
        return {}
    e, f = ni[:n], fcf[:n]
    now, then = sum(e[:3]) / 3, sum(e[-3:]) / 3
    owner = min(now, sum(f[:3]) / 3)
    # The margin's own history: where a company reports no gross profit, the
    # test was not taken (None), and it is the caller who says what that means.
    gm = [g / r for g, r in zip((gp or [])[:n], (rev or [])[:n]) if g is not None and r is not None and r > 0]
    growth = (now / then) ** (1 / (n - 3)) - 1 if now > 0 and then > 0 else None
    # fewer than five reported years are too few to call a margin steady: as
    # with none, the test was not taken
    med = float(np.median(gm)) if len(gm) >= 5 else None
    return {
        "years": n, "ni_pos": sum(x > 0 for x in e), "fcf_pos": sum(x > 0 for x in f),
        "ni_avg": now, "owner": owner, "growth": growth,
        "gm_years": len(gm) if len(gm) >= 5 else 0,
        "gm_low": min(gm) / med if med is not None and med > 0 else None,
        "trend": (latest_ni / now) if latest_ni is not None and now > 0 else None,
        "value": owner * buffett_multiple(growth) if owner > 0 and growth is not None else None,
    }


def buffett_quality(x, roe, roic, debt):
    """The business tests, in order: [(rule, passed)]. An absent number fails
    its test, except a gross margin the company does not report."""
    b = BUFFETT
    num = lambda v: v is not None and math.isfinite(v)
    n = x.get("years", 0)
    return [
        ("years", n > 0),
        ("profit", n > 0 and x["ni_pos"] == n),
        ("cash", n > 0 and x["fcf_pos"] >= n - b["fcf_misses"]),
        ("growth", num(x.get("growth")) and x["growth"] >= b["growth"]),
        ("roe", num(roe) and roe >= b["roe"]),
        ("roic", num(roic) and roic >= b["roic"]),
        ("debt", num(debt) and n > 0 and x["ni_avg"] > 0 and debt <= b["debt_years"] * x["ni_avg"]),
        ("margin", n > 0 and (x["gm_years"] == 0 or (x["gm_low"] is not None and x["gm_low"] >= b["gm_low"]))),
        ("trend", num(x.get("trend")) and x["trend"] >= b["trend"]),
    ]


# ── Growth at a reasonable price (Peter Lynch) ───────────────────────────────
#
# Lynch's own numbers, from 'One Up on Wall Street' (1989), "Some Famous
# Numbers": a fairly priced company's P/E equals its growth rate; (growth rate
# + dividend yield) / P/E "less than a 1 is poor, and 1.5 is okay, but what
# you're really looking for is a 2 or better"; "a normal corporate balance sheet
# has 75 percent equity and 25 percent debt". The growth cap is AAII's Lynch
# screen. Sources per rule: plans/research/lynch_screen_2026-11.md. The
# definitions below are the only ones: fund_backtest.py imports them.
LYNCH = {
    "years": 6,             # consecutive profitable fiscal years: five years of growth
    "growth_max": 0.50,     # a year; a faster rate is not believed (AAII's Lynch screen)
    "debt_share": 0.25,     # debt / (debt + equity): his "normal" 25 to 75, no weaker
    "ratio": 2.0,           # (growth + yield) / P/E: "a 2 or better"
    "ratio_ok": 1.5,        # "1.5 is okay": the setting-up list's floor
    "value_pe_max": 25,     # Lynch value: growth as the P/E, at most this (a community TradingView indicator's cap)
    "line_pe": 15,          # the earnings line: 15 x earnings (GuruFocus's Peter Lynch Chart convention)
    "n": 30,
}


def lynch_facts(ni, periods=None):
    """Five-year earnings growth from the last six fiscal years (newest
    first), or {} when fewer than six consecutive years are reported. Growth is
    end to end and only between profits: across a loss there is no rate."""
    L = LYNCH
    n = _fiscal_run(L["years"], periods, ni)
    if n < L["years"]:
        return {}
    e = ni[:n]
    pos = sum(x > 0 for x in e)
    return {"years": n, "ni_pos": pos, "ni_fy": e[0],
            "growth": (e[0] / e[-1]) ** (1 / (n - 1)) - 1 if pos == n else None}


def lynch_ratio(growth, div_yield, pe):
    """Lynch's (growth rate + dividend yield) / P/E, both rates in percent
    as he writes them: 12% growth + 3% yield over a P/E of 10 is 1.5. None
    when any part is unknown or the P/E is not positive (no earnings)."""
    num = lambda v: v is not None and math.isfinite(v)
    if not (num(growth) and num(div_yield) and num(pe)) or pe <= 0:
        return None
    return (growth + div_yield) * 100 / pe


def _floor2(x):
    """Down to 2 places, so a ratio printed beside a cut never reads as
    reaching it (1.9955 is 1.99); snapped first, as 1.15 * 100 is 114.99999999999999."""
    return math.floor(round(x * 100, 6)) / 100


def lynch_tests(x, earnings, debt, equity):
    """The tests before the price, in order: [(rule, passed)]. An absent
    number fails its test."""
    L = LYNCH
    num = lambda v: v is not None and math.isfinite(v)
    n = x.get("years", 0)
    return [
        ("years", n > 0),
        ("profit", n > 0 and x["ni_pos"] == n),
        ("growth", num(x.get("growth")) and 0 < x["growth"] <= L["growth_max"]),
        ("earnings", num(earnings) and earnings > 0),
        ("debt", num(debt) and num(equity) and equity > 0 and debt >= 0
                 and debt <= L["debt_share"] * (debt + equity)),
    ]


# The Trend Template's 7 price criteria as the setting-up list names them, in
# price_signals' order, with how far each must still move: (label, gap(row))
# where gap is the change still needed, as a fraction of the moving side;
# then what must move, and the table's short label.
TT_RULES = [
    ("Close above the 150- and 200-day SMA",
     lambda x: max(x["sma150"], x["sma200"]) / x["price"] - 1, "the close must rise", "Close < 150/200-day"),
    ("150-day SMA above the 200-day", lambda x: x["sma200"] / x["sma150"] - 1, "the 150-day must rise",
     "150-day < 200-day"),
    ("200-day SMA rising over 21 sessions", lambda x: x["sma200_prev"] / x["sma200"] - 1,
     "the 200-day must rise", "200-day not rising"),
    ("50-day SMA above the 150- and 200-day",
     lambda x: max(x["sma150"], x["sma200"]) / x["sma50"] - 1, "the 50-day must rise", "50-day < 150/200-day"),
    ("Close above the 50-day SMA", lambda x: x["sma50"] / x["price"] - 1, "the close must rise", "Close < 50-day"),
    ("At least 30% above the 52-week low", lambda x: 1.30 * x["lo52"] / x["price"] - 1, "the close must rise",
     "Near the 52w low"),
    ("Within 25% of the 52-week high", lambda x: 0.75 * x["hi52"] / x["price"] - 1, "the close must rise",
     "Far off the 52w high"),
]


def tt_setting_up(sig, df, k=-1):
    """Names one rule from the Trend Template: RS >= 70 and exactly one of the
    7 price criteria failed — the tested definition (setups_backtest.py; its
    record is in the evidence file). Names failing ONLY the RS rule are not
    listed; their own record is exported as "rs_trap" and the card states it.
    Ranked by RS. Returns [{"symbol", "rule", "gap", "gap_text"}]."""
    parts = [sig[f"tt_p{i}"].iloc[k] for i in range(len(TT_RULES))]
    syms = df.index
    ok = pd.DataFrame({i: p.reindex(syms).fillna(False).astype(bool) for i, p in enumerate(parts)})
    one = (ok.sum(axis=1) == 6) & (df["rs"] >= 70)
    out = []
    prev = sig["sma200"].iloc[k - 21] if len(sig["sma200"]) > 21 else None
    for sym in df.index[one.to_numpy()].tolist():
        miss = int(np.flatnonzero(~ok.loc[sym].to_numpy())[0])
        x = {"price": df.at[sym, "price"], "sma50": sig["sma50"][sym].iloc[k],
             "sma150": sig["sma150"][sym].iloc[k], "sma200": sig["sma200"][sym].iloc[k],
             "sma200_prev": prev[sym] if prev is not None else np.nan,
             "lo52": sig["lo52"][sym].iloc[k], "hi52": sig["hi52"][sym].iloc[k]}
        label, gap_fn, what, short = TT_RULES[miss]
        gap = float(gap_fn(x))
        out.append({"symbol": sym, "rule": label, "short": short, "gap": _clean(gap),
                    "gap_short": f"{gap * 100:.1f}%" if np.isfinite(gap) else "",
                    "gap_text": f"{what} {gap * 100:.1f}%" if np.isfinite(gap) else ""})
    out.sort(key=lambda d: (-df.at[d["symbol"], "rs_raw"], d["symbol"]))
    return out


def _setup(sym, rule, short, gap, gap_short, gap_text):
    return {"symbol": sym, "rule": rule, "short": short, "gap": _clean(gap),
            "gap_short": gap_short, "gap_text": gap_text}


def next_in_line(series, members, n, fmt=None, what=""):
    """A ranked screen's setting-up list: the names ranked just outside its cut
    (#n+1..#2n of `series`, best first, the screen's own stable order), each
    with how far its value is from the cut's. The tested definition
    (setups_all_backtest.py). A screen that ranks lowest first passes its
    series negated, as the screen ranks it."""
    s = series.dropna().sort_values(ascending=False, kind="stable")
    if len(s) <= n or n <= 0:
        return []
    cut = s.iloc[n - 1]
    fmt = fmt or (lambda x: f"{x * 100:.1f} pts")
    out = []
    for p, (sym, v) in enumerate(s.iloc[n:2 * n].items(), start=n + 1):
        if sym in members:
            continue
        gap = float(cut - v)  # >= 0: how far below the cut's value
        out.append(_setup(sym, f"Ranked #{p}; the list takes the top {n}", f"#{p} (cut #{n})", gap,
                          fmt(gap), f"{what} {fmt(gap)} to reach #{n}".strip()))
    return out


def setting_up(df, sig, lists, ctx):
    """Every screen's setting-up list — the names next in line — in the
    definitions setups_all_backtest.py tested. {strategy id: [setup]}."""
    k = ctx["k"]
    out = {"trend_template": tt_setting_up(sig, df)}
    tenth = lambda s: max(1, int(round(s.notna().sum() * 0.10)))
    out["momentum"] = next_in_line(ctx["mom_pool"], set(lists["momentum"]), tenth(ctx["mom_pool"]),
                                   what="12-1 return must rise")
    out["low_vol"] = next_in_line(ctx["calm_pool"], set(lists["low_vol"]), tenth(ctx["calm_pool"]),
                                  what="volatility must fall")
    out["magic_formula"] = next_in_line(ctx["magic"], set(lists["magic_formula"]), 30,
                                        fmt=lambda x: f"{x:.1f} rank points", what="combined rank needs")
    # Good businesses still above their estimated value, nearest first: the
    # watch list. The tested definition (setups_all_backtest.py).
    on = set(lists["buffett"])
    wait = df["mos"][ctx["good"]].dropna().drop(list(on), errors="ignore")
    out["buffett"] = []
    for s_, m_ in wait.sort_values(ascending=False, kind="stable").head(BUFFETT["n"]).items():
        if m_ >= 0:  # under its value but not among the widest margins
            g = float(df["mos"][lists["buffett"][-1]] - m_)
            out["buffett"].append(_setup(s_, f"Below its estimated value, outside the {BUFFETT['n']} widest margins",
                                         "outside the cut", g, f"{g * 100:.1f} pts",
                                         f"the margin must widen {g * 100:.1f} pts to reach #{BUFFETT['n']}"))
            continue
        g = 1 - 1 / (1 - float(m_))  # the fall from the price to the estimated value
        out["buffett"].append(_setup(s_, "Good business, priced above its estimated value", "above value", g,
                                     f"{g * 100:.1f}%", f"the price must fall {g * 100:.1f}%"))
    # Lynch: names passing every test before the price, not on the list, with
    # a ratio of at least "okay" (1.5), highest first. The tested definition.
    L = LYNCH
    on = set(lists["lynch"])
    r_ok = df["lynch_ratio"][ctx["lgood"] & (df["lynch_ratio"] >= L["ratio_ok"])].drop(list(on), errors="ignore")
    out["lynch"] = []
    # printed to 2 places, the ratio rounded down and the gap up: 1.9955 is
    # "1.99, 0.01 to go", never "2.00, not yet 2"
    # (snapped first: 1.93 * 100 is 192.99999999999997, 2 - 1.93 is 0.07000000000000006)
    down = lambda x: f"{_floor2(x):.2f}"
    up = lambda x: f"{max(math.ceil(round(x * 100, 6)), 1) / 100:.2f}"
    for s_, r_ in r_ok.sort_values(ascending=False, kind="stable").head(L["n"]).items():
        if r_ >= L["ratio"]:  # 2 or better, outside the 30 highest
            g = float(df["lynch_ratio"][lists["lynch"][-1]] - r_)
            if g <= 0:  # the same ratio as #30, cut by order alone
                out["lynch"].append(_setup(s_, f"The same ratio as #{L['n']}, cut by order", "tied at the cut", 0.0,
                                           "0.00", f"ties #{L['n']}; any rise puts it on the list"))
                continue
            out["lynch"].append(_setup(s_, f"A ratio of {L['ratio']:g} or better, outside the {L['n']} highest",
                                       "outside the cut", g, up(g), f"the ratio must rise more than {up(g)} to pass #{L['n']}"))
            continue
        g = float(L["ratio"] - r_)
        out["lynch"].append(_setup(s_, f"Ratio {down(r_)}: 'okay', not yet {L['ratio']:g}", f"ratio < {L['ratio']:g}",
                                   g, up(g), f"the ratio must rise {up(g)} to {L['ratio']:g}"))
    pool_q = df["mom12_1"].reindex(ctx["gpa_pool"])
    out["quality_momentum"] = next_in_line(pool_q, set(lists["quality_momentum"]), 25,
                                           what="12-1 return must rise")
    pool_v = df["r6m"].reindex(ctx["cheap"])
    out["trending_value"] = next_in_line(pool_v, set(lists["trending_value"]), 25,
                                         what="6-month return must rise")
    # Piotroski: one test short (F = 7) — every one, as tested; cheapest book
    # first as the screen sorts (no positive book: last)
    pio = df.index[df["piotroski"] == 7]
    out["piotroski"] = [_setup(s_, "F-score 7 of 9: one test short of 8", "F-score 7", 1.0, "1 test",
                               "one more of the nine tests must pass")
                        for s_ in df.loc[pio, "pb"].where(df.loc[pio, "pb"] > 0)
                        .sort_values(kind="stable", na_position="last").index]
    # Breakout: a top-5% leader failing exactly one of the four filters
    combo = ctx["combo"]
    leader = combo >= combo.quantile(0.95)
    px = df["price"]
    filt = [("ADR% (20-day) at least 4%", "ADR% < 4%", df["adr20"] >= 0.04, 0.04 - df["adr20"], "pts"),
            ("Within 15% of the 52-week high", "Far off the high", df["off_high"] >= -0.15,
             -0.15 - df["off_high"], "pts"),
            ("Close above the 10- and 20-day SMA", "Below 10/20-day",
             (px > df["sma10"]) & (px > df["sma20"]), np.maximum(df["sma10"], df["sma20"]) / px - 1, "%"),
            ("50-day dollar volume at least $20M", "Thin volume", df["dollar_vol50"] >= 20e6,
             20e6 / df["dollar_vol50"] - 1, "%")]
    oks = pd.DataFrame({i: f[2].fillna(False).astype(bool) for i, f in enumerate(filt)})
    # every filter MEASURED: a missing value (a recent listing has no 52-week
    # high yet) is no data, not a failed filter — and such names were never in
    # the tested universe (>= 260 bars)
    measured = df[["adr20", "off_high", "sma10", "sma20", "dollar_vol50"]].notna().all(axis=1)
    brk = leader & measured & (oks.sum(axis=1) == 3)
    out["breakout"] = []
    for s_ in combo[brk].sort_values(ascending=False, kind="stable").index:
        i = int(np.flatnonzero(~oks.loc[s_].to_numpy())[0])
        rule, short, _, gap_s, unit = filt[i]
        g = float(gap_s.get(s_, np.nan))
        txt = f"{g * 100:.1f}%" if unit == "%" else f"{g * 100:.1f} pts"
        out["breakout"].append(_setup(s_, rule, short, g, txt, f"{txt} to go"))
    # Leader Pullback: resting leaders that have not yet reached the zone
    cpb, lead = ctx["combo_pb"], ctx["lead"]
    gk = lambda n: sig[n].iloc[k].reindex(df.index).fillna(False).astype(bool)
    resting = gk("pb_higher_lows") & gk("pb_contracting") & gk("pb_above") & gk("pb_trend")
    ema21 = sig["ema21"].iloc[k].reindex(df.index)
    pbl = sig["pb_low"].iloc[k].reindex(df.index)
    # above the 21 EMA and within 5% of it: a low that went through it (under
    # the 21, and the 50) has not "not yet touched" the zone (WAY, OKTA)
    appr = (lead.reindex(df.index).fillna(False).astype(bool) & resting & ~gk("pb_touched")
            & (pbl >= ema21) & (pbl <= ema21 * 1.05))
    def pb_item(s_):
        # the distance to the zone (a low within 2% of the 21 EMA), against
        # TODAY's EMA; the screen tests each day's own EMA, so a risen EMA can
        # put a low that never touched the zone inside today's band
        g = float(pbl[s_] / (ema21[s_] * 1.02) - 1)
        if g >= 0:
            return _setup(s_, "Resting leader, not yet at its 21 EMA (zone: a low within 2%)", "Above the zone",
                          g, f"{g * 100:.1f}%", f"a low {g * 100:.1f}% lower reaches the zone")
        return _setup(s_, "Resting leader, not yet at its 21 EMA (zone: a low within 2%)", "Above the zone",
                      0.0, "at the zone",
                      "today's 21 EMA has risen to its low, which never touched the EMA of its own day")
    out["luk_pullback"] = [pb_item(s_) for s_ in
                           cpb[appr.reindex(cpb.index).fillna(False)].sort_values(ascending=False, kind="stable").index]
    # CAN SLIM: one of its five rules failed (not testable: no backtest)
    can = [("C: latest-quarter EPS at least +25% y/y", "EPS Q < 25%", df["eps_growth_q"] >= 0.25,
            0.25 - df["eps_growth_q"]),
           ("A: fiscal-year EPS at least +25%", "EPS FY < 25%", df["eps_growth_fy"] >= 0.25,
            0.25 - df["eps_growth_fy"]),
           ("A: ROE at least 17%", "ROE < 17%", df["roe"] >= 0.17, 0.17 - df["roe"]),
           ("N: within 15% of the 52-week high", "Far off the high", df["off_high"] >= -0.15,
            -0.15 - df["off_high"]),
           ("L: RS rating at least 80", "RS < 80", df["rs"] >= 80, (80 - df["rs"]) / 100)]
    cok = pd.DataFrame({i: c[2].fillna(False).astype(bool) for i, c in enumerate(can)})
    # one rule MEASURED and failed — an unreported value is no data, not a miss
    vals = [df["eps_growth_q"], df["eps_growth_fy"], df["roe"], df["off_high"], df["rs"]]
    have = pd.DataFrame({i: v.notna() for i, v in enumerate(vals)}).all(axis=1)
    c1 = have & (cok.sum(axis=1) == 4)
    out["canslim"] = []
    for s_ in df.loc[c1, "rs"].sort_values(ascending=False, kind="stable").index:
        i = int(np.flatnonzero(~cok.loc[s_].to_numpy())[0])
        rule, short, _, gap_s = can[i]
        g = float(gap_s[s_])
        txt = f"{g * 100:.0f}" if i == 4 else f"{g * 100:.1f} pts"
        out["canslim"].append(_setup(s_, rule, short, g, txt, f"{txt} to go"))
    return out


def pct_rank(series):
    """Percentile 0..1 among the names that have a value; NaN stays NaN."""
    return series.rank(pct=True)


# ── Strategies ───────────────────────────────────────────────────────────────
# Measured numbers are NOT written here. `backtest` names the strategy's
# column in plans/research/screener_backtest; export_evidence.py writes those
# results to screener_evidence.json beside this file and evidence() reads
# them. A hand-copied card once carried a mistyped sub-period, and measured an
# inverted Magic Formula rank, unnoticed. `backtest: None` = no test we could
# run; `note` holds only what is not measured here (literature, caveats).

EVIDENCE_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "screener_evidence.json")


def load_evidence():
    try:
        with open(EVIDENCE_FILE, encoding="utf-8") as fh:
            return json.load(fh)
    except Exception:
        return {}


def evidence(strategy, ev_doc):
    """The card's record for one strategy: measured numbers from the export,
    or tested=False when there is no backtest or the export lacks it."""
    out = {"tested": False, "note": strategy.get("note", "")}
    col = strategy.get("backtest")
    row = (ev_doc.get("backtests") or {}).get(col) if col else None
    if row:
        # _clean: a NaN in the file (an empty sub-period) must read as absent,
        # not crash the scan's allow_nan=False dump
        out.update({"tested": True, "excess": _clean(row.get("excess")), "t": _clean(row.get("t")),
                    "max_dd": _clean(row.get("max_dd")), "hit": _clean(row.get("hit")),
                    "from": row.get("from"), "to": row.get("to"),
                    "months_held": _clean(row.get("months_held")), "median_names": _clean(row.get("median_names")),
                    "subperiods": [_clean(x) for x in (row.get("subperiods") or [])]})
        for k in ("trades", "win_rate", "avg_R"):  # trade-simulated strategies only
            if row.get(k) is not None:
                out[k] = _clean(row[k])
    elif col:
        out["note"] = "Backtest results unavailable. " + out["note"]
    return out

STRATEGIES = [
    {
        "id": "buffett", "name": "Buffett Value", "family": "Practitioner",
        "setups": "buffett",
        "source": "Warren Buffett's letters to Berkshire shareholders (1977, 1986, 1987, 1989, 1991, 1992); the thresholds are this terminal's",
        "summary": "Good businesses at or below an estimated value: ten years of profit, high returns, little debt, then the widest margin of safety. At most 30.",
        "rules": ["Ten consecutive fiscal years of data (ours), a profit in every one (1986 acquisition criteria: 'demonstrated consistent earning power')",
                  "Free cash flow positive in at least nine of the ten (ours)",
                  "Earnings up ≥ 3% a year, first three years' average to the last three's (ours)",
                  "ROE ≥ 15% in the latest year (ours, after the Fortune study the 1987 letter cites: ROE averaging over 20% for ten years and 'no year worse than 15%') and ROIC ≥ 12% (ours), so debt cannot make the return",
                  "Total debt ≤ 4 × the 3-year average net income (the 4 is ours; 1986: 'good returns on equity while employing little or no debt')",
                  "Worst year's gross margin ≥ 80% of the median year's, where five or more are reported (ours: a stable margin as a trace of a moat)",
                  "Last twelve months' earnings ≥ 80% of the 3-year average (the 80% is ours; 1986: no 'turn-around' situations)",
                  "Owner earnings ≈ the lower of 3-year average free cash flow and 3-year average net income (ours, an approximation of the 1986 formula: free cash flow subtracts all capex where Buffett subtracts only what maintains the business, strict for growers; the lower of the two keeps share-based pay from counting as cash)",
                  "Estimated value = owner earnings growing at the rate net income grew (floored at 0%, capped at 8%) for ten years, then 3% a year forever, discounted at 10% (the method is the 1992 letter's discounted cash; 10% is the rate in a 1991 example; the ten years, the 8% cap and the 3% are ours)",
                  "Price at or below that value; ranked by margin of safety, the 30 widest (the zero cut is ours: Buffett insists on a margin but gives no number, and names near zero would not meet his 1992 test)",
                  "Excludes Finance and Utilities: free cash flow and gross margin mean nothing there"],
        "idea": "'It's far better to buy a wonderful company at a fair price than a fair company at a wonderful price' (1989). The first rules ask only whether the business is good: steady profit, high returns on little debt, cash behind the earnings. The last asks what the cash it earns is worth and whether the market asks less. 'If we calculate the value of a common stock to be only slightly higher than its price, we're not interested in buying' (1992): a name at the top of the list has the widest margin, one at the bottom almost none.",
        "use": "Buffett reads the business before the price: whether he understands it, whether its advantage will last, whether its managers are able and honest. No screen measures those. He holds for many years, and in few names. The estimated value here moves a lot with growth and the discount rate: it orders candidates, it does not price them.",
        "tested": "The same tests on SEC annual filings, visible 120 days after period end, point-in-time S&P 500 members, Finance and Utilities excluded (SIC codes), held one month; only the months that held names count (from 2015). XBRL filings start in 2009, so 7 to 10 years of history are used instead of ten, and the lists are short. Return on equity and the 'last twelve months' test use the last fiscal year; return on capital is net income / (equity + debt); debt is what the filing tags (none tagged fails); market cap comes from the filed public float.",
        "reading": [["Warren Buffett, 1977 letter: a business we understand, favorable long-term prospects, honest and competent people, an attractive price", 'https://www.berkshirehathaway.com/letters/1977.html'],
                    ["Warren Buffett, 1986 letter: acquisition criteria and owner earnings", 'https://www.berkshirehathaway.com/letters/1986.html'],
                    ["Warren Buffett, 1987 letter: the Fortune study's 'two tests of economic excellence'", 'https://www.berkshirehathaway.com/letters/1987.html'],
                    ["Warren Buffett, 1989 letter: 'a wonderful company at a fair price'", 'https://www.berkshirehathaway.com/letters/1989.html'],
                    ["Warren Buffett, 1991 letter: the 10% discount-rate example", 'https://www.berkshirehathaway.com/letters/1991.html'],
                    ["Warren Buffett, 1992 letter: value, growth and the margin of safety", 'https://www.berkshirehathaway.com/letters/1992.html'],
                    ["Frazzini, Kabiller & Pedersen (2018), 'Buffett's Alpha', Financial Analysts Journal", 'https://doi.org/10.2469/faj.v74.n4.3']],
        "practice": "Take the five widest margins. For each, read the last annual report and write one page: what it sells, why a rival cannot take the customers, what would break that, and what you think it earns in ten years. Strike the ones you cannot explain. Paper-buy what is left and review once a year on the business, not the price; compare with SPY over at least five years.",
        "rank_key": 'mos',
        "setup_desc": 'companies that pass every business test but are not on the list, the 30 nearest to it: above their estimated value, or below it with a narrower margin',
        "rank_by": "Margin of safety, widest first",
        "columns": ["mos", "fair_value", "owner_yield", "ni_growth", "roe", "roic", "debt_years"],
        "backtest": 'Buffett: quality at or below estimated value (max 30)',
        "note": "Buffett publishes no formula. His own record came from cheap, safe, high-quality stocks held with leverage (Frazzini, Kabiller & Pedersen) and from judgement no rule here contains.",
    },
    {
        "id": "lynch", "name": "Peter Lynch Value", "family": "Practitioner",
        "setups": "lynch",
        "source": "Peter Lynch, 'One Up on Wall Street' (1989), \"Some Famous Numbers\"; growth and debt limits are AAII's and this terminal's",
        "summary": "Growth at a reasonable price: (earnings growth + dividend yield) / P/E of 2 or better, steady profits, little debt. At most 30.",
        "rules": ["Six consecutive fiscal years reported, a profit in every one: five years of growth, never across a loss",
                  "Earnings growth = net income, last fiscal year against five years before, a year (Lynch asks for the 'long-term growth rate'; the trailing five years are AAII's and ours), above 0% and at most 50% (AAII's Lynch screen: a faster rate 'is not sustainable'; Lynch himself was 'wary of companies that seem to be growing faster than 25 percent')",
                  "Last twelve months' earnings positive; P/E = market cap / those earnings",
                  "Total debt ≤ 25% of debt + equity, equity positive (ours: his 'normal corporate balance sheet has 75 percent equity and 25 percent debt' made a ceiling, on total debt where he looked at long-term debt)",
                  "Lynch ratio = (growth rate + dividend yield) / P/E, rates in percent: 'less than a 1 is poor, and 1.5 is okay, but what you're really looking for is a 2 or better'",
                  "Ratio ≥ 2; ranked by the ratio, the 30 highest",
                  "Lynch value = the price at which the P/E equals the growth rate ('the p/e ratio of any company that's fairly priced will equal its growth rate'), the P/E at most 25 (the default cap of a community TradingView indicator, which uses one-year EPS growth instead)",
                  "Earnings line = 15 × the last twelve months' earnings a share (the book compares the price with an earnings line drawn on its charts; the 15× scale is the convention of GuruFocus's Peter Lynch Chart and TradingView's community indicators)",
                  "Excludes Finance and Utilities, as the other fundamental screens do"],
        "idea": "Lynch ran Fidelity Magellan from 1977 to 1990 and wrote down the numbers he used. The first: a fairly priced company's P/E equals its growth rate, so 'a p/e ratio that's half the growth rate is very positive, and one that's twice the growth rate is very negative'. The second adds the dividend, so a slow grower that pays is not called dear: 12% growth plus a 3% yield over a P/E of 10 is 1.5. Both ask how much growth a dollar of price buys, and a balance sheet without much debt is what lets a company survive long enough to deliver it.",
        "use": "The ratio was one number in his two-minute story, not the story. He sorted companies first — slow growers, stalwarts, fast growers, cyclicals, turnarounds, asset plays — and a low P/E misleads on cyclicals: Lynch warns it shrinks toward the peak of the cycle, when earnings are about to turn. He also wanted inventories growing no faster than sales, few institutions holding the stock, and insiders buying; this feed carries none of those. Read the latest 10-K before trusting a ratio built on five years of history.",
        "tested": "The same tests on SEC annual filings, visible 120 days after period end, point-in-time S&P 500 members, Finance and Utilities excluded (SIC codes), held one month; only the months that held names count (six years of filings, so from 2014). The 'last twelve months' are the last fiscal year; dividends are those the cash-flow statement tags (none tagged = none paid, which can only lower the ratio); debt is what the filing tags (none tagged fails); market cap comes from the filed public float.",
        "reading": [["Peter Lynch with John Rothchild, 'One Up on Wall Street' (1989): chapters 7 (the six categories) and 13 ('Some Famous Numbers')", 'https://openlibrary.org/search?q=One+Up+on+Wall+Street+Lynch'],
                    ["Peter Lynch with John Rothchild, 'Beating the Street' (1993)", 'https://openlibrary.org/search?q=Beating+the+Street+Lynch'],
                    ["AAII, 'Peter Lynch and Investing in What You Know' (2019): a published Lynch screen", 'https://www.aaii.com/journal/article/10631-peter-lynch-and-investing-in-what-you-know']],
        "practice": "Take the five highest ratios. For each, do Lynch's two-minute drill: which of his six categories it is, why it will keep growing, and what would stop it. Strike the cyclicals near a peak and anything you cannot explain. Paper-buy what is left, check each quarter that earnings are still growing at the rate you bought, and compare with SPY over at least three years.",
        "rank_key": 'lynch_ratio',
        "setup_desc": 'companies that pass every test before the price but are not on the list, the 30 highest ratios of at least 1.5 (Lynch\'s "okay")',
        "rank_by": "Lynch ratio, highest first",
        "columns": ["lynch_ratio", "lynch_value", "lynch_line", "lynch_growth", "lynch_pe", "div_yield", "debt_cap"],
        "backtest": 'Lynch: (growth + yield) / P/E >= 2 (max 30)',
        "note": "Strong but thin: rarely more than two S&P 500 stocks pass at once, and the same few companies stay on for years, a homebuilder (a cyclical, whose low P/E Lynch warned can mark the peak) most of all. The record survives leaving out its biggest names and beats random picks from the same passers, but the 'okay' names between 1.5 and 2 did not beat the index. Lynch gave the ratio as one of several numbers to check, not as a screen; his Magellan record came from company visits and judgement no rule here contains.",
    },
    {
        "id": "trend_template", "name": "Minervini Trend Template", "family": "Practitioner",
        "setups": "trend_template",
        "source": "Mark Minervini — US Investing Champion 2021 (+334.8%, $1M+ stock division) and 1997 (+155%)",
        "summary": "Stage-2 uptrend filter: price above rising long averages, near its high, strong RS.",
        "rules": ["Close > 150-day and 200-day SMA", "150-day SMA > 200-day SMA",
                  "200-day SMA rising over the last month (21 sessions; his minimum — he prefers 4-5 months)", "50-day SMA > 150-day and 200-day",
                  "Close > 50-day SMA", "Close ≥ 30% above 52-week low",
                  "Close within 25% of 52-week high (52-week high/low on closes)",
                  "RS rating ≥ 70 (Minervini's minimum; ours, not IBD's: a 1-99 percentile within this universe of the last four quarters' returns weighted 40/20/20/20, the weights O'Neil publishes)"],
        "idea": "Big winners almost always start their run from a confirmed uptrend (Weinstein's 'Stage 2'). The template keeps only stocks already in one, so time is never spent on stocks in a downtrend or a base that has not resolved.",
        "use": "Minervini's first filter, not a buy list: he then waits for a tight, low-volume base (his volatility-contraction pattern) and buys the breakout from it with a small stop. A stock that drops out of the template is no longer a candidate.",
        "tested": 'Every month-end 2010-01 to 2026-08, all point-in-time S&P 500 members passing the 7 price rules plus RS ≥ 70, equal weight, held one month, 10 bp per side.',
        "reading": [["Mark Minervini, 'Trade Like a Stock Market Wizard' (2013)", 'https://openlibrary.org/search?q=Trade+Like+a+Stock+Market+Wizard+Minervini'], ["Stan Weinstein, 'Secrets for Profiting in Bull and Bear Markets' (1988) — the four stages", 'https://openlibrary.org/search?q=Secrets+for+Profiting+in+Bull+and+Bear+Markets+Weinstein']],
        "practice": "Each weekend, open the charts of the passers with the highest RS. Note the ones forming a tight base: each pullback shallower than the last, volume drying up. Paper-buy only a breakout above the base's high, with the stop set before entry and kept small, and log entry, stop and outcome. After 20 trades compare your average win with your average loss: the method lives on small losses.",
        "rank_key": 'rs',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'names with RS of at least 70 that fail exactly one of the seven price rules',
        "rank_by": "RS rating, highest first",
        "columns": ["rs", "off_high", "above_low", "r3m", "r12m", "adr20"],
        "backtest": 'Minervini Trend Template (all passers)',
        "note": 'A filter, not a ranking: holding every passer did not beat the index.',
    },
    {
        "id": "rs_leaders", "name": "RS Leaders (Trend Template top 25)", "family": "Practitioner",
        "setups": "trend_template",
        "source": "This terminal's: the Trend Template (Minervini) ranked by RS (O'Neil's 'L'), top 25",
        "summary": "The 25 highest-RS stocks among Trend Template passers.",
        "rules": None,  # the Trend Template's, then the top 25 (filled in below)
        "idea": "The template's strongest names: relative strength persists, so the leaders of the market tend to stay leaders for a while (IBD's 'L' and Minervini's focus).",
        "use": 'A short list to look at first among template passers; the same entry discipline (base, breakout, small stop) applies.',
        "tested": 'Same test as the Trend Template, holding only the 25 passers with the highest RS rating each month.',
        "reading": [["Mark Minervini, 'Trade Like a Stock Market Wizard' (2013)", 'https://openlibrary.org/search?q=Trade+Like+a+Stock+Market+Wizard+Minervini'], ["William O'Neil, 'How to Make Money in Stocks' (4th ed., 2009) — the 'L' in CAN SLIM", 'https://openlibrary.org/search?q=How+to+Make+Money+in+Stocks+O%27Neil']],
        "practice": 'Use it as the first page of your weekend review: the same base-and-breakout routine as the Trend Template, applied to fewer, stronger names. Log every paper trade with its RS at entry to see whether the strongest really did better for you.',
        "rank_key": 'rs',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": "names with RS of at least 70 that fail exactly one of the Trend Template's seven price rules",
        "rank_by": "RS rating",
        "columns": ["rs", "off_high", "r1m", "r3m", "r12m", "adr20"],
        "backtest": 'Trend Template, top 25 by RS',
        "note": 'Its excess came in 2023-26; it lost 2015-19.',
    },
    {
        "id": "momentum", "name": "Momentum 12-1", "family": "Academic",
        "setups": "momentum",
        "source": "Jegadeesh & Titman (1993); AQR 'Fact, Fiction and Momentum'",
        "summary": "Past 12-month return skipping the latest month — the classic cross-sectional momentum.",
        "rules": ["Return from 12 months ago to 1 month ago", "50-day average dollar volume ≥ $20M (ours; not in the test)",
                  "Top decile of those"],
        "idea": 'Stocks that rose most over the past year keep outperforming for the next 3-12 months; one leading explanation, Jegadeesh and Titman\'s own, is that investors under-react to firm-specific news. The latest month is skipped because one-month returns tend to reverse.',
        "use": 'The academic form is long the top decile and short the bottom (Jegadeesh and Titman used 3-12-month windows; 12-1 is the later standard form, as in Asness et al.); this list is the long side only, a systematic portfolio, not a stock pick. Prone to sharp crashes when beaten-down stocks rebound.',
        "tested": 'Top decile of point-in-time S&P 500 members by 12-1 return, equal weight, rebalanced monthly, 10 bp per side.',
        "reading": [["Jegadeesh & Titman (1993), 'Returns to Buying Winners and Selling Losers', Journal of Finance", 'https://doi.org/10.1111/j.1540-6261.1993.tb04702.x'], ["Asness, Frazzini, Israel & Moskowitz (2014), 'Fact, Fiction and Momentum Investing', Journal of Portfolio Management", 'https://doi.org/10.3905/jpm.2014.40.5.075'], ["Daniel & Moskowitz (2016), 'Momentum Crashes', Journal of Financial Economics", 'https://doi.org/10.1016/j.jfineco.2015.12.002']],
        "practice": 'Paper-hold the whole list in equal weights for one month, rebalance on the first trading day of each month, and track it against an equal-weighted S&P 500 fund (RSP). The test is the portfolio over years, not any one stock; expect long stretches behind the index and sharp drops in rebounds.',
        "rank_key": 'mom12_1',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'the next decile: the names ranked just below the top 10% by 12-1 return',
        "rank_by": "12-1 return",
        "columns": ["mom12_1", "r1m", "rs", "off_high", "vol252"],
        "backtest": 'Momentum 12-1 (top decile)',
        "note": 'Trailed the equal-weight index in every period before 2023. Momentum crashes in sharp rebounds: March-May 2009 the long-short winner-minus-loser portfolio lost about 73% as past losers rose 163% (Daniel & Moskowitz); the winners alone — this list — gained 8% while the market rose 26%.',
    },
    {
        "id": "canslim", "name": "CAN SLIM (partial)", "family": "Practitioner",
        "setups": "canslim",
        "source": "William O'Neil; David Ryan — three-time US Investing Champion (mid-1980s)",
        "summary": "Growth leaders: accelerating earnings, near highs, strong RS, in a healthy market.",
        "rules": ["C: latest-quarter EPS ≥ +25% y/y (IBD's figure; the book says 18-20% minimum; its sales-growth and acceleration tests are not screened)",
                  "A: latest fiscal-year EPS ≥ +25% (O'Neil asks for 25%+ a year over three years) and ROE ≥ 17% (TradingView's latest-quarter ROE)",
                  "N: within 15% of the 52-week high on closes (our proxy for O'Neil's 'close to or making new highs'; the new-product test is not screened)",
                  "L: RS rating ≥ 80 (the Trend Template's RS: ours, not IBD's)",
                  "M: market (SPY) above its 50- and 200-day — shown in the header, not a filter",
                  "S and I not screened (float-turnover and fund-sponsorship data unavailable)"],
        "idea": "O'Neil studied the biggest stock winners over many decades and listed the traits they shared before their run: strong current and annual earnings growth (C, A), something new (N), supply (S), leadership (L), institutional buying (I), and a rising market (M).",
        "use": "O'Neil buys a leader as it breaks out of a sound base (often a cup-with-handle) on heavy volume, only in a confirmed uptrend, and cuts every loss at 7-8%.",
        "tested": 'Not backtested: it needs point-in-time quarterly EPS, which this test did not collect.',
        "reading": [["William O'Neil, 'How to Make Money in Stocks' (4th ed., 2009)", 'https://openlibrary.org/search?q=How+to+Make+Money+in+Stocks+O%27Neil']],
        "practice": "Watch the list for a stock completing a base. O'Neil's rules: buy no more than 5% past the pivot, on volume well above average, only when the market is in an uptrend, and sell any position 7-8% below cost without exception. Paper-trade it that way and log each rule you were tempted to break.",
        "rank_key": 'rs',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'names that fail exactly one of the five rules, every value reported',
        "rank_by": "RS rating",
        "columns": ["eps_growth_q", "eps_growth_fy", "roe", "rs", "off_high"],
        "backtest": None,
        "note": "Not backtested here (needs point-in-time quarterly EPS). AAII's hypothetical "
                "'CAN SLIM Revised' screen: 23.8%/yr Jan 1998-Dec 2007, before costs, about 10 passers a month.",
    },
    {
        "id": "breakout", "name": "Breakout Leaders (Qullamaggie-style)", "family": "Practitioner",
        "setups": "breakout",
        "source": "Kristjan Kullamägi — self-reported; no audited record",
        "summary": "The biggest recent movers that are volatile enough to trade and resting near their highs.",
        "rules": ["Top 5% by combined 1/3/6-month return rank (he scans the top 1-2% on each window)",
                  "ADR% (20-day) ≥ 4% (ours)", "Within 15% of the 52-week high, on closes (ours)",
                  "Close above the 10- and 20-day SMA (ours; he describes the stock 'surfing' the rising 10- and 20-day)",
                  "50-day average dollar volume ≥ $20M (ours; he checks dollar volume, no figure)",
                  "The thresholds are this terminal's: his post gives none"],
        "idea": "Kullamägi's breakout setup: a stock that has just moved 30-100%+ in days to weeks consolidates in an orderly way (higher lows, tightening range, 2 weeks to 2 months) near its highs, then breaks out for another leg.",
        "use": "He buys the break of the opening range out of the consolidation, with the stop at the day's low, sells a third to a half after 3-5 days, moves the stop to break even and trails the rest with the 10- or 20-day average. The list is the watchlist; the trade is the breakout.",
        "tested": 'Simplified: the top 2% of point-in-time S&P 500 members by combined 1/3/6-month rank, monthly, equal weight, WITHOUT the volatility, near-high, average and volume filters.',
        "reading": [["Kristjan Kullamägi's own write-ups of his setups at qullamaggie.com (self-published)", 'https://qullamaggie.com/']],
        "practice": "Before each open, mark names that have paused for days to weeks after a big move. Paper-buy the break of the opening range, stop at the day's low, and skip trades whose stop is wider than about one ADR. Sell a third to a half after 3-5 days and trail the rest with the 10- or 20-day average. Log results in R (multiples of the risk).",
        "rank_key": '',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'top-5% leaders by the combined 1/3/6-month rank that fail exactly one of the four filters',
        "rank_by": "Combined 1/3/6-month rank",
        "columns": ["r1m", "r3m", "r6m", "adr20", "off_high", "dollar_vol50"],
        "backtest": 'Leaders: top 2% by 1/3/6m (Qullamaggie-style)',
        "note": "Tested without the ADR / consolidation filters (top 2% by 1/3/6-month rank): no edge and the deepest drawdown of any screen. The method's edge, if any, is in entries and stops, which a screen does not do.",
    },
    {
        "id": "magic_formula", "name": "Magic Formula", "family": "Academic",
        "setups": "magic_formula",
        "source": "Joel Greenblatt, 'The Little Book That Beats the Market' (2005)",
        "summary": "Good businesses at cheap prices: high earnings yield plus high return on capital.",
        "rules": ["Earnings yield = EBIT / enterprise value",
                  "Return on capital = EBIT / (net working capital + net fixed assets), Greenblatt's; net fixed assets = revenue / TradingView's fixed-asset turnover (the scanner has no net PP&E); a company without that figure is not ranked",
                  "Rank each, add the ranks, take the 30 best",
                  "Excludes Finance and Utilities"],
        "idea": 'Buy good businesses at bargain prices: a high return on capital says the business is good, a high earnings yield says the price is low. Ranking on both together avoids cheap-but-bad and good-but-expensive.',
        "use": "Greenblatt's version: buy 20-30 names a few at a time through the year, hold each about a year, replace and repeat, and stick with it for 3-5 years through long losing stretches.",
        "tested": "Top 30 point-in-time S&P 500 members by the combined rank, Finance and Utilities excluded (SEC SIC codes), fundamentals from SEC filings visible 120 days after period end, held one month. Return on capital is EBIT / (net working capital + net PP&E) in both; the test's EV uses market cap from the filed public float.",
        "reading": [["Joel Greenblatt, 'The Little Book That Beats the Market' (2005); updated as 'The Little Book That Still Beats the Market' (2010)", 'https://openlibrary.org/search?q=The+Little+Book+That+Beats+the+Market+Greenblatt']],
        "practice": "Paper-buy 5-7 names from the list every 2-3 months until you hold 20-30, sell each after about a year, and repeat. Track the paper portfolio against SPY and RSP for at least three years: Greenblatt's point is that it works only for those who stay with it through years when it lags.",
        "rank_key": '',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'ranks 31-60 by the combined rank: the next 30',
        "rank_by": "Combined rank",
        "columns": ["earnings_yield", "roc", "pe", "ev_ebitda", "r6m"],
        "backtest": 'Magic Formula (top 30)',
        "note": "One independent replication (R. A. Martin, 2020: US stocks above $100M, Jul 2003-Dec 2015): 11.4%/yr vs 8.7% for the S&P 500, lagging in 2007-11 — far below the book's 30.8%/yr (1988-2004). Greenblatt also excludes foreign companies and uses a $50M floor; here ADRs are out (non-US common shares stay) and the floor is the universe's.",
    },
    {
        "id": "piotroski", "name": "Piotroski F-Score ≥ 8", "family": "Academic",
        "setups": "piotroski",
        "source": "Joseph Piotroski (2000), 'Value Investing: The Use of Historical Financial Statement Information'",
        "summary": "Nine accounting tests of improving health; 8-9 passes. Cheapest first.",
        "rules": ["Profitability: ROA > 0, CFO > 0, ROA up, CFO > net income",
                  "Leverage/liquidity: leverage down, current ratio up, no new shares",
                  "Efficiency: gross margin up, asset turnover up",
                  "Score ≥ 8 (TradingView's score on the last fiscal year's statements, as in the paper)",
                  "Sorted by price/book, cheapest first; passers with no or negative book value follow"],
        "idea": 'Among cheap stocks, the ones whose accounts are improving do much better than the ones whose accounts are deteriorating; nine simple yes/no tests from the financial statements separate the two.',
        "use": 'Piotroski bought high scorers within the cheapest fifth by book/market and held a year. Here it is shown on the whole universe, cheapest first, as a check that a business is getting healthier.',
        "tested": 'All point-in-time S&P 500 members with a score ≥ 8 computed from annual SEC filings, equal weight, held one month.',
        "reading": [["Joseph Piotroski (2000), 'Value Investing: The Use of Historical Financial Statement Information to Separate Winners from Losers', Journal of Accounting Research", 'https://doi.org/10.2307/2672906']],
        "practice": 'Once a year, after annual reports are out, paper-buy the cheapest high scorers (lowest P/B on the list), hold 12 months, and compare with RSP. Note which ones were cheap for a reason: the score is a health check, not a guarantee.',
        "rank_asc": True,  # lowest first
        "rank_key": 'pb',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'F-score 7: one of the nine tests short of 8',
        "rank_by": "Price/book, cheapest first",
        "columns": ["piotroski", "pb", "pe", "roe", "r6m"],
        "backtest": 'Piotroski F >= 8 (all)',
        "note": "A junk-avoidance filter, not alpha. Closest to Piotroski's own version (8-9 among the cheapest 30% by book/market; he used the cheapest fifth): about 3 large caps a month here, behind the index with a deep drawdown.",
    },
    {
        "id": "quality_momentum", "name": "Quality + Momentum", "family": "Academic",
        "setups": "quality_momentum",
        "source": "Novy-Marx (2013) gross profitability, combined with 12-1 momentum",
        "summary": "The most profitable 30% by gross profit / assets, then the strongest 25 by momentum.",
        "rules": ["Gross profit / total assets in the top 30%", "Then top 25 by 12-1 momentum",
                  "Excludes Finance and Utilities"],
        "idea": "Gross profit / assets is the cleanest measure of how productive a business is (Novy-Marx): profitable firms earn more even when they look expensive. Taking the strongest-momentum names among them adds the momentum effect. The combination is this terminal's, not a published strategy.",
        "use": 'A systematic portfolio, rebalanced monthly as tested.',
        "tested": 'Point-in-time S&P 500 members in the top 30% by gross profit / assets (Finance and Utilities excluded), then the top 25 by 12-1 return, monthly, equal weight.',
        "reading": [["Robert Novy-Marx (2013), 'The Other Side of Value: The Gross Profitability Premium', Journal of Financial Economics", 'https://doi.org/10.1016/j.jfineco.2013.01.003'], ["Jegadeesh & Titman (1993), 'Returns to Buying Winners and Selling Losers', Journal of Finance", 'https://doi.org/10.1111/j.1540-6261.1993.tb04702.x']],
        "practice": 'Paper-hold the list in equal weights, rebalance monthly, and compare with RSP. Watch how much turnover the momentum step causes: costs are part of the result.',
        "rank_key": 'mom12_1',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'ranks 26-50 by 12-1 return inside the top 30% by gross profit / assets',
        "rank_by": "12-1 return",
        "columns": ["gpa", "mom12_1", "gross_margin", "roic", "off_high"],
        "backtest": 'Quality+Momentum: GP/A top 30% -> top 25 by 12-1',
        "note": 'Novy-Marx: gross profitability predicts about as well as book/market. Combined with momentum here: not significant.',
    },
    {
        "id": "trending_value", "name": "Trending Value", "family": "Academic",
        "setups": "trending_value",
        "source": "James O'Shaughnessy, 'What Works on Wall Street' (4th ed.)",
        "summary": "Cheapest decile on six value ratios, then the 25 with the best 6-month return.",
        "rules": ["Value composite (ours, close to O'Shaughnessy's Value Composite Two): average percentile of E/P, B/P, S/P, "
                  "operating cash flow/P, EBIT/EV and shareholder yield — he uses EBITDA/EV and price/cash flow; EBIT/EV "
                  "matches the SEC backtest, which has no D&A (needs ≥ 4 of 6; a loss ranks as expensive)",
                  "Cheapest 10%", "Then top 25 by 6-month return"],
        "idea": 'Cheap stocks beat expensive ones over time, but many cheap stocks are cheap for a reason. Requiring the cheapest to also be rising (6-month return) avoids most value traps.',
        "use": "O'Shaughnessy holds the 25 for a year and rebalances annually.",
        "tested": 'The same six-ratio composite from SEC filings, cheapest decile of point-in-time S&P 500 members, then the top 25 by 6-month return, rebalanced monthly (not annually as in the book).',
        "reading": [["James O'Shaughnessy, 'What Works on Wall Street' (4th ed., 2011)", 'https://openlibrary.org/search?q=What+Works+on+Wall+Street+O%27Shaughnessy']],
        "practice": 'Paper-buy all 25 in equal weights, hold a year, rebalance, and compare with RSP. Look up why each name is cheap: a value list holds many unloved businesses, and that is the point.',
        "rank_key": 'r6m',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'ranks 26-50 by 6-month return inside the cheapest 10%',
        "rank_by": "6-month return",
        "columns": ["value_score", "pe", "pb", "ev_ebitda", "shareholder_yield", "r6m"],
        "backtest": 'Trending Value: value top decile -> top 25 by 6m',
        "note": 'Book claim 21.2%/yr (1964-2009, in-sample, by the author).',
    },
    {
        "id": "luk_pullback", "name": "Leader Pullback (Martin Luk)", "family": "Practitioner",
        "setups": "luk_pullback",
        "source": "Martin Luk — US Investing Champion 2025 (+969.8%), 2024 6th (+283.1%)",
        "summary": "A strong stock resting at support, ready to turn: buy the break of the prior "
                   "day's high with a stop under the pullback low (here 1-3%; his are mostly 1-5%), risking 0.5% of the account.",
        "rules": ["Leader: top 25% by combined 1/3/6-month return rank, up 30%+ over one of them, 50-day average dollar volume ≥ $20M (the cut and the liquidity floor are ours)",
                  "Resting: higher lows, daily ranges contracting, above the 9 and 21 EMA, 21 > 50 EMA",
                  "Zone: on one of the last 3 sessions the low came to within 2% above that day's 21 EMA or below it, but not more than 2% under its 50 EMA",
                  "Entry: a buy stop at today's high (ours, a daily proxy; his trigger is intraday: dip, turn, break the prior candle, per the hb_stocks summary)",
                  "Stop: just under the 3-session pullback low (at least 1% away); a setup needing more than 3% is skipped",
                  "Size: shares so the stop costs 0.5% of the account (Luk: 0.5-1% per trade)",
                  "Exits (ours, after the hb_stocks summary): a third at 3R, a third at 5R, the rest trails the 9 EMA; Luk's own stated rule is the 9 EMA trailing stop"],
        "idea": 'A market leader that pulls back in an orderly way to its rising 21-day EMA, and holds, usually resumes its trend. Entering at that support allows a very tight stop, so a small loss buys a large potential win.',
        "use": "Luk enters intraday as the stock dips, turns and breaks the prior candle's high, risks 0.5-1% of the account per trade, and takes partial profits into strength, trailing with the 9 EMA. The columns here are a plan from the last close.",
        "tested": "As individual trades on daily bars: a buy stop at the setup day's high, filled the next session, the stop and exits above, 0.5% risk, compared with random entries with the same exits; on the S&P 500 2010-26 and on today's stocks ≥ $300M 2022-26.",
        "reading": [["Martin Luk's own interviews and posts; no book. The rules here follow the playbook summary in the hb_stocks thread on X (2026-10-19)", 'https://x.com/hb_stocks/status/2112038539676574098'],
                    ["Martin Luk, his own review of USIC 2024 (+283%): stops, risk per trade, the 9 EMA trail", 'https://tradingresourcehub.substack.com/p/martin-luk-283-usic-2024-key-lessons']],
        "practice": 'Use the plan columns: set your account size and risk, paper-place a buy stop at Entry with the Stop beneath it, and if filled sell a third at 3R, a third at 5R and trail the rest under the 9 EMA. Log every trade in R. Mechanically the record is a losing average, so practise to see whether your own reading of the intraday turn improves on it before any money is at risk.',
        "rank_key": '',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'leaders resting in the pattern (higher lows, contracting ranges, above the 9 and 21 EMA, 21 above 50) that have not yet touched the 21 EMA, with their 3-session low within 5% above it',
        "rank_by": "Combined 1/3/6-month rank",
        "columns": ["entry", "stop", "risk_pct", "target3", "rs", "group_rs", "adr20"],
        "backtest": "Luk pullback (trades, 0.5% risk)",
        "note": "Measured as trades, not a list. Mechanically on daily bars it did WORSE than random "
                "entries with the same exits, on the S&P 500 and on today's small and mid caps alike: "
                "losses run past 1R because stocks gap through a 1-3% stop, and the rest-at-support "
                "filter picked worse moments than chance. Whatever his edge is lives in the intraday "
                "trigger and theme judgment, which a screen does not have. Use the list for candidates "
                "and the plan for sizing; the plan is the part with a defined risk.",
    },
    {
        "id": "low_vol", "name": "Low Volatility", "family": "Academic",
        "setups": "low_vol",
        "source": "Blitz & van Vliet (2007), 'The Volatility Effect'",
        "summary": "The calmest decile by one-year realised volatility — a defensive tilt.",
        "rules": ["Annualised volatility of daily returns, past year, at least 200 sessions (ours; Blitz & van Vliet use 3-year weekly volatility)",
                  "Not held still by an offer: volatility of the last 60 sessions ≥ 10% (ours; not in the test)",
                  "Lowest 10% of those"],
        "idea": 'Low-volatility stocks have historically earned about the market\'s return with much smaller swings, while the most volatile earned far less (Blitz & van Vliet: 5.9%/yr between the lowest- and highest-volatility deciles, 1986-2006) — the low-volatility anomaly, which contradicts the textbook trade-off between risk and return.',
        "use": 'A defensive sleeve held as a diversified portfolio and rebalanced periodically; it gives up return in strong bull markets led by high-beta stocks.',
        "tested": 'Lowest decile of point-in-time S&P 500 members by one-year volatility, equal weight, rebalanced monthly.',
        "reading": [["Blitz & van Vliet (2007), 'The Volatility Effect: Lower Risk Without Lower Return', Journal of Portfolio Management", 'https://doi.org/10.3905/jpm.2007.698039'], ["Baker, Bradley & Wurgler (2011), 'Benchmarks as Limits to Arbitrage: Understanding the Low-Volatility Anomaly', Financial Analysts Journal", 'https://doi.org/10.2469/faj.v67.n1.4']],
        "practice": 'Paper-hold the list, rebalance monthly or quarterly, and compare both the return and the worst drop with RSP: its claim is a smoother ride, not more return.',
        "rank_asc": True,  # lowest first
        "rank_key": 'vol252',  # the column the list is ranked by ("" = a score with no column)
        "setup_desc": 'the next decile: the names just above the calmest 10% by one-year volatility',
        "rank_by": "Volatility, lowest first",
        "columns": ["vol252", "r12m", "div_yield", "pe", "off_high"],
        "backtest": 'Low volatility (lowest decile)',
        "note": 'Behind the index in three of the four periods (ahead only in 2015-19), with about the smallest drawdown of any screen: a risk choice, not a return one.',
    },
]


_TT = next(st for st in STRATEGIES if st["id"] == "trend_template")
next(st for st in STRATEGIES if st["id"] == "rs_leaders")["rules"] = (
    _TT["rules"] + ["50-day average dollar volume ≥ $20M (ours; not in the test)", "Then the 25 with the highest RS rating"])


LIQUID_MIN = 20e6   # average daily dollar volume, 50 days: the breakout and pullback screens' floor
# Annualised volatility of the last 60 sessions under which a price is held by
# something other than trading, a cash offer above all. On 2026-12-18, of 1,686
# stocks: ten at 2-7% (TXNM, being bought at $61.25, among them), CZR 8%, GSAT 10%,
# then nothing until 13%; the calm ordinary ones (FE, L, EVRG, BRK-B) from 14%.
PINNED_VOL = 0.10


def _top(series, n=None, frac=None):
    s = series.dropna().sort_values(ascending=False, kind="stable")
    if frac is not None:
        n = max(1, int(round(len(s) * frac)))
    return list(s.index[:n])


def fetch_quotes(tv_symbols):
    """TradingView quotes for explicit symbols (SPY is not in the stock
    universe) -> {yahoo symbol: record}, same fields as parse_universe."""
    import urllib.request
    payload = {"symbols": {"tickers": list(tv_symbols)}, "columns": list(TV_COLUMNS)}
    req = urllib.request.Request(
        TV_URL, data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json", "User-Agent": "Mozilla/5.0"})
    rows = json.loads(urllib.request.urlopen(req, timeout=30).read()).get("data") or []
    return parse_universe(rows)  # the one decoder for TradingView rows


# A quote is spliced onto the Yahoo history only if OUR change vs Yahoo's
# previous close agrees with TradingView's OWN change vs its previous close.
# A real move — a +35% earnings gap — agrees, so it is kept; a split Yahoo has
# not absorbed yet makes them disagree by >= 33 points (2:1: -50% vs ~0%).
# History is fetched once per close (the evening before), so its previous
# close is TradingView's previous close and the two changes agree to rounding.
# 1.5 points of slack separates even a 20:19 split (5 points) and a 10% stock
# dividend (9). What it does NOT cover is a history fetched this MORNING on an
# ex-dividend day (Yahoo re-bases yesterday by the dividend) — such a name falls
# back to its last close and is counted: truth over coverage. No gap-size
# rule: the discriminator is consistency, not magnitude.
LIVE_CHANGE_TOL = 0.015


def _delay_minutes(mode):
    """TradingView's update_mode -> minutes of delay: "delayed_streaming_900"
    -> 15, "streaming" -> 0, anything unrecognised -> None (unknown)."""
    if not isinstance(mode, str):
        return None
    if mode == "streaming":
        return 0
    m = re.search(r"delayed\w*?_(\d+)$", mode)
    return int(m.group(1)) // 60 if m else None


def apply_live_bars(frames, quotes, now=None):
    """During the session, today's bar from TradingView's quote replaces or
    appends today's row of each Yahoo history — an intraday refresh then needs
    no Yahoo request per name. A quote is used only if its bar is TODAY's
    session, O/H/L/C are present and consistent (low <= open, close <= high),
    and our change vs the previous close agrees with TradingView's own change
    (LIVE_CHANGE_TOL) — a split the history has not absorbed makes them
    disagree; a genuine big move does not.

    Every OTHER name loses today's partial Yahoo row, if it has one: it then
    shows its last real close, never a bar frozen at whenever Yahoo was last
    asked. Returns (frames, info) with the counts, the WORST delay among the
    quotes used, and the time their prices are from (the median quote's update
    time minus that delay — update_time is when the delayed quote was sent).
    """
    now = now or datetime.now(timezone.utc)
    info = {"applied": 0, "on_last_close": 0, "price_time": None, "delayed_min": None}
    if not in_session(now):
        return frames, info
    today = now.astimezone(_et()).date()
    # The previous session = the most common last date (before today) across
    # all histories — holidays included, and robust to any one series being
    # stale (SPY alone was a single point of failure: its failed chunk made
    # every current name look stale and let the stale ones through). A history
    # that does not end there is missing a day; no live bar across the hole.
    from collections import Counter
    lasts = Counter()
    for f in frames.values():
        if f is None or f.empty:
            continue
        before_dates = [d for d in f.index if d.date() < today]
        if before_dates:
            lasts[before_dates[-1].date()] += 1
    prev_session = lasts.most_common(1)[0][0] if lasts else None
    updates, delays = [], []
    out = dict(frames)
    for sym, f in frames.items():
        if f is None or f.empty:
            continue
        idx = f.index
        day = pd.Timestamp(today)
        if idx.tz is not None:
            day = day.tz_localize(idx.tz)
        before = f[idx < day]
        q = quotes.get(sym) or {}
        t = q.get("q_time")
        o, h, l, c, v = (q.get(k) for k in ("q_open", "q_high", "q_low", "q_close", "q_volume"))
        tv_change = q.get("q_change")
        prev = before["Close"].dropna()
        usable = (
            t is not None
            and datetime.fromtimestamp(t, timezone.utc).astimezone(_et()).date() == today
            and None not in (o, h, l, c) and tv_change is not None
            and 0 < l <= min(o, c) and max(o, c) <= h
            and not prev.empty and abs((c / prev.iloc[-1] - 1) - tv_change) <= LIVE_CHANGE_TOL
            and (prev_session is None or prev.index[-1].date() == prev_session)
        )
        if usable:
            g = before.copy()
            g.loc[day] = {"Open": o, "High": h, "Low": l, "Close": c,
                          "Volume": v if v is not None else np.nan,
                          **({"Stock Splits": 0.0} if "Stock Splits" in g.columns else {})}
            out[sym] = g
            if sym != BENCHMARK:
                info["applied"] += 1
            if q.get("q_update"):
                updates.append(q["q_update"])
            delays.append(_delay_minutes(q.get("q_mode")))
        else:
            if len(before) < len(f):
                out[sym] = before  # drop the partial: its last real close stands
            if sym != BENCHMARK:
                info["on_last_close"] += 1
    if delays:
        info["delayed_min"] = None if any(d is None for d in delays) else max(delays)
    if updates and info["delayed_min"] is not None:
        # unknown delay -> unknown price time: the send time is NOT the price time
        med = float(np.median(updates)) - 60 * info["delayed_min"]
        info["price_time"] = datetime.fromtimestamp(med, timezone.utc).astimezone(_et()).strftime("%H:%M ET")
    return out, info


PRICE_GAP_WINDOW = 21  # sessions


def price_gaps(close, exempt=()):
    """Names whose Yahoo history has a hole in its last PRICE_GAP_WINDOW
    sessions: a session missing between two it has, or both of the last two
    missing. A history that starts inside the window (a new listing) has no
    hole for it; one missing only the last row is a name today's live bar did
    not reach, ranked on its last close as before."""
    # judged on the sessions most names traded: a stray date (a holiday bar
    # for a few names) must not make every other history look holed
    window = close.iloc[-PRICE_GAP_WINDOW:]
    recent = window[window.notna().mean(axis=1) >= 0.5] if window.shape[1] else window
    out = []
    for c in recent.columns:
        s_ = recent[c]
        first, last = s_.first_valid_index(), s_.last_valid_index()
        if first is None:
            if c not in exempt:  # an old cache ending before the window is "older prices"
                out.append(c)
            continue
        inside = s_.loc[first:last].isna().any()
        tail_gone = c not in exempt and len(s_) >= 2 and s_.iloc[-2:].isna().all()
        if inside or tail_gone:
            out.append(c)
    return sorted(out)


def compute(fund, frames, extras=None, now=None, stale=(), spun=None):
    """Metrics for every name with prices, and each strategy's ranked list.

    `fund` = parse_universe() output, `frames` = load_prices() output.
    `spun` = spun_off() of the frames as downloaded, when live bars have since
    replaced today's row (and with it a spin-off dated today).
    """
    spun = {s: d for s, d in (spun_off(frames, now, fund) if spun is None else spun).items() if s in fund}
    if spun:
        fund = {s: ({k: v if k in SPIN_KEEP else None for k, v in r.items()} if s in spun else r)
                for s, r in fund.items()}
    close, high, low, volume = panels(frames)
    # Keep only sessions most names traded. One frame with an extra row — a
    # pre-market stub with volume and no prices, a holiday bar, SPY's own
    # dates — becomes a union-index row that is NaN for everyone else; read as
    # "the last session" it blanked every 1D change and dated the scan to a
    # day that had not traded.
    # Near-empty rows only: mid-session, a real day can have today's bar for
    # well under half the names (a failed chunk serves the rest stale), and
    # dropping it would discard the fresh prices and date the scan yesterday.
    real = close.notna().sum(axis=1) >= max(3, 0.05 * close.shape[1])
    close, high, low, volume = close[real], high[real], low[real], volume[real]
    spy = close.pop(BENCHMARK) if BENCHMARK in close.columns else None
    for p in (high, low, volume):
        if BENCHMARK in p.columns:
            p.drop(columns=BENCHMARK, inplace=True)
    # a name served from an older cache (its download failed) ends early by
    # design and is reported as such ("on older prices"): only holes count
    gaps = price_gaps(close, exempt=set(stale))
    raw_close = close.copy()  # the chart keeps what was traded, holes and all
    if gaps:
        # not ranked on price: a forward fill would carry the last close across
        # the hole (SNDK 2026-11-25: Yahoo skipped three sessions, $94.39
        # carried against $73.61 traded, RS 79 against about 28)
        for p in (close, high, low, volume):
            p.loc[:, [g for g in gaps if g in p.columns]] = np.nan
    sig = price_signals(close, high, low, volume)
    last = {k: v.iloc[-1] for k, v in sig.items()}

    syms = sorted(s for s in close.columns if s in fund)
    df = pd.DataFrame(index=syms)
    px = close.ffill().iloc[-1]
    df["price"] = px.reindex(syms)
    # a name left out on price shows the scanner's close of the same last
    # session, if it has one; never the close from before its hole
    last_day = close.index[-1].date() if len(close.index) else None
    for g in gaps:
        r_ = fund.get(g) or {}
        t_ = r_.get("q_time")
        same = t_ is not None and last_day is not None and \
            datetime.fromtimestamp(t_, timezone.utc).astimezone(_et()).date() == last_day
        if g in df.index:
            df.at[g, "price"] = r_.get("q_close") if same and r_.get("q_close") else np.nan
    # Unfilled: a name with no bar on the last session has NO 1-day change —
    # yesterday's close twice would print a confident +0.0%.
    if len(close) > 1:
        df["chg_1d"] = (close.iloc[-1] / close.iloc[-2] - 1).reindex(syms)
    else:
        df["chg_1d"] = np.nan
    for k in ("r1m", "r3m", "r6m", "r12m", "mom12_1", "vol252", "vol60", "adr20", "off_high",
              "above_low", "dollar_vol50", "tt_count", "sma10", "sma20", "rs_raw"):
        df[k] = last[k].reindex(syms)
    df["tt_core"] = last["tt_core"].reindex(syms).fillna(False).astype(bool)
    # RS rating 1..99 — a percentile against THIS universe, like IBD's
    df["rs"] = (pct_rank(df["rs_raw"]) * 98 + 1).round()

    f = pd.DataFrame.from_dict(fund, orient="index").reindex(syms)
    for k in ("name", "sector", "industry", "mcap", "piotroski", "roic", "roe", "gross_margin",
              "eps_growth_q", "eps_growth_fy", "rev_growth", "pe", "pb", "ps", "ev_ebitda",
              "div_yield", "next_earnings"):
        df[k] = f[k] if k in f.columns else np.nan

    num = lambda c: pd.to_numeric(f[c], errors="coerce") if c in f.columns else pd.Series(np.nan, index=syms)
    operating = ~f["sector"].isin(NON_OPERATING_SECTORS) if "sector" in f.columns else pd.Series(True, index=syms)
    ev, ebit, assets, mcap = num("ev"), num("ebit"), num("total_assets"), num("mcap")
    df["earnings_yield"] = (ebit / ev).where((ev > 0) & operating)
    df["gpa"] = (num("gross_profit") / assets).where((assets > 0) & operating)
    # Greenblatt's return on capital: EBIT / (net working capital + net fixed
    # assets), only where that capital is positive — the backtest's measure
    fa_t = num("fa_turnover")
    capital = num("working_capital") + (num("revenue") / fa_t).where(fa_t > 0)
    df["roc"] = (ebit / capital).where((capital > 0) & operating)
    # TradingView reports an explicit 0 for a non-payer / non-repurchaser, so a
    # null is UNKNOWN: either part absent makes the sum absent, never "0 + x".
    df["shareholder_yield"] = num("div_yield") + num("buyback_yield")
    # Value composite: higher = cheaper. Yields, not multiples, so a loss or a
    # negative book ranks as the MOST expensive (a negative yield) instead of
    # dropping out and letting the name qualify on the ratios that flatter it.
    # Same six as the backtest that supplies the evidence: E/P, B/P, S/P,
    # CFO/P, EBIT/EV (O'Shaughnessy uses EBITDA/EV; the SEC test had no D&A),
    # shareholder yield.
    pb = num("pb")
    ocf, rev, ni = num("ocf"), num("revenue"), num("net_income")
    pos = mcap > 0
    value = pd.DataFrame({
        "ep": (ni / mcap).where(pos), "bp": (num("total_equity") / mcap).where(pos).fillna((1 / pb).where(pb > 0)), "sp": (rev / mcap).where(pos),
        "cfp": (ocf / mcap).where(pos), "ey": (ebit / ev).where(ev > 0),
        "shy": df["shareholder_yield"],
    })
    vr = value.rank(pct=True)
    df["value_n"] = vr.notna().sum(axis=1)  # ratios present (a loss still counts)
    df["value_score"] = vr.mean(axis=1).where(df["value_n"] >= 4)

    # Quality at a fair price. Facts first, the price last: `mos` is how far the
    # market value sits below the estimated value (negative = above it).
    buf = {}
    for s_ in syms:
        r_ = fund[s_]
        if not operating[s_]:
            continue
        x = buffett_facts(r_.get("ni_h"), r_.get("fcf_h"), r_.get("gp_h"), r_.get("rev_h"),
                          r_.get("fy_h") or [], r_.get("net_income"))
        tests = buffett_quality(x, r_.get("roe"), r_.get("roic"), r_.get("total_debt"))
        mc = r_.get("mcap")
        val = x.get("value")
        buf[s_] = {"facts": x, "tests": dict(tests), "good": all(ok for _, ok in tests),
                   "mos": 1 - mc / val if val and mc and mc > 0 else None}
    col = lambda fn: pd.Series({s_: fn(buf[s_], fund[s_]) for s_ in buf}, dtype=float).reindex(syms)
    df["mos"] = col(lambda b_, r_: b_["mos"])
    # a share, at the price the market cap was struck on (the same response):
    # the price column is Yahoo's or a later bar, and the ratio of the two
    # would be in the value
    df["fair_value"] = col(lambda b_, r_: b_["facts"]["value"] / r_["mcap"] * r_["q_close"]
                           if b_["mos"] is not None and r_.get("q_close") else None)
    df["owner_yield"] = col(
        lambda b_, r_: b_["facts"]["owner"] / r_["mcap"] if b_["facts"] and (r_.get("mcap") or 0) > 0 else None)
    df["ni_growth"] = col(lambda b_, r_: b_["facts"].get("growth"))
    df["debt_years"] = col(
        lambda b_, r_: r_["total_debt"] / b_["facts"]["ni_avg"]
        if b_["facts"] and b_["facts"]["ni_avg"] > 0 and r_.get("total_debt") is not None else None)
    good = pd.Series({s_: b_["good"] for s_, b_ in buf.items()}, dtype=bool).reindex(syms, fill_value=False)

    # Growth at a reasonable price. Whole-company numbers on both sides of the
    # ratio — net income growth over market cap / net income — because that is
    # what the SEC history can test (its share counts are not split-safe).
    lyn = {}
    for s_ in syms:
        r_ = fund[s_]
        if not operating[s_]:
            continue
        x = lynch_facts(r_.get("ni_h"), r_.get("fy_h") or [])
        mc, e = r_.get("mcap"), r_.get("net_income")
        pe = mc / e if mc is not None and e is not None and mc > 0 and e > 0 else None
        tests = lynch_tests(x, e, r_.get("total_debt"), r_.get("total_equity"))
        lyn[s_] = {"facts": x, "tests": dict(tests), "good": all(ok for _, ok in tests), "pe": pe,
                   "ratio": lynch_ratio(x.get("growth"), r_.get("div_yield"), pe)}
    lcol = lambda fn: pd.Series({s_: fn(l_, fund[s_]) for s_, l_ in lyn.items()}, dtype=float).reindex(syms)
    df["lynch_ratio"] = lcol(lambda l_, r_: l_["ratio"])
    df["lynch_pe"] = lcol(lambda l_, r_: l_["pe"])
    df["lynch_growth"] = lcol(lambda l_, r_: l_["facts"].get("growth"))
    # the price at which the P/E equals the growth rate ("fairly priced"),
    # the multiple capped as TradingView's Peter Lynch Value caps it; and his
    # chart's earnings line, 15 x earnings. A share, at the price the market
    # cap was struck on (see fair_value).
    a_share = lambda l_, r_, mult: (r_["q_close"] * mult / l_["pe"] if l_["pe"] and r_.get("q_close") else None)
    df["lynch_value"] = lcol(lambda l_, r_: a_share(l_, r_, min(l_["facts"]["growth"] * 100, LYNCH["value_pe_max"]))
                             if (l_["facts"].get("growth") or 0) > 0 else None)
    df["lynch_line"] = lcol(lambda l_, r_: a_share(l_, r_, LYNCH["line_pe"]))
    df["debt_cap"] = lcol(lambda l_, r_: r_["total_debt"] / (r_["total_debt"] + r_["total_equity"])
                          if r_.get("total_debt") is not None and r_["total_debt"] >= 0
                          and (r_.get("total_equity") or 0) > 0 else None)
    lgood = pd.Series({s_: l_["good"] for s_, l_ in lyn.items()}, dtype=bool).reindex(syms, fill_value=False)

    lists = {}
    rs = df["rs"]
    lists["buffett"] = _top(df["mos"][good & (df["mos"] >= 0)], n=BUFFETT["n"])
    lists["lynch"] = _top(df["lynch_ratio"][lgood & (df["lynch_ratio"] >= LYNCH["ratio"])], n=LYNCH["n"])
    tt = df["tt_core"] & (rs >= 70)
    # ordered on the unrounded composite: the 1-99 rating ties often (13
    # names at 97 on 2026-11-25), and a tie then fell to the ticker's letters
    rs_x = df["rs_raw"]
    lists["trend_template"] = _top(rs_x[tt])
    # A thin stock tops a ranking on a handful of trades (MGRT: $0.6M a day,
    # first in both lists for weeks in Dec 2026).
    liquid = df["dollar_vol50"] >= LIQUID_MIN
    rs_pool, mom_pool = rs_x[tt & liquid], df["mom12_1"][liquid]
    lists["rs_leaders"] = _top(rs_pool, n=25)
    lists["momentum"] = _top(mom_pool, frac=0.10)
    can = ((df["eps_growth_q"] >= 0.25) & (df["eps_growth_fy"] >= 0.25) & (df["roe"] >= 0.17)
           & (df["off_high"] >= -0.15) & (rs >= 80))
    lists["canslim"] = _top(rs_x[can])
    combo = pct_rank(df["r1m"]) + pct_rank(df["r3m"]) + pct_rank(df["r6m"])
    leaders = combo >= combo.quantile(0.95)
    brk = (leaders & (df["adr20"] >= 0.04) & (df["off_high"] >= -0.15)
           & (df["price"] > df["sma10"]) & (df["price"] > df["sma20"])
           & (df["dollar_vol50"] >= 20e6))
    lists["breakout"] = _top(combo[brk])
    both = df["earnings_yield"].notna() & df["roc"].notna()
    magic = -(df["earnings_yield"][both].rank(ascending=False) + df["roc"][both].rank(ascending=False))
    lists["magic_formula"] = _top(magic, n=30)
    pio = df["piotroski"] >= 8
    # cheapest positive book first; a passer with no or negative book value is
    # still a passer, listed after them (TradingView gives no P/B for negative
    # equity: DPZ, MCD, SBUX)
    pio_key = (-df["pb"].where(df["pb"] > 0)).fillna(-np.inf)
    lists["piotroski"] = list(pio_key[pio].sort_values(ascending=False, kind="stable").index)
    gpa_pool = _top(df["gpa"], frac=0.30)
    lists["quality_momentum"] = _top(df["mom12_1"].reindex(gpa_pool), n=25)
    cheap = _top(df["value_score"], frac=0.10)
    lists["trending_value"] = _top(df["r6m"].reindex(cheap), n=25)
    # A stock being bought for cash trades at the offer: calm by contract.
    calm_pool = -df["vol252"][~(df["vol60"] < PINNED_VOL)]
    lists["low_vol"] = _top(calm_pool, frac=0.10)

    # Leader pullback: the same leader rank the trade backtest uses, over THIS
    # universe, on the last COMPLETED session. Mid-session the last bar is
    # still moving — its high (the entry) and low (the stop) change by the
    # minute, and names without today's bar yet would drop out of the rank.
    now = now or datetime.now(timezone.utc)
    k = -1
    if len(close.index) > 1 and in_session(now) and \
            close.index[-1].strftime("%Y-%m-%d") == now.astimezone(_et()).strftime("%Y-%m-%d"):
        k = -2
    plan_asof = close.index[k].strftime("%Y-%m-%d") if len(close.index) else None
    one = {n: sig[n].iloc[[k]].reindex(columns=syms) for n in ("r1m", "r3m", "r6m", "dollar_vol50")}
    lead, combo_pb = pullback_leaders(one, pd.DataFrame(True, index=one["r1m"].index, columns=syms))
    pb_trig = pd.Series(False, index=syms)
    rest = sig["pb_rest"].iloc[k].reindex(syms).fillna(False).astype(bool)
    pb = lead.iloc[-1] & rest
    if k == -2:
        # Mid-session the plan is yesterday's — and today may already have
        # acted on it: a high through the entry means the buy stop fired (a new
        # order would fill at the market, risk far past 1R), a low through the
        # stop means the setup failed. Neither is a pending plan.
        th, tl = high.iloc[-1].reindex(syms), low.iloc[-1].reindex(syms)
        e_, s_ = sig["pb_entry"].iloc[k].reindex(syms), sig["pb_stop"].iloc[k].reindex(syms)
        pb_trig = (th >= e_).fillna(False) | (tl <= s_).fillna(False)
        pb &= ~pb_trig
    df["entry"] = sig["pb_entry"].iloc[k].reindex(syms).where(pb)
    df["stop"] = sig["pb_stop"].iloc[k].reindex(syms).where(pb)
    df["risk_pct"] = 1 - df["stop"] / df["entry"]
    df["target3"] = df["entry"] + 3 * (df["entry"] - df["stop"])
    df["target5"] = df["entry"] + 5 * (df["entry"] - df["stop"])
    lists["luk_pullback"] = _top(combo_pb.iloc[-1][pb])

    # Industry strength ("hot themes": several names in one group running
    # together): an industry's median RS, as a 1..99 percentile across
    # industries with >= 3 names, and how many of its names have RS >= 80.
    if "industry" in df.columns:
        g = df.groupby("industry")["rs"]
        med = g.median().where(g.count() >= 3)
        df["group_rs"] = df["industry"].map((med.rank(pct=True) * 98 + 1).round())
        # 0 only where the industry is KNOWN; an unknown industry is absent
        df["group_leaders"] = df["industry"].map(df[df["rs"] >= 80].groupby("industry").size()) \
            .where(df["industry"].isna(), lambda x: x.fillna(0))

    market = {}
    if spy is not None and spy.notna().sum() > 200:
        sp = spy.dropna()
        market = {"spy": float(sp.iloc[-1]),
                  "above50": bool(sp.iloc[-1] > sp.rolling(50).mean().iloc[-1]),
                  "above200": bool(sp.iloc[-1] > sp.rolling(200).mean().iloc[-1])}
    # How broad the market is, counted over this universe (the weekly brief's
    # line): stocks above their averages, stocks up over 5 sessions, and the
    # sectors by their median stock's 5-session return. Only names with both
    # numbers are counted; a count over nothing is absent, not 0%.
    def share(cond, *known):
        k_ = pd.concat(known, axis=1).notna().all(axis=1)
        return float(cond[k_].mean()) if k_.any() else None
    r5 = (close.iloc[-1] / close.iloc[-6] - 1).reindex(syms) if len(close) > 5 else pd.Series(np.nan, index=syms)
    sma = {n_: last[f"sma{n_}"].reindex(syms) for n_ in (50, 200)}
    by = r5.groupby(f["sector"]).agg(["median", "count"]) if "sector" in f.columns else pd.DataFrame()
    market.update({
        "above200_share": share(df["price"] > sma[200], df["price"], sma[200]),
        "above50_share": share(df["price"] > sma[50], df["price"], sma[50]),
        "up5_share": share(r5 > 0, r5),
        "sectors": [s_ for s_, r_ in by.sort_values("median", ascending=False, kind="stable").iterrows()
                    if r_["count"] >= 10] if len(by) else [],
    })
    asof = close.index[-1].strftime("%Y-%m-%d") if len(close.index) else None
    if extras is not None:
        # NOT df.attrs: pandas deep-copies attrs into every derived frame
        extras["closes"] = raw_close.iloc[-CHART_BARS:]
        extras["plan_asof"] = plan_asof
        extras["price_gaps"] = [g for g in gaps if g in fund]
        extras["spun_off"] = sorted(spun)
        extras["setups"] = setting_up(df, sig, lists, {
            "k": k, "magic": magic, "gpa_pool": gpa_pool, "cheap": cheap, "combo": combo,
            "combo_pb": combo_pb.iloc[-1], "lead": lead.iloc[-1], "good": good, "lgood": lgood,
            "mom_pool": mom_pool, "calm_pool": calm_pool})
        extras["examples"] = worked_examples(df, sig, lists, {
            "combo": combo, "magic": magic, "gpa_pool": gpa_pool, "cheap": cheap,
            "combo_pb": combo_pb.iloc[-1], "one": {n: v.iloc[-1] for n, v in one.items()},
            "k": k, "pb_trig": pb_trig, "sector_ok": operating, "good": good, "buffett": buf, "fund": fund,
            "lgood": lgood, "lynch": lyn, "rs_pool": rs_pool, "mom_pool": mom_pool, "calm_pool": calm_pool})
    return df, lists, market, asof


def _pc(x, signed=False):
    return "—" if x is None or not np.isfinite(x) else (f"{x * 100:+.1f}%" if signed else f"{x * 100:.1f}%")


def _usd(x):
    return "—" if x is None or not np.isfinite(x) else f"${x:,.2f}"


def _m(x):
    return "—" if x is None or not np.isfinite(x) else f"${x / 1e6:,.0f}M"


def _ok(x):
    return bool(x) if x is not None and not (isinstance(x, float) and np.isnan(x)) else False


def worked_examples(df, sig, lists, ctx):
    """Each strategy's rules checked on two real stocks with the scan's own
    numbers: today's first pick, and the first name that missed (the best
    ranked by the strategy's own key that is not on the list). The checks are
    the SAME comparisons compute() applies, on the same series — a test
    asserts the pick passes every one and the miss fails at least one."""
    k = ctx["k"]
    at = lambda name, sym, i=-1: float(sig[name][sym].iloc[i]) if sym in sig[name].columns else np.nan
    v = lambda col, sym: df.at[sym, col] if col in df.columns and sym in df.index else np.nan
    C = lambda rule, value, ok: {"rule": rule, "value": value, "ok": _ok(ok)}

    def pos(series, sym):
        s = series.dropna().sort_values(ascending=False, kind="stable")
        return (list(s.index).index(sym) + 1 if sym in s.index else None), len(s)

    def ranked(rule, series, sym, n):
        p, total = pos(series, sym)
        return C(rule, f"#{p} of {total}" if p else "not in the ranked pool (a rule above, or no value)",
                 p is not None and p <= n)

    def template(sym):
        px, s50, s150, s200 = v("price", sym), at("sma50", sym), at("sma150", sym), at("sma200", sym)
        prev = at("sma200", sym, -22) if len(sig["sma200"]) > 21 else np.nan
        lo, hi = at("lo52", sym), at("hi52", sym)
        return [
            C("Close above the 150- and 200-day SMA", f"{_usd(px)} vs {_usd(s150)} / {_usd(s200)}",
              px > s150 and px > s200),
            C("150-day SMA above the 200-day", f"{_usd(s150)} vs {_usd(s200)}", s150 > s200),
            C("200-day SMA rising over 21 sessions", f"{_usd(s200)} vs {_usd(prev)}", s200 > prev),
            C("50-day SMA above the 150- and 200-day", f"{_usd(s50)} vs {_usd(s150)} / {_usd(s200)}",
              s50 > s150 and s50 > s200),
            C("Close above the 50-day SMA", f"{_usd(px)} vs {_usd(s50)}", px > s50),
            C("At least 30% above the 52-week low", f"{_pc(v('above_low', sym), True)} (low {_usd(lo)})",
              px >= 1.30 * lo),
            C("Within 25% of the 52-week high", f"{_pc(v('off_high', sym), True)} (high {_usd(hi)})",
              px >= 0.75 * hi),
            C("RS rating at least 70", f"{v('rs', sym):.0f}", v("rs", sym) >= 70),
        ]

    rs = df["rs"]
    tt = df["tt_core"] & (rs >= 70)  # as compute() builds the Trend Template list
    mom, combo, magic = df["mom12_1"], ctx["combo"], ctx["magic"]
    pool_q = df["mom12_1"].reindex(ctx["gpa_pool"])
    pool_v = df["r6m"].reindex(ctx["cheap"])
    gpa_cut = df["gpa"].dropna().sort_values(ascending=False).iloc[len(ctx["gpa_pool"]) - 1] \
        if ctx["gpa_pool"] else np.nan
    val_cut = df["value_score"].dropna().sort_values(ascending=False).iloc[len(ctx["cheap"]) - 1] \
        if ctx["cheap"] else np.nan

    def decile(rule, series, sym, frac, fmt):
        s = series.dropna().sort_values(ascending=False, kind="stable")
        n = max(1, int(round(len(s) * frac)))
        p, total = pos(series, sym)
        cut = s.iloc[n - 1] if len(s) else np.nan
        return C(rule, f"{fmt(series.get(sym, np.nan))}; #{p} of {total}, the cut is #{n} at {fmt(cut)}"
                 if p else "no value", p is not None and p <= n)

    def luk(sym):
        one, cpb = ctx["one"], ctx["combo_pb"]
        r = [one["r1m"].get(sym, np.nan), one["r3m"].get(sym, np.nan), one["r6m"].get(sym, np.nan)]
        e, st = at("pb_entry", sym, k), at("pb_stop", sym, k)
        checks = [
            C("Leader: top 25% by combined 1/3/6-month rank", f"{_pc(cpb.get(sym, np.nan))} percentile",
              cpb.get(sym, np.nan) >= 0.75),
            C("Up 30%+ over 1, 3 or 6 months", " / ".join(_pc(x, True) for x in r), any(x >= 0.30 for x in r)),
            C("$20M+ average daily dollar volume (50 days)",
              _m(one["dollar_vol50"].get(sym, np.nan)), one["dollar_vol50"].get(sym, np.nan) >= 20e6),
            C("Higher lows: the last 10 sessions' low above the 10 before",
              f"{_usd(at('pb_low10', sym, k))} vs {_usd(at('pb_low10_prev', sym, k))}", at("pb_higher_lows", sym, k)),
            C("Daily ranges contracting (10-day vs 30-day average)",
              f"{_pc(at('pb_rng10', sym, k))} vs {_pc(at('pb_rng30', sym, k))}", at("pb_contracting", sym, k)),
            C("Close above the 9 and 21 EMA",
              f"{_usd(at('ema9', sym, k))} / {_usd(at('ema21', sym, k))}", at("pb_above", sym, k)),
            C("21 EMA above the 50 EMA", f"{_usd(at('ema21', sym, k))} vs {_usd(at('ema50', sym, k))}",
              at("pb_trend", sym, k)),
            C("A low at its day's 21 EMA (within 2%), above its 50 EMA, in the last 3 sessions",
              f"3-session low {_usd(at('pb_low', sym, k))}", at("pb_touched", sym, k)),
            C("Stop no more than 3% under the entry",
              f"entry {_usd(e)}, stop {_usd(st)}: {_pc(1 - st / e) if e else '—'}", at("pb_tight", sym, k)),
        ]
        if ctx["pb_trig"].get(sym, False):
            checks.append(C("Not already triggered or stopped today", "today's range crossed the entry or stop", False))
        return checks

    def buffett(sym):
        b_, r_, B_ = ctx["buffett"].get(sym), ctx["fund"].get(sym) or {}, BUFFETT
        sec = v("sector", sym)
        first = C("Not Finance or Utilities", sec if isinstance(sec, str) else "sector unknown",
                  ctx["sector_ok"].get(sym, False))
        if b_ is None:
            return [first]
        x, ok = b_["facts"], b_["tests"]
        n = x.get("years", 0)
        pc = lambda y: _pc(y) if y is not None else "—"
        return [
            first,
            C(f"{B_['years']} consecutive fiscal years of earnings and free cash flow",
              f"{n} years" if n else "fewer", ok["years"]),
            C("A profit in every one of them", f"{x.get('ni_pos', 0)} of {n}", ok["profit"]),
            C(f"Free cash flow in all but {B_['fcf_misses']}", f"{x.get('fcf_pos', 0)} of {n}", ok["cash"]),
            C(f"Earnings up {_pc(B_['growth'])} a year or more (3-year averages)", pc(x.get("growth")), ok["growth"]),
            C(f"Return on equity {_pc(B_['roe'])} or more", pc(r_.get("roe")), ok["roe"]),
            C(f"Return on invested capital {_pc(B_['roic'])} or more", pc(r_.get("roic")), ok["roic"]),
            C(f"Total debt within {B_['debt_years']:.0f} years of earnings",
              f"{v('debt_years', sym):.1f} years" if np.isfinite(v("debt_years", sym)) else "—", ok["debt"]),
            C(f"Worst gross margin at least {_pc(B_['gm_low'])} of the median year's",
              "fewer than 5 years reported" if n and not x["gm_years"] else pc(x.get("gm_low")), ok["margin"]),
            C(f"Last 12 months' earnings at least {_pc(B_['trend'])} of the 3-year average", pc(x.get("trend")),
              ok["trend"]),
            C("Priced at or below the estimated value",
              f"{_usd(v('price', sym))} vs {_usd(v('fair_value', sym))}; margin of safety {_pc(v('mos', sym), True)}",
              v("mos", sym) >= 0),
            ranked(f"Then the {B_['n']} widest margins of safety", df["mos"][ctx["good"] & (df["mos"] >= 0)], sym,
                   B_["n"]),
        ]

    def lynch(sym):
        l_, L = ctx["lynch"].get(sym), LYNCH
        sec = v("sector", sym)
        first = C("Not Finance or Utilities", sec if isinstance(sec, str) else "sector unknown",
                  ctx["sector_ok"].get(sym, False))
        if l_ is None:
            return [first]
        x, ok, r_ = l_["facts"], l_["tests"], ctx["fund"].get(sym) or {}
        n = x.get("years", 0)
        dc = v("debt_cap", sym)
        ratio = l_["ratio"]
        return [
            first,
            C(f"{L['years']} consecutive fiscal years reported", f"{n} years" if n else "fewer", ok["years"]),
            C("A profit in every one of them", f"{x.get('ni_pos', 0)} of {n}", ok["profit"]),
            C(f"Earnings growth over 5 years above 0% and at most {_pc(L['growth_max'])} a year",
              _pc(x.get("growth")), ok["growth"]),
            C("Last 12 months' earnings positive (a P/E exists)", _m(r_.get("net_income")), ok["earnings"]),
            C(f"Debt at most {_pc(L['debt_share'])} of debt + equity (75% equity)",
              f"{math.ceil(round(dc * 1000, 6)) / 10:.1f}%" if np.isfinite(dc)
              else "debt or equity unknown, or equity negative", ok["debt"]),
            C(f"(growth + dividend yield) / P/E at least {L['ratio']:g}",
              f"({_pc(x.get('growth'))} + {_pc(r_.get('div_yield'))}) / P/E "
              f"{l_['pe']:.1f} = {_floor2(ratio):.2f}" if ratio is not None else "—",
              ratio is not None and ratio >= L["ratio"]),
            ranked(f"Then the {L['n']} highest ratios",
                   df["lynch_ratio"][ctx["lgood"] & (df["lynch_ratio"] >= L["ratio"])], sym, L["n"]),
        ]

    traded = lambda s_: C(f"50-day dollar volume at least ${LIQUID_MIN / 1e6:.0f}M", _m(v("dollar_vol50", s_)),
                          v("dollar_vol50", s_) >= LIQUID_MIN)
    specs = {
        "buffett": (df["mos"], buffett),
        "lynch": (df["lynch_ratio"], lynch),
        "trend_template": (df["rs_raw"], template),
        "rs_leaders": (df["rs_raw"], lambda s_: template(s_) + [
            traded(s_), ranked("Top 25 by RS among the passers", ctx["rs_pool"], s_, 25)]),
        "momentum": (mom, lambda s_: [C("12-1 return", _pc(mom.get(s_), True), np.isfinite(mom.get(s_, np.nan))),
                                     traded(s_),
                                     decile("In the top 10% of those", ctx["mom_pool"], s_, 0.10, lambda x: _pc(x, True))]),
        "canslim": (df["rs_raw"], lambda s_: [
            C("C: latest-quarter EPS at least +25% y/y", _pc(v("eps_growth_q", s_), True), v("eps_growth_q", s_) >= 0.25),
            C("A: fiscal-year EPS at least +25%", _pc(v("eps_growth_fy", s_), True), v("eps_growth_fy", s_) >= 0.25),
            C("A: ROE at least 17%", _pc(v("roe", s_)), v("roe", s_) >= 0.17),
            C("N: within 15% of the 52-week high", _pc(v("off_high", s_), True), v("off_high", s_) >= -0.15),
            C("L: RS rating at least 80", f"{v('rs', s_):.0f}", v("rs", s_) >= 80)]),
        "breakout": (combo, lambda s_: [
            C("Top 5% by combined 1/3/6-month rank",
              f"1M {_pc(v('r1m', s_), True)}, 3M {_pc(v('r3m', s_), True)}, 6M {_pc(v('r6m', s_), True)}; "
              f"score {combo.get(s_, np.nan):.2f} of 3, the cut is {combo.quantile(0.95):.2f}",
              combo.get(s_, np.nan) >= combo.quantile(0.95)),
            C("ADR% (20-day) at least 4%", _pc(v("adr20", s_)), v("adr20", s_) >= 0.04),
            C("Within 15% of the 52-week high", _pc(v("off_high", s_), True), v("off_high", s_) >= -0.15),
            C("Close above the 10- and 20-day SMA", f"{_usd(v('price', s_))} vs {_usd(v('sma10', s_))} / "
              f"{_usd(v('sma20', s_))}", v("price", s_) > v("sma10", s_) and v("price", s_) > v("sma20", s_)),
            C("50-day dollar volume at least $20M", _m(v("dollar_vol50", s_)), v("dollar_vol50", s_) >= 20e6)]),
        "magic_formula": (magic, lambda s_: [
            C("Not Finance or Utilities", v("sector", s_) if isinstance(v("sector", s_), str) else "sector unknown",
              ctx["sector_ok"].get(s_, False)),
            C("Earnings yield (EBIT / EV)", _pc(v("earnings_yield", s_)), np.isfinite(v("earnings_yield", s_))),
            C("Return on capital: EBIT / (net working capital + net fixed assets)", _pc(v("roc", s_)),
              np.isfinite(v("roc", s_))),
            ranked("Combined rank in the best 30", magic, s_, 30)]),
        "piotroski": ((-df["pb"].where(df["pb"] > 0)).fillna(-np.inf).where(df["piotroski"].notna()), lambda s_: [
            C("F-score at least 8 (then cheapest P/B first; no or negative book value last)",
              "—" if not np.isfinite(v("piotroski", s_)) else f"{v('piotroski', s_):.0f} of 9"
              + (f", P/B {v('pb', s_):.2f}" if np.isfinite(v("pb", s_)) else ", no P/B"),
              v("piotroski", s_) >= 8)]),
        "quality_momentum": (mom, lambda s_: [
            C("Gross profit / assets in the top 30%", f"{_pc(v('gpa', s_))}, the cut is {_pc(gpa_cut)}",
              s_ in ctx["gpa_pool"]),
            ranked("Then the top 25 by 12-1 return in that pool", pool_q, s_, 25)]),
        "trending_value": (df["r6m"], lambda s_: [
            C("Value composite in the cheapest 10% (4+ of 6 ratios)",
              f"score {v('value_score', s_) * 100:.0f} (the average of its {v('value_n', s_):.0f} ratio "
              f"percentiles), the cut is {val_cut * 100:.0f}" if np.isfinite(v("value_score", s_))
              else "fewer than 4 ratios",
              s_ in ctx["cheap"]),
            ranked("Then the top 25 by 6-month return", pool_v, s_, 25)]),
        "luk_pullback": (ctx["combo_pb"], luk),
        "low_vol": (-df["vol252"], lambda s_: [
            C(f"Volatility of the last 60 sessions at least {_pc(PINNED_VOL)} (lower: a price held by an offer)",
              _pc(v("vol60", s_)), not v("vol60", s_) < PINNED_VOL),
            decile("1-year volatility in the lowest 10%", ctx["calm_pool"], s_, 0.10, lambda x: _pc(-x))]),
    }
    out = {}
    for sid, (key, checks) in specs.items():
        members = lists.get(sid) or []
        try:
            ex = {}
            if members:
                ex["pick"] = {"symbol": members[0], "checks": checks(members[0])}
            order = key.dropna().sort_values(ascending=False, kind="stable").index
            miss = next((m for m in order if m not in set(members)), None)
            if miss is not None:
                ex["miss"] = {"symbol": miss, "checks": checks(miss)}
            out[sid] = ex
        except Exception as e:  # an example is a teaching aid: never fail the scan for it
            print(f"worked example {sid}: {type(e).__name__}: {e}", file=sys.stderr)
    return out


def _clean(v):
    if v is None:
        return None
    if isinstance(v, (bool, np.bool_)):
        return bool(v)
    if isinstance(v, (int, float, np.integer, np.floating)):
        f = float(v)
        return f if math.isfinite(f) else None
    return v


OUT_FIELDS = ["name", "sector", "industry", "price", "chg_1d", "mcap", "rs", "r1m", "r3m", "r6m",
              "r12m", "mom12_1", "off_high", "above_low", "vol252", "adr20", "dollar_vol50",
              "tt_count", "earnings_yield", "roc", "roic", "roe", "gpa", "gross_margin", "piotroski",
              "eps_growth_q", "eps_growth_fy", "rev_growth", "pe", "pb", "ps", "ev_ebitda",
              "div_yield", "shareholder_yield", "value_score", "next_earnings",
              "mos", "fair_value", "owner_yield", "ni_growth", "debt_years",
              "lynch_ratio", "lynch_value", "lynch_line", "lynch_growth", "lynch_pe", "debt_cap",
              "entry", "stop", "risk_pct", "target3", "target5", "group_rs", "group_leaders"]
CHART_BARS = 126  # closes per listed name: the table's 6-month trend line (kSparkBars)


def scan(min_mcap=2e9, force=False):
    log_progress(0, 1, "Fetching universe")
    fund, fund_day = load_universe(min_mcap)
    # ONE clock for the whole scan, taken BEFORE the price load: a scan that
    # straddles 16:15 must not judge freshness by one clock and live bars by
    # another (a morning partial bar then went out as the close)
    now = datetime.now(timezone.utc)
    frames, fetched_ts, stale_syms = load_prices(sorted(fund), force=force, now=now)
    stale = len(stale_syms)
    if fund_day:
        fund = age_universe(fund, frames, fund_day)
    quotes = {} if fund_day else dict(fund)
    if in_session(now) and not fund_day:
        try:
            quotes.update(fetch_quotes(["AMEX:SPY"]))
        except Exception as e:  # the market line falls back to SPY's last close
            print(f"SPY quote failed: {e}", file=sys.stderr)
    spun = spun_off(frames, now, fund)
    frames, live = apply_live_bars(frames, quotes, now)
    log_progress(1, 1, "Computing screens")
    extras = {}
    df, lists, market, asof = compute(fund, frames, extras, now, stale=stale_syms, spun=spun)
    setups = extras.get("setups") or {}
    in_any = sorted({s for v in lists.values() for s in v} | {d["symbol"] for v in setups.values() for d in v})
    rows = {s: {k: _clean(df.at[s, k]) for k in OUT_FIELDS if k in df.columns} for s in in_any}
    closes = extras.get("closes")
    if closes is not None:
        tail = closes.iloc[-CHART_BARS:]
        for s in in_any:
            if s in tail.columns:
                # 4 significant digits: the chart needs shape, not cents
                rows[s]["closes"] = [None if not np.isfinite(v) else float(f"{v:.4g}")
                                     for v in tail[s].to_numpy()]
    doc = meta(lists, extras.get("examples"))
    doc.update({
        "asof": asof,
        "fund_day": fund_day,  # the scanner did not answer: fundamentals of that day, prices of today
        # today's bar is still moving: the label must not say "close"
        "intraday": bool(in_session(now)) and asof == now.astimezone(_et()).strftime("%Y-%m-%d"),
        # the OLDEST fetch behind the lists, with its date: a failed chunk
        # leaves days-old frames in play, and an undated time implies today
        "prices_fetched": datetime.fromtimestamp(fetched_ts, timezone.utc).astimezone(_et())
        .strftime("%Y-%m-%d %H:%M ET") if fetched_ts else None,
        "stale_prices": int(stale),
        # missing sessions in their Yahoo history: left out of every price screen
        "price_gaps": extras.get("price_gaps") or [],
        # a recent spin-off: accounts of the company before it, left out of every screen that reads them
        "spun_off": extras.get("spun_off") or [],
        # today's bar during the session: TradingView's quote, as delayed as it says
        "live_bar": live,
        "universe": {"n": len(fund), "priced": int(df["price"].notna().sum()),
                     "min_mcap": float(min_mcap)},
        "market": market,
        "plan_asof": extras.get("plan_asof"),  # the completed session the pullback plans use
        "setups": setups,  # one rule away (tt_setting_up); its record is in meta
        "rows": rows,
    })
    return doc


def meta(lists=None, examples=None):
    """Everything about the strategies that needs no market data — rules
    and evidence. `screener_data.py meta` prints it in well
    under a second, so the tab shows its strategies and their records at once
    while the first scan (a minute on a cold cache) downloads."""
    ev_doc = load_evidence()
    strategies = []
    for st in STRATEGIES:
        out = {k: st[k] for k in ("id", "name", "family", "source", "summary", "idea", "use",
                                  "rules", "rank_by", "rank_key", "columns", "tested", "reading",
                                  "practice", "setup_desc")}
        out["rank_asc"] = bool(st.get("rank_asc"))
        out["evidence"] = evidence(st, ev_doc)
        out["symbols"] = (lists or {}).get(st["id"], [])
        if examples and st["id"] in examples:
            out["example"] = examples[st["id"]]
        if st.get("setups"):
            out["setups_from"] = st["setups"]  # whose setting-up list this strategy shows
        strategies.append(out)
    return {
        "evidence_basis": ev_doc.get("basis", ""),
        "setups_record": ev_doc.get("setups") or {},
        "subperiods": ev_doc.get("subperiods", []),
        "strategies": strategies,
    }


def main(argv):
    if len(argv) >= 2 and argv[1] == "meta":
        print(json.dumps(meta(), allow_nan=False, default=_clean))
        return 0
    if len(argv) < 2 or argv[1] != "scan":
        print(json.dumps({"error": "usage: screener_data.py meta | scan '{json}'"}))
        return 2
    try:
        args = json.loads(argv[2]) if len(argv) > 2 else {}
    except ValueError:
        args = {}
    try:
        out = json.dumps(scan(float(args.get("min_mcap") or 2e9), bool(args.get("force"))),
                         allow_nan=False, default=_clean)
    except Exception as e:  # one JSON error, never a traceback on stdout
        out = json.dumps({"error": f"{type(e).__name__}: {e}"})
    print(out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
