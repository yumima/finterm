#!/usr/bin/env python3
"""Market-wide Form 4 store — the cluster group-by and its two exclusions.

Runs the SHIPPED functions from sec_form4_market against a throwaway store.
No network: rows are inserted the way scan() inserts them. What is pinned:

  • A store written before the ten_pct / plan columns existed migrates in
    place, with NULL (unknown) in the old rows — never dropped, never 0.
  • recent() groups by issuer, counts DISTINCT buyers, and ranks by value.
  • Buys by 10% owners and 10b5-1 plan trades are excluded by default and
    come back when the switch is off; rows with an UNKNOWN plan flag are
    kept either way.
  • Sells never reach the buy ranking; grants never do.
  • Joint filers on one filing (same insider name, no CIK) count once.
  • A day cut off part-way (filings in `seen`, no `scanned_days` row) is
    resumed by the next scan — only its unread filings are fetched — and
    then counts as covered; a completed day is not walked again.
"""

import os
import sqlite3
import sys
import tempfile
from datetime import date, timedelta

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))

FAILURES = []


def check(name, cond, detail=""):
    if cond:
        print(f"PASS : {name}")
    else:
        print(f"FAIL : {name} {detail}")
        FAILURES.append(name)


def main():
    """The checks, with the process state they script (the data dir and
    sec_http.get) restored however they end."""
    import sec_http
    saved = (sec_http.get, os.environ.get("FINTERM_DATA_DIR"))
    try:
        checks()
    finally:
        sec_http.get = saved[0]
        if saved[1] is None:
            os.environ.pop("FINTERM_DATA_DIR", None)
        else:
            os.environ["FINTERM_DATA_DIR"] = saved[1]
    print()
    if FAILURES:
        print(f"{len(FAILURES)} FAILED: " + ", ".join(FAILURES))
        sys.exit(1)
    print("all passed")


