#!/usr/bin/env python3
"""A quote download that could not reach Yahoo is a refusal, never "no data".

yfinance looks each ticker's timezone up before its prices. When that lookup
cannot reach Yahoo (no network, a dead proxy, DNS), it files the ticker under
"possibly delisted; no timezone found" — the very words it uses for a ticker
Yahoo doesn't know. _download_refusals ignored those words (so a chunk of
delisted tickers wouldn't pause every refresh), and an unreachable Yahoo
therefore reached the screen as "answered, but had nothing", 90 tickers at a
time. Pinned here: those errors are refusals — with the network's own reason —
when the same download had a network failure or Yahoo can't be reached; and
are still answers when Yahoo is reachable.

Self-contained: no network (the reachability probe is replaced).
"""

import os
import sys
import types

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))
try:
    import pandas  # noqa: F401
except ImportError:
    print("SKIP : pandas not available")
    sys.exit(77)
for _name in ("yfinance", "numpy", "requests", "curl_cffi"):
    if _name not in sys.modules:
        try:
            __import__(_name)
        except ImportError:
            sys.modules[_name] = types.ModuleType(_name)

import yfinance_data as yd  # noqa: E402

FAILURES = []


def check(name, cond, detail=""):
    print(("PASS : " if cond else "FAIL : ") + name + ("" if cond else f" {detail}"))
    if not cond:
        FAILURES.append(name)


TZ = "YFTzMissingError('possibly delisted; no timezone found')"
CONN = ("ConnectionError('Failed to perform, curl: (7) Failed to connect to 127.0.0.1 port 9 after 1 ms: "
        "Could not connect to server.')")
probes = []


def reachable():
    probes.append(1)
    return None


def unreachable():
    probes.append(1)
    return "ConnectionError: Failed to perform, curl: (6) Could not resolve host: query1.finance.yahoo.com"


# 1. One ticker's error names the network: the timezone misses are refusals
#    with that reason, and nothing needs probing.
yd._yahoo_unreachable = reachable
probes.clear()
got = yd._download_refusals(["AAPL", "msft", "GE"], {"AAPL": TZ, "MSFT": TZ, "GE": CONN})
check("network failure in the download: every ticker refused", set(got) == {"AAPL", "msft", "GE"}, got)
check("…with the network's reason", got.get("AAPL") == CONN and got.get("msft") == CONN, got)
check("…without a probe", not probes)

# 2. Only timezone misses, and Yahoo can't be reached: refusals, the probe's reason.
yd._yahoo_unreachable = unreachable
probes.clear()
got = yd._download_refusals(["AAPL", "MSFT"], {"AAPL": TZ, "MSFT": TZ})
check("unreachable Yahoo: timezone misses are refusals", set(got) == {"AAPL", "MSFT"}, got)
check("…reason is the probe's", "Could not resolve host" in got.get("AAPL", ""), got)

# 3. Only timezone misses, and Yahoo answers: genuinely unknown tickers — not
#    refusals (a delisted chunk must not pause every refresh).
yd._yahoo_unreachable = reachable
got = yd._download_refusals(["XYZQ", "OLDCO"], {"XYZQ": TZ, "OLDCO": TZ})
check("reachable Yahoo: unknown tickers are not refusals", got == {}, got)

# 4. Another ticker was rate-limited: Yahoo answers, so a timezone miss is an
#    unknown ticker, not a second rate limit (and no probe is needed).
RATE = "YFRateLimitError('Too Many Requests. Rate limited. Try after a while.')"
yd._yahoo_unreachable = unreachable
probes.clear()
got = yd._download_refusals(["AAPL", "OLDCO"], {"AAPL": RATE, "OLDCO": TZ})
check("rate limit elsewhere: the limited ticker is refused", got.get("AAPL") == RATE, got)
check("…the timezone miss is not", "OLDCO" not in got, got)
check("…without a probe", not probes)

# 5. urllib3 gave up on repeated 429s: "connection" in the text, still Yahoo
#    answering — a timezone miss beside it is an unknown ticker.
U429 = ("HTTPSConnectionPool(host='query2.finance.yahoo.com', port=443): Max retries exceeded with url: /v8 "
        "(Caused by ResponseError('too many 429 error responses'))")
probes.clear()
got = yd._download_refusals(["AAPL", "OLDCO"], {"AAPL": U429, "OLDCO": TZ})
check("urllib3 429 give-up elsewhere: the timezone miss is not refused", "OLDCO" not in got, got)

# 6. Not this download's tickers: ignored as before.
got = yd._download_refusals(["AAPL"], {"TSLA": CONN})
check("another download's ticker is not ours", got == {}, got)

# 7. After the close Yahoo leaves today's daily Close blank; the quote is then
#    priced from the session's 1-minute bars. When THAT fetch could not reach
#    Yahoo, the symbol was dropped, and the screen said "Yahoo answered, but
#    had nothing" for a connection timeout (KO, TMO, 2026-12-01). It is a
#    refusal row with the reason.
yf = getattr(yd, "yf", None)
if yf is None or not hasattr(yf, "shared"):
    print("SKIP : case 7 needs yfinance")
else:
    import numpy as np
    import pandas as pd

    TIMEOUT = "Timeout('Failed to perform, curl: (28) Connection timed out after 10002 milliseconds.')"
    idx = pd.to_datetime(["2026-11-28", "2026-12-01"])
    daily = pd.DataFrame({("KO", "Open"): [70.0, 70.5], ("KO", "High"): [71.0, 71.2], ("KO", "Low"): [69.5, 70.1],
                          ("KO", "Close"): [70.8, np.nan], ("KO", "Adj Close"): [70.8, np.nan],
                          ("KO", "Volume"): [1e6, 1e6]}, index=idx)
    daily.columns = pd.MultiIndex.from_tuples(daily.columns)
    calls = []

    def fake_download(symbols, **kw):
        calls.append(kw.get("interval", "1d"))
        if kw.get("interval") == "1m":
            yf.shared._ERRORS = {"KO": TIMEOUT}
            return pd.DataFrame()
        yf.shared._ERRORS = {}
        return daily.copy()

    real_download = yd.yf.download
    yd.yf.download = fake_download
    yd._yahoo_unreachable = reachable
    try:
        rows = yd._yahoo_batch_quotes(["KO"])
    finally:
        yd.yf.download = real_download
    ko = [r for r in rows if isinstance(r, dict) and r.get("symbol") == "KO"] if isinstance(rows, list) else []
    check("close-less bar: the intraday fetch ran", calls == ["1d", "1m"], calls)
    check("…its timeout is a refusal row, not a dropped symbol", len(ko) == 1 and ko[0].get("transient") is True,
          rows)
    check("…with the reason", bool(ko) and "timed out" in ko[0].get("error", ""), rows)

    def run_with(intraday):
        def fake(symbols, **kw):
            if kw.get("interval") == "1m":
                return intraday()
            yf.shared._ERRORS = {}
            return daily.copy()
        yd.yf.download = fake
        try:
            out = yd._yahoo_batch_quotes(["KO"])
        finally:
            yd.yf.download = real_download
        return [r for r in out if isinstance(r, dict) and r.get("symbol") == "KO"] if isinstance(out, list) else []

    # 8. Yahoo answered the 1-minute fetch with no bar of this session: an
    #    answer without a quote — a row saying why, not a dropped symbol.
    def answered_empty():
        yf.shared._ERRORS = {}
        return pd.DataFrame()
    ko = run_with(answered_empty)
    check("answered without session bars: a row with the reason", len(ko) == 1 and "no price yet" in
          ko[0].get("error", "") and not ko[0].get("transient"), ko)

    # 9. The fetch raised on our side (not a network failure): not Yahoo's
    #    refusal — the same answer-without-quote row.
    def local_fault():
        raise TypeError("unexpected keyword")
    ko = run_with(local_fault)
    check("a local fault is not a Yahoo refusal", len(ko) == 1 and not ko[0].get("transient"), ko)

    # 10. Judging a timezone miss may probe Yahoo (seconds): never with the
    #     download lock held — every other download would wait on it.
    held = []

    def tz_miss():
        yf.shared._ERRORS = {"KO": TZ}
        return pd.DataFrame()

    def probe_lock():
        held.append(yd._DOWNLOAD_LOCK._is_owned())
        return None

    yd._yahoo_unreachable = probe_lock
    run_with(tz_miss)
    yd._yahoo_unreachable = reachable
    check("the reachability probe runs outside the download lock", held == [False], held)

print(f"{len(FAILURES)} failure(s)")
sys.exit(1 if FAILURES else 0)