def checks():
    tmp = tempfile.mkdtemp(prefix="form4m")
    os.environ["FINTERM_DATA_DIR"] = tmp

    # ── an old-schema store, as shipped before the flags existed ───────────
    # Where the store lives (market_data/ since the 2026-10-14 layout move) —
    # planted at the old root, the migration under test never saw it.
    import finterm_paths
    old = sqlite3.connect(finterm_paths.market_data_path("form4.sqlite"))
    old.execute("""CREATE TABLE tx (
        accession TEXT, filed TEXT, tx_date TEXT, symbol TEXT, issuer TEXT,
        insider TEXT, insider_cik TEXT, roles TEXT, code TEXT, direction TEXT,
        shares REAL, price REAL, value REAL, open_market INTEGER,
        derivative INTEGER, source_url TEXT, held_after REAL)""")
    today = date.today()
    d = lambda n: (today - timedelta(days=n)).isoformat()
    old.execute("INSERT INTO tx VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                ("acc-old", d(3), d(5), "OLD", "Old Filer Inc", "Legacy Buyer", "0001", "Director",
                 "P", "acquired", 1000.0, 10.0, 10000.0, 1, 0, "u", 5000.0))
    old.commit()
    old.close()

    import sec_form4_market as m
    con = m.connect()
    cols = {r[1] for r in con.execute("PRAGMA table_info(tx)")}
    check("migration: ten_pct and plan columns added", {"ten_pct", "plan"} <= cols, str(cols))
    row = con.execute("SELECT ten_pct, plan FROM tx WHERE accession='acc-old'").fetchone()
    check("migration: the old row survives with unknown flags", row == (None, None), str(row))

    def ins(acc, sym, issuer, insider, cik, roles, code, direction, shares, price, filed_ago,
            ten_pct=0, plan=0, held=None, open_market=1, derivative=0):
        con.execute(
            "INSERT INTO tx (accession, filed, tx_date, symbol, issuer, insider, insider_cik, roles, "
            "code, direction, shares, price, value, open_market, derivative, source_url, held_after, "
            "ten_pct, plan) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (acc, d(filed_ago), d(filed_ago + 2), sym, issuer, insider, cik, roles, code, direction,
             shares, price, shares * price, open_market, derivative, "u", held, ten_pct, plan))

    # A real cluster: three distinct insiders at ABC.
    ins("a1", "ABC", "ABC Corp", "Alice", "0011", "Chief Executive Officer", "P", "acquired", 1000, 20.0, 4, held=3000)
    ins("a2", "ABC", "ABC Corp", "Bob", "0012", "Director", "P", "acquired", 500, 21.0, 3)
    ins("a3", "ABC", "ABC Corp", "Alice", "0011", "Chief Executive Officer", "P", "acquired", 200, 22.0, 2)
    ins("a4", "ABC", "ABC Corp", "Carol", "0013", "Chief Financial Officer", "P", "acquired", 300, 20.5, 1)
    # A 10% owner and a plan trade at DEF — one real buyer besides them.
    ins("d1", "DEF", "DEF Inc", "HoldCo LP", "0021", "10% owner", "P", "acquired", 50000, 5.0, 2, ten_pct=1)
    ins("d2", "DEF", "DEF Inc", "Dan", "0022", "Director", "P", "acquired", 1000, 5.0, 2, plan=1)
    ins("d3", "DEF", "DEF Inc", "Eve", "0023", "Director", "P", "acquired", 2000, 5.0, 1)
    # Sells and a grant at GHI: never a buy.
    ins("g1", "GHI", "GHI Co", "Gil", "0031", "Director", "S", "disposed", 1000, 50.0, 1)
    ins("g2", "GHI", "GHI Co", "Hal", "0032", "Director", "A", "acquired", 1000, 0.0, 1, open_market=0)
    # Joint filers with no CIK at JKL — one decision, filed under one name.
    ins("j1", "JKL", "JKL Ltd", "Fund and GP", "", "10% owner", "P", "acquired", 100, 10.0, 1)
    ins("j2", "JKL", "JKL Ltd", "Fund and GP", "", "10% owner", "P", "acquired", 100, 10.0, 1)
    # A holding halved in five lots, and a trust emptied beside a large
    # holding in the seller's own name: the stake is the person's, not a lot's.
    for n in range(5):
        ins(f"h{n}", "HLF", "Half Co", "Hana", "0051", "Director", "S", "disposed", 10000, 10.0, 2,
            held=100000 - 10000 * (n + 1))
    ins("h9", "HLF", "Half Co", "Hugo", "0052", "Director\x1fEVP, General Counsel", "S", "disposed", 1000, 10.0, 2, held=0)
    con.execute("UPDATE tx SET indirect=1 WHERE accession='h9'")
    ins("h8", "HLF", "Half Co", "Hugo", "0052", "Director\x1fEVP, General Counsel", "S", "disposed", 1000, 10.0, 2,
        held=999000)
    con.execute("UPDATE tx SET indirect=0 WHERE accession='h8'")
    # Doubled in four lots.
    for n in range(4):
        ins(f"k{n}", "DBL", "Double Co", "Kim", "0061", "Director", "P", "acquired", 25000, 10.0, 2,
            held=100000 + 25000 * (n + 1))
    ins("k9", "DBL", "Double Co", "Kai", "0062", "Director", "P", "acquired", 10, 10.0, 2)
    con.execute("UPDATE tx SET indirect=0 WHERE accession LIKE 'h_' AND accession NOT IN ('h9') "
                "OR accession LIKE 'k_'")
    # Two holdings of one buyer, read before the filing's answer on whose they
    # are was kept: not added up over the smaller.
    ins("m1", "MIX", "Mix Co", "Mia", "0071", "Director", "P", "acquired", 10000, 10.0, 2, held=1010000)
    ins("m2", "MIX", "Mix Co", "Mia", "0071", "Director", "P", "acquired", 500, 10.0, 2, held=1000)
    ins("m3", "MIX", "Mix Co", "Moe", "0072", "Director", "P", "acquired", 10, 10.0, 2)
    # Older than the window.
    ins("z1", "ZZZ", "Zed", "Zoe", "0041", "Director", "P", "acquired", 9000, 9.0, 45)
    # Coverage counts BUSINESS days, so the two scanned days must be business
    # days: "yesterday and the day before" made this test fail every Sunday
    # and Monday, when one or both of those are a weekend.
    past = [x for x in m.business_days(30) if x < today]  # coverage never counts today
    for day in sorted(past, reverse=True)[:2]:
        con.execute("INSERT OR REPLACE INTO scanned_days VALUES (?)", (day.isoformat(),))
    con.commit()
    con.close()

    r = m.recent(days=30, min_insiders=2, min_value=0)
    by = {x["symbol"]: x for x in r["rows"]}
    check("recent: ABC is a cluster of three distinct buyers", by.get("ABC", {}).get("insiders") == 3, str(by.get("ABC")))
    check("recent: ABC counts four trades", by["ABC"]["trades"] == 4, str(by["ABC"]))
    check("recent: value summed as shares x price",
          abs(by["ABC"]["value"] - (1000 * 20 + 500 * 21 + 200 * 22 + 300 * 20.5)) < 1e-6, str(by["ABC"]["value"]))
    check("recent: average price is value-weighted", abs(by["ABC"]["avg_price"] - by["ABC"]["value"] / 2000) < 1e-9)
    check("recent: stake increase from held_after — 1000 bought over 2000 held before",
          abs(by["ABC"]["stake_increase"] - 0.5) < 1e-9, str(by["ABC"].get("stake_increase")))
    check("recent: a holding doubled in four lots is doubled",
          abs(by["DBL"]["stake_increase"] - 1.0) < 1e-9, str(by["DBL"].get("stake_increase")))
    check("recent: two holdings are not summed over the smaller",
          abs(by["MIX"]["stake_increase"] - 1.0) < 1e-9, str(by["MIX"].get("stake_increase")))
    sold = {x["symbol"]: x for x in m.recent(days=30, min_insiders=2, min_value=0, direction="sell")["rows"]}
    check("recent: a holding halved in five lots is halved, and an emptied trust is not the stake",
          abs(sold["HLF"]["stake_cut"] - 0.5) < 1e-9, str(sold.get("HLF", {}).get("stake_cut")))
    check("recent: a title with a comma is one role",
          "EVP, General Counsel" in sold["HLF"]["roles"], str(sold["HLF"]["roles"]))
    check("recent: roles de-duplicated", by["ABC"]["roles"].count("Director") == 1, str(by["ABC"]["roles"]))
    check("recent: DEF has one scorable buyer, so it is not a cluster", "DEF" not in by, str(list(by)))
    check("recent: sells and grants never rank", "GHI" not in by, str(list(by)))
    check("recent: joint filers under one name count once", "JKL" not in by, str(list(by)))
    check("recent: the old row is outside the window", "ZZZ" not in by, str(list(by)))
    check("recent: coverage reported", r["days_scanned"] == 2 and r["days_wanted"] > 2, str((r["days_scanned"], r["days_wanted"])))

    r1 = m.recent(days=30, min_insiders=1, min_value=0)
    by1 = {x["symbol"]: x for x in r1["rows"]}
    check("recent: with the floor at one, DEF shows its one real buyer", by1.get("DEF", {}).get("insiders") == 1, str(by1.get("DEF")))
    check("recent: the OLD row with unknown flags is kept, and says so",
          by1.get("OLD", {}).get("plan_unknown") == 1, str(by1.get("OLD")))

    r2 = m.recent(days=30, min_insiders=2, min_value=0, exclude_ten_pct=False, exclude_plan=False)
    by2 = {x["symbol"]: x for x in r2["rows"]}
    check("recent: switches off, DEF becomes a cluster of three and is flagged",
          by2.get("DEF", {}).get("insiders") == 3 and by2["DEF"]["any_plan"] and by2["DEF"]["any_ten_pct"],
          str(by2.get("DEF")))
    check("recent: ranked by value, DEF's $265K above ABC's $47K", [x["symbol"] for x in r2["rows"] if x["symbol"] not in ("DBL", "MIX")][:2] == ["DEF", "ABC"],
          str([x["symbol"] for x in r2["rows"]]))

    rs = m.recent(days=30, min_insiders=1, min_value=0, direction="sell")
    check("recent: the sell view lists GHI's sale and nothing else",
          [x["symbol"] for x in rs["rows"] if x["symbol"] != "HLF"] == ["GHI"], str([x["symbol"] for x in rs["rows"]]))

    # ── an interrupted day is resumed, not written off ─────────────────────
    con = m.connect()
    marked = {r[0] for r in con.execute("SELECT filed FROM scanned_days")}
    days = [x.isoformat() for x in m.business_days(8) if x < today and x.isoformat() not in marked][:2]
    partial, complete = days
    con.execute("INSERT OR REPLACE INTO seen VALUES (?,?)", (f"{partial}-read", partial))
    con.execute("INSERT OR REPLACE INTO scanned_days VALUES (?)", (complete,))
    con.commit()
    con.close()
    walked, fetched = [], []
    m.day_index = lambda dd: (walked.append(dd.isoformat()) or
                              {f"{dd}-read": f"a/{dd}-read.txt", f"{dd}-new": f"a/{dd}-new.txt"})
    class Ok:
        ok, text = True, "no ownership xml here"
    m.sec_http.get = lambda url, **_: (fetched.append(url) or (Ok(), 200))
    res = m.scan(days=8)
    check("scan: the interrupted day is walked again", partial in walked, str(walked))
    check("scan: a completed day is not", complete not in walked, str(walked))
    check("scan: only the unread filing of the interrupted day is fetched",
          any(u.endswith(f"{partial}-new.txt") for u in fetched)
          and not any(u.endswith(f"{partial}-read.txt") for u in fetched),
          str(fetched))
    con = m.connect()
    check("scan: the resumed day is now recorded as covered",
          con.execute("SELECT 1 FROM scanned_days WHERE filed=?", (partial,)).fetchone() is not None, str(res))
    con.close()

    # ── a failed filing is not read; a vanished one is; a refusal stops ────
    con = m.connect()
    marked = {r[0] for r in con.execute("SELECT filed FROM scanned_days")}
    con.close()
    left = [x.isoformat() for x in m.business_days(12) if x < today and x.isoformat() not in marked]
    flaky, gone_day, refused, after = left[0], left[1], left[2], left[3]
    m.day_index = lambda dd: ({f"{dd}-ok": f"a/{dd}-ok.txt", f"{dd}-bad": f"a/{dd}-bad.txt"}
                              if dd.isoformat() == flaky else
                              {f"{dd}-ok": f"a/{dd}-ok.txt", f"{dd}-404": f"a/{dd}-404.txt"}
                              if dd.isoformat() == gone_day else
                              None if dd.isoformat() == refused else {})
    m.sec_http.get = lambda url, **_: ((None, 503) if url.endswith("-bad.txt") else
                                 (None, 404) if url.endswith("-404.txt") else (Ok(), 200))
    res = m.scan(days=12)
    con = m.connect()
    rec = {r[0] for r in con.execute("SELECT filed FROM scanned_days")}
    seen = {r[0] for r in con.execute("SELECT accession FROM seen")}
    con.close()
    check("scan: a day with an unreadable filing stays unrecorded", flaky not in rec, str(res))
    check("scan: the unreadable filing is not marked seen", f"{flaky}-bad" not in seen and f"{flaky}-ok" in seen)
    check("scan: a filing gone for good (404) does not hold its day open",
          gone_day in rec and f"{gone_day}-404" in seen, str(res))
    check("scan: a refused index leaves its day unrecorded", refused not in rec, str(res))
    check("scan: a refusal ends the pass — older days are not hammered", after not in rec, str(res))
    check("scan: failures are reported as a soft error with the days",
          refused in res.get("failed_days", []) and flaky in res.get("failed_days", []) and "error" in res, str(res))
    check("scan: every unrecorded past day counts as still to do",
          res.get("days_remaining", 0) >= 3, str(res))
    read, expected, missing = m.coverage(20)
    check("coverage: the failed days are reported missing", flaky in missing and refused in missing, str(missing))
    check("coverage: today is never expected", today.isoformat() not in missing)

    # ── one scan at a time, in filing order, and no trade counted twice ────
    import threading
    import time
    order = []

    def slow(url, **_):
        time.sleep(0.02 if url.endswith("0.txt") else 0.0)  # answers out of order
        order.append(url)
        return Ok(), 200
    m.sec_http.get = slow
    paths = [(f"acc-{i}", f"a/{i}.txt") for i in range(30)]
    got = list(m._read_all(paths))
    check("read_all: every filing, in the order asked", [g[0] for g in got] == [p[0] for p in paths])
    walk = m._read_all(paths)
    next(walk)
    walk.close()  # a walk that stops leaves the rest unread
    n = len(order)
    time.sleep(0.1)
    check("read_all: a walk that stops reads no further", len(order) == n and n < 30 + 12, str(n))
    m.day_index = lambda dd: {}
    with m._ScanLock() as mine:
        check("scan lock: the first has it", mine)
        res = m.scan(days=2)
        check("scan lock: a second gives way, softly", "locked by another scan" in res.get("error", ""), str(res))
        told = []
        t = threading.Thread(target=lambda: told.append(m.scan(days=2, wait_s=20, waiting=lambda: told.append("waits"))))
        t.start()
        time.sleep(0.3)
        check("scan lock: one that waits says so", told == ["waits"], str(told))
    t.join(10)
    check("scan lock: ...and then scans", len(told) == 2 and "error" not in told[1], str(told))
    fresh_day = next(x for x in m.business_days(30) if x.isoformat() not in rec and x < today and x.isoformat() not in
                     (flaky, refused))
    m.day_index = lambda dd: {f"{dd}-{i}": f"a/{dd}-{i}.txt" for i in range(40)} if dd == fresh_day else {}
    # The clock is the test's own: the deadline passes at the tenth filing, not
    # after so many seconds (a busy machine spent those before the first one).
    late = []

    class Clock:
        def __getattr__(self, name):
            return getattr(time, name)

        def monotonic(self):
            return time.monotonic() + (1000 if late else 0)

    m.sec_http.get = lambda url, **_: (Ok(), 200)
    m.time = Clock()
    try:
        res = m.scan(days=30, deadline_s=500, progress=lambda d, n, *_: n == 10 and late.append(n))
    finally:
        m.time = time
    con = m.connect()
    part = con.execute("SELECT COUNT(*) FROM seen WHERE filed=?", (fresh_day.isoformat(),)).fetchone()[0]
    done = con.execute("SELECT 1 FROM scanned_days WHERE filed=?", (fresh_day.isoformat(),)).fetchone()
    check("scan: a deadline keeps what was read and leaves the day open", 0 < part < 40 and not done, f"{part} {res}")
    # a filing another process stored while this one was reading it
    real_xml, real_parse = m._extract_xml, m.parse_form4
    m._extract_xml = lambda text: "<x/>"
    m.parse_form4 = lambda xml, url: [{"date": fresh_day.isoformat(), "symbol": "DUP", "shares": 1, "price": 1, "value": 1}]
    left = [f"{fresh_day}-{i}" for i in range(40)]

    def stolen(url, **_):
        other = m.connect()
        for a in left:
            other.execute("INSERT OR IGNORE INTO seen VALUES (?,?)", (a, fresh_day.isoformat()))
        other.commit()
        other.close()
        return Ok(), 200
    m.sec_http.get = stolen
    m.scan(days=30)
    check("scan: a filing stored by another meanwhile is not counted again",
          con.execute("SELECT COUNT(*) FROM tx WHERE symbol='DUP'").fetchone()[0] == 0)
    con.close()
    m._extract_xml, m.parse_form4 = real_xml, real_parse

    # day_index itself: 404 = no filings that day; anything else = unknown.
    real = __import__("importlib").reload(m)
    real.sec_http.get = lambda url, **_: (None, 404)
    check("day_index: 404 is an empty day", real.day_index(today) == {})
    real.sec_http.get = lambda url, **_: (None, 403)
    check("day_index: a refusal is None, not empty", real.day_index(today) is None)
    real.sec_http.get = lambda url, **_: (None, None)
    check("day_index: no answer is None, not empty", real.day_index(today) is None)


if __name__ == "__main__":
    main()
