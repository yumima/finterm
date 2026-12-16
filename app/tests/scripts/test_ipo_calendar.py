#!/usr/bin/env python3
"""IPO Watch calendar: one row per deal, and a projected pricing date that
says what it rests on.

The screen used to read Nasdaq's four buckets as four sets of rows. The same
dealID sits in `filed` (month of first filing) and later in `priced` or
`withdrawn`, so a deal that priced in June stayed on the pipeline as "FILED"
from May, and withdrawals were never subtracted. Filed rows carry no date but
the filing date, so the pipeline had no projected IPO date at all.

No network: the parsers and the model are pure; Nasdaq/EDGAR responses are
shaped from live samples taken 2026-11-01.
"""

import os
import sys
from datetime import date, timedelta

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))
import ipo_calendar as ic  # noqa: E402

FAILURES = []
T = date(2026, 11, 1)


def month(filed=(), upcoming=(), priced=(), withdrawn=()):
    return {"filed": list(filed), "upcoming": list(upcoming),
            "priced": list(priced), "withdrawn": list(withdrawn)}


def test_merge_by_deal_id_one_row_per_deal():
    may = month(filed=[{"dealID": "1-1", "companyName": "Wilco 63 Corp", "proposedTickerSymbol": "WILC",
                        "filedDate": "5/29/2026", "dollarValueOfSharesOffered": "$100,000,000"}])
    jun = month(priced=[{"dealID": "1-1", "companyName": "Wilco 63 Corp", "proposedTickerSymbol": "WILC",
                         "proposedExchange": "NASDAQ Global", "proposedSharePrice": "10.00",
                         "sharesOffered": "10,000,000", "pricedDate": "6/18/2026",
                         "dollarValueOfSharesOffered": "$100,000,000"}])
    deals = ic.merge_months([may, jun])
    assert len(deals) == 1, deals
    d = deals["1-1"]
    assert d["status"] == "priced"
    assert d["filed_date"] == date(2026, 5, 29) and d["priced_date"] == date(2026, 6, 18)
    assert d["final_price"] == 10.0 and d["shares"] == 10_000_000
    assert d["proposed_amount"] == 100_000_000  # the filed row's registered amount


def test_proposed_amount_latest_wins_and_absent_is_none():
    # News › WHAT'S ON sizes a still-filed deal by its registered amount; the
    # upcoming row (range set) restates it — the later one wins.
    oct_ = month(filed=[{"dealID": "2-2", "companyName": "Big Co", "filedDate": "10/26/2026",
                         "dollarValueOfSharesOffered": "$100,000,000"}])
    nov = month(upcoming=[{"dealID": "2-2", "companyName": "Big Co", "proposedSharePrice": "70.00-78.00",
                           "sharesOffered": "825,000,000", "expectedPriceDate": "11/19/2026",
                           "dollarValueOfSharesOffered": "$74,002,500,000"}])
    d = ic.merge_months([oct_, nov])["2-2"]
    assert d["proposed_amount"] == 74_002_500_000 and d["status"] == "upcoming"
    bare = ic.merge_months([month(filed=[{"dealID": "3-3", "companyName": "X", "filedDate": "10/1/2026",
                                          "dollarValueOfSharesOffered": "--"}])])["3-3"]
    assert bare["proposed_amount"] is None  # absent, not 0


def test_withdrawn_bucket_ends_the_deal():
    may = month(filed=[{"dealID": "2-1", "companyName": "Coolbit", "filedDate": "5/22/2026"}])
    aug = month(withdrawn=[{"dealID": "2-1", "companyName": "Coolbit", "filedDate": "5/22/2026",
                            "withdrawDate": "8/31/2026"}])
    d = ic.merge_months([may, aug])["2-1"]
    assert d["status"] == "withdrawn" and d["withdrawn_date"] == date(2026, 8, 31)


def test_refiling_after_withdrawal_is_a_separate_live_deal():
    # Kepler: an old deal withdrawn May 19, a new dealID filed May 22.
    may = month(filed=[{"dealID": "3-new", "companyName": "Kepler", "filedDate": "5/22/2026"}],
                withdrawn=[{"dealID": "3-old", "companyName": "Kepler", "filedDate": "9/03/2025",
                            "withdrawDate": "5/19/2026"}])
    deals = ic.merge_months([may])
    assert deals["3-new"]["status"] == "filed" and deals["3-old"]["status"] == "withdrawn"


def test_priced_range_is_not_a_final_price():
    jun = month(priced=[{"dealID": "4", "companyName": "X", "proposedSharePrice": "8.00-10.00",
                         "pricedDate": "6/1/2026"}])
    assert ic.merge_months([jun])["4"]["final_price"] is None


def test_absent_is_none_not_zero():
    assert ic.parse_money("--") is None and ic.parse_money("") is None and ic.parse_money("$0") is None
    assert ic.parse_money("$386,400,000") == 386_400_000
    assert ic.parse_range("$19.00-21.00") == (19.0, 21.0)


def test_months_are_history_plus_next_month_only():
    ms = ic.months_to_read(T)
    assert ms[-1] == "2026-12" and ms[-2] == "2026-11" and ms[0] == "2025-10", ms
    assert len(ms) == ic.MONTHS_BACK + 2


def test_cache_drops_rows_past_keep_days():
    """Rows are only ever replaced; keep_days is what retires a superseded
    key generation (earn: -> earn2:) or an entry nothing asks for."""
    import tempfile, time as _t
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        path = os.path.join(d, "kv.sqlite")
        c = ic.Cache(path)
        c.put("old", 1)
        c.put("new", 2)
        c.con.execute("UPDATE kv SET at = ? WHERE k LIKE ?", (_t.time() - 90 * 86400, "%:old"))
        c.con.commit()
        c.con.close()
        c2 = ic.Cache(path, keep_days=60)
        assert c2.stale("old") is None, "a row older than keep_days survived"
        assert c2.stale("new") == 2, "a fresh row was dropped"
        c2.con.close()
        assert ic.Cache(path).stale("new") == 2  # no keep_days: nothing dropped


def test_spac_classification():
    assert ic.is_spac("Anything", sic="6770")
    assert not ic.is_spac("Acquisition Holdings Inc", sic="7372")   # SIC beats the name
    assert ic.is_spac("BHAV Acquisition Corp II")
    assert ic.is_spac("Cantor Equity Partners VII", ticker="CEPVU", price=10.0)
    assert not ic.is_spac("OPAY Ltd", ticker="OPAY", price=20.0)
    # $10.00 units outrank a non-6770 SIC: new blank-checks file under other codes.
    assert ic.is_spac("Churchill Capital Corp XIV", ticker="CXIVU", price=10.0, sic="6199")
    assert not ic.is_spac("Churchill Capital Corp XIV", ticker="CXIV", price=None, sic="6199")
    assert ic._unit_price({"final_price": None, "price_range": "10.00"}) == 10.0
    assert ic._unit_price({"final_price": None, "price_range": "9.00-11.00"}) is None


def sub(rows, sic="7372"):
    """rows: (form, date) or (form, date, file_no)."""
    return {"sic": sic, "filings": {"recent": {
        "form": [r[0] for r in rows], "filingDate": [r[1] for r in rows],
        "accessionNumber": [f"acc{i}" for i in range(len(rows))],
        "primaryDocument": ["d.htm"] * len(rows),
        "fileNumber": [r[2] if len(r) > 2 else "" for r in rows]}}}


OPAY = sub([("EFFECT", "2026-10-29"), ("3", "2026-10-29"), ("CERT", "2026-10-27"),
            ("8-A12B", "2026-10-26"), ("F-1/A", "2026-10-23"), ("F-1", "2026-10-09"),
            ("DRS/A", "2026-08-14"), ("DRS", "2026-02-12")])


def test_ladder_keeps_only_registration_steps():
    lad = ic.ladder_from_submissions(OPAY, date(2026, 10, 9))
    forms = [r["form"] for r in lad]
    assert "3" not in forms and forms[0] == "EFFECT" and "DRS" in forms, forms


def test_ladder_ignores_an_earlier_abandoned_attempt():
    s = sub([("S-1", "2026-09-01"), ("424B4", "2024-03-01"), ("S-1", "2024-02-01")])
    lad = ic.ladder_from_submissions(s, date(2026, 9, 1))
    assert [r["form"] for r in lad] == ["S-1"], lad
    assert ic.stage_of(lad)[0] == "on_file"


def test_stage_effective_and_imminent_window():
    lad = ic.ladder_from_submissions(OPAY, date(2026, 10, 9))
    st, sd = ic.stage_of(lad)
    assert st == "effective" and sd == date(2026, 10, 29)
    d = {"status": "filed", "stage": st, "stage_date": sd.isoformat(), "filed_date": date(2026, 10, 9)}
    p = ic.project(d, None, date(2026, 10, 30))
    # EFFECT Thu Oct 29 + p90 2d = Sat Oct 31 -> the window ends Monday
    assert p["kind"] == "imminent" and p["hi"] == "2026-11-02", p
    # seen on the Saturday: the likeliest day is Monday, never the weekend
    p = ic.project(d, None, date(2026, 10, 31))
    assert p["kind"] == "imminent" and p["date"] == "2026-11-02" and p["hi"] == "2026-11-02", p
    assert all(date.fromisoformat(p[k]).weekday() < 5 for k in ("lo", "date", "hi")), p
    # past the window: overdue, not a date
    assert ic.project(d, None, date(2026, 11, 3))["kind"] == "overdue"
    assert ic.project(d, None, date(2026, 12, 15))["kind"] == "stalled"


def test_old_effect_before_a_new_amendment_is_not_imminent():
    s = sub([("S-1/A", "2026-10-20"), ("EFFECT", "2026-06-01"), ("S-1", "2026-05-01")])
    assert ic.stage_of(ic.ladder_from_submissions(s, date(2026, 5, 1)))[0] == "on_file"


def test_rw_withdraws_but_a_later_amendment_revives():
    s = sub([("RW", "2026-10-01"), ("S-1/A", "2026-09-01"), ("S-1", "2026-05-01")])
    assert ic.stage_of(ic.ladder_from_submissions(s, date(2026, 5, 1)))[0] == "withdrawn"
    s = sub([("S-1/A", "2026-10-05"), ("RW", "2026-10-01"), ("S-1", "2026-05-01")])
    assert ic.stage_of(ic.ladder_from_submissions(s, date(2026, 5, 1)))[0] == "on_file"


def test_rw_against_an_older_registration_does_not_kill_the_live_deal():
    s = sub([("RW", "2026-05-25", "333-100"), ("S-1", "2026-05-22", "333-200")])
    assert ic.stage_of(ic.ladder_from_submissions(s, date(2026, 5, 22)))[0] == "on_file"
    s = sub([("RW", "2026-05-25", "333-200"), ("S-1", "2026-05-22", "333-200")])
    assert ic.stage_of(ic.ladder_from_submissions(s, date(2026, 5, 22)))[0] == "withdrawn"


def test_future_scheduled_date_beats_a_lapsed_edgar_window():
    d = {"status": "upcoming", "expected_date": T + timedelta(days=3), "stage": "listing",
         "stage_date": (T - timedelta(days=12)).isoformat(), "filed_date": T - timedelta(days=60)}
    assert ic.project(d, None, T)["kind"] == "scheduled"


def test_no_filing_date_still_bounds_the_ladder():
    # Uplisting: only an upcoming row in the window; a 2023 424B4 is history.
    d = {"deal_id": "u", "company": "U", "status": "upcoming", "filed_date": None,
         "expected_date": date(2026, 11, 10)}
    ic.apply_submissions(d, sub([("S-1/A", "2026-10-20"), ("S-1", "2026-06-01"), ("424B4", "2023-03-01")]), date(2026, 11, 1))
    assert d["status"] == "upcoming" and d["stage"] == "on_file", d


def test_edgar_424b4_overrides_a_lagging_calendar():
    d = {"deal_id": "x", "company": "X", "status": "filed", "filed_date": date(2026, 10, 1)}
    ic.apply_submissions(d, sub([("424B4", "2026-10-30"), ("EFFECT", "2026-10-29"), ("S-1", "2026-10-01")]), date(2026, 11, 1))
    assert d["status"] == "priced" and d["priced_from"] == "edgar" and d["priced_date"] == date(2026, 10, 30)
    p = ic.project(d, None, T)
    assert p["kind"] == "priced" and "424B" in p["basis"], p   # not "Nasdaq priced row"


def test_scheduled_uses_nasdaq_date_and_a_past_date_is_overdue():
    d = {"status": "upcoming", "expected_date": date(2026, 11, 5), "filed_date": date(2026, 10, 1)}
    assert ic.project(d, None, T) == {"kind": "scheduled", "date": "2026-11-05",
                                      "basis": ic.project(d, None, T)["basis"]}
    d["expected_date"] = date(2026, 10, 30)
    assert ic.project(d, None, T)["kind"] == "overdue"


def _cohort(n_priced, n_withdrawn, n_pending, lag, spac=False):
    """Deals filed 200 days before T: `n_priced` priced `lag` days after."""
    deals = {}
    fd = T - timedelta(days=200)
    for i in range(n_priced):
        deals[f"p{i}"] = {"filed_date": fd, "priced_date": fd + timedelta(days=lag + i), "spac": spac}
    for i in range(n_withdrawn):
        deals[f"w{i}"] = {"filed_date": fd, "withdrawn_date": fd + timedelta(days=90), "spac": spac}
    for i in range(n_pending):
        deals[f"q{i}"] = {"filed_date": fd, "spac": spac}
    return deals


def test_comparables_are_conditional_on_age_and_class():
    deals = _cohort(10, 5, 5, lag=20)
    deals["late"] = {"filed_date": T - timedelta(days=200), "priced_date": T - timedelta(days=100),
                     "spac": False}
    deals["spac"] = {"filed_date": T - timedelta(days=200), "priced_date": T - timedelta(days=150),
                     "spac": True}
    me = {"filed_date": T - timedelta(days=60), "spac": False}
    deals["me"] = me
    c = ic.comparables(deals, me, T)
    # at age 60 the 10 early pricers (lags 20–29) are gone; the late one
    # (lag 100) and the 5 still waiting remain, plus 5 withdrawals at day 90.
    assert c["at_risk"] == 11 and c["priced"] == 1 and c["withdrawn"] == 5 and c["pending"] == 5, c
    assert c["lag_q50"] == 100


def test_estimate_window_and_long_shot():
    deals = _cohort(20, 5, 5, lag=20)
    me = {"filed_date": T - timedelta(days=5), "spac": False, "status": "filed"}
    deals["me"] = me
    p = ic.project(me, ic.comparables(deals, me, T), T)
    assert p["kind"] == "estimate" and p["lo"] >= T.isoformat() and p["lo"] <= p["date"] <= p["hi"], p
    # T is a Sunday: no part of the window starts on a weekend
    assert all(date.fromisoformat(p[k]).weekday() < 5 for k in ("lo", "date", "hi")), p
    assert abs(p["share"] - 20 / 30) < 1e-9
    deals = _cohort(6, 30, 30, lag=20)
    deals["me"] = me
    assert ic.project(me, ic.comparables(deals, me, T), T)["kind"] == "long_shot"


def test_dormant_beats_estimate():
    me = {"filed_date": T - timedelta(days=300), "status": "filed",
          "last_filing_date": (T - timedelta(days=ic.DORMANT_DAYS + 1)).isoformat()}
    assert ic.project(me, None, T)["kind"] == "dormant"


def test_lockup_uses_the_deal_term_and_skips_spacs():
    deals = {
        "a": {"deal_id": "a", "ticker": "AAA", "company": "A", "priced_date": T - timedelta(days=80),
              "lockup_days": 90, "spac": False},
        "b": {"deal_id": "b", "ticker": "BBB", "company": "B", "priced_date": T - timedelta(days=170),
              "lockup_days": None, "spac": False},
        "c": {"deal_id": "c", "ticker": "CCCU", "company": "C Acquisition", "priced_date": T - timedelta(days=170),
              "lockup_days": 180, "spac": True},
        "d": {"deal_id": "d", "ticker": "DDD", "company": "D", "priced_date": T - timedelta(days=80),
              "lockup_days": 180, "spac": False},
    }
    rows = {r["ticker"]: r for r in ic.lockup_rows(deals, T)}
    assert set(rows) == {"AAA", "BBB", "DDD"}, rows
    # the term runs from the prospectus, the trading day before the first trade
    want = ic.prev_trading_day(T - timedelta(days=80)) + timedelta(days=90)
    assert rows["AAA"]["expiry"] == want.isoformat() and rows["AAA"]["basis"] == "term", rows["AAA"]
    assert rows["BBB"]["basis"] == "assumed" and rows["BBB"]["lockup_days"] == 180
    ant = {"x": {"deal_id": "x", "ticker": "ANT", "company": "Anthropic", "priced_date": date(2026, 11, 19),
                 "lockup_days": 180, "spac": False}}
    assert ic.lockup_rows(ant, date(2027, 5, 1))[0]["expiry"] == "2027-05-17"  # prospectus Nov 18 + 180


def test_new_blank_check_without_sic_is_a_spac():
    # Churchill Capital Corp XIV: filed, ranged at $10.00 units, EDGAR's SIC still ""
    d = {"company": "Churchill Capital Corp XIV", "ticker": "CXIVU", "price_range": "10.00", "final_price": None,
         "filed_date": date(2026, 11, 4), "expected_date": None, "spac": False}
    ic.apply_submissions(d, {"sic": "", "filings": {"recent": {}}}, date(2026, 11, 26))
    assert d["spac"] is True
    op = {"company": "Zeno42 Inc.", "ticker": "ZENO", "price_range": "", "final_price": None,
          "filed_date": date(2026, 11, 19), "expected_date": None, "spac": False}
    ic.apply_submissions(op, {"sic": "", "filings": {"recent": {}}}, date(2026, 11, 26))
    assert op["spac"] is False


def test_market_holidays_and_trading_days():
    assert ic.market_holidays(2026) == {date(2026, 1, 1), date(2026, 1, 19), date(2026, 2, 16), date(2026, 4, 3),
                                        date(2026, 5, 25), date(2026, 6, 19), date(2026, 7, 3), date(2026, 9, 7),
                                        date(2026, 11, 26), date(2026, 12, 25)}
    assert ic._easter(2027) == date(2027, 3, 28) and date(2027, 3, 26) in ic.market_holidays(2027)
    assert ic._weekday(date(2026, 12, 25)) == date(2026, 12, 28)   # Christmas (Fri) -> Monday
    assert ic.prev_trading_day(date(2026, 11, 27)) == date(2026, 11, 25)  # over Thanksgiving


def test_split_factor_from_cached_splits():
    class C:
        def __init__(self, d): self.d = d
        def get(self, k, ttl): return self.d.get(k)
        def stale(self, k): return self.d.get(k)
        def put(self, k, v): self.d[k] = v
    deals = {"r": {"ticker": "RPGL", "priced_date": date(2026, 1, 10)},
             "n": {"ticker": "NEW", "priced_date": date(2026, 11, 1)}}
    cache = C({"splits:RPGL": [["2025-12-01", 0.5], ["2026-02-24", 0.05], ["2026-05-28", 0.025]],
               "splits:NEW": []})
    ic.split_factors(cache, deals, date(2026, 11, 26), offline=True)
    assert abs(deals["r"]["split_factor"] - 0.05 * 0.025) < 1e-15   # only the splits after pricing
    assert deals["n"]["split_factor"] == 1.0
    # an old copy beats the unadjusted price when it cannot be fetched now
    old = {"o": {"ticker": "OLD", "priced_date": date(2026, 1, 10)}}

    class Expired(C):
        def get(self, k, ttl): return None
    ic.split_factors(Expired({"splits:OLD": [["2026-03-01", 0.1]]}), old, date(2026, 11, 26), offline=False) \
        if __import__("importlib").util.find_spec("yfinance") is None else None
    if __import__("importlib").util.find_spec("yfinance") is None:
        assert old["o"]["split_factor"] == 0.1, old
    miss = {"m": {"ticker": "MISS", "priced_date": date(2026, 11, 1)}}
    ic.split_factors(C({}), miss, date(2026, 11, 26), offline=True)
    assert miss["m"]["split_factor"] is None   # unknown, not "no split"


def test_yahoo_spells_nyse_units_base_un():
    # 2026-12-16: Yahoo had nothing for BIIIU / AAC'U — it (and SEC's ticker
    # list) spells an NYSE unit BIII-UN / AAC-UN; a Nasdaq unit keeps its U.
    y = ic.yahoo_symbol
    assert y({"ticker": "BIIIU", "exchange": "NYSE", "spac": True}) == "BIII-UN"
    assert y({"ticker": "UACU", "exchange": "NYSE MKT", "spac": True}) == "UAC-UN"
    assert y({"ticker": "VIIU", "exchange": "NYSE", "spac": True}) == "VII-UN"
    assert y({"ticker": "AAC'U", "exchange": "NYSE", "spac": True}) == "AAC-UN"
    assert y({"ticker": "AAC'U", "exchange": "NYSE", "spac": False}) == "AAC-UN"   # 'U is a unit outright
    assert y({"ticker": "BBCQU", "exchange": "NASDAQ Global", "spac": True}) == "BBCQU"
    assert y({"ticker": "INTU", "exchange": "NYSE", "spac": False}) == "INTU"     # a stock ending in U
    assert y({"ticker": "AAC'U", "exchange": "", "spac": False}) == "AAC-UN"      # 'U whatever the exchange
    assert y({"ticker": "BIIIU", "exchange": "", "spac": True}) == "BIIIU"         # no exchange: as given
    assert y({"ticker": "BRK.B", "exchange": "NYSE"}) == "BRK-B"
    assert y({"ticker": "", "exchange": "NYSE", "spac": True}) == ""
    # the split lookup asks Yahoo's spelling, and keys its cache by it
    class C:
        def __init__(self, d): self.d = d
        def get(self, k, ttl): return self.d.get(k)
        def stale(self, k): return self.d.get(k)
        def put(self, k, v): self.d[k] = v
    deals = {"u": {"ticker": "BIIIU", "exchange": "NYSE", "spac": True, "priced_date": date(2026, 1, 6)},
             # filed for the NYSE, listed on Nasdaq: Yahoo has KTWOU, not KTWO-UN
             "k": {"ticker": "KTWOU", "exchange": "NYSE", "spac": True, "priced_date": date(2026, 1, 29)},
             # neither spelling answered yet: the first guess
             "n": {"ticker": "LEGOU", "exchange": "NYSE MKT", "spac": True, "priced_date": date(2026, 1, 23)},
             "a": {"ticker": "AAC'U", "exchange": "NYSE", "spac": True, "priced_date": date(2026, 6, 30)}}
    ic.split_factors(C({"splits:BIII-UN": [], "splits:KTWOU": [], "splits:AAC-UN": []}), deals,
                     date(2026, 11, 26), offline=True)
    assert (deals["u"]["yahoo"], deals["u"]["split_factor"]) == ("BIII-UN", 1.0), deals["u"]
    assert (deals["k"]["yahoo"], deals["k"]["split_factor"]) == ("KTWOU", 1.0), deals["k"]
    assert (deals["n"]["yahoo"], deals["n"]["split_factor"]) == ("LEGO-UN", None), deals["n"]
    assert deals["a"]["yahoo"] == "AAC-UN", deals["a"]
    assert ic._yahoo_candidates({"ticker": "AAC'U", "exchange": "NYSE"}) == ["AAC-UN"]
    # only a unit has another spelling: an operating ABCU never borrows ABC-UN's quote
    assert ic._yahoo_candidates({"ticker": "INTU", "exchange": "NASDAQ Global"}) == ["INTU"]
    assert ic._yahoo_candidates({"ticker": "BBCQU", "exchange": "NASDAQ Global", "spac": True}) == \
        ["BBCQU", "BBCQ-UN"]
    assert ic._yahoo_candidates({"ticker": "XYZU", "exchange": "NASDAQ Global", "final_price": 10.0}) == \
        ["XYZU", "XYZ-UN"]
    # the guess is the calendar's: an exchange the enrich pass fills in later
    # does not reorder the spellings
    late = {"ticker": "BIIIU", "exchange": "NYSE", "spac": True, "yahoo_guess": "BIIIU"}
    assert ic._yahoo_candidates(late) == ["BIIIU", "BIII-UN"]


def test_yahoo_other_spelling_asked_only_without_history():
    class C:
        def __init__(self, d): self.d = d
        def get(self, k, ttl): return self.d.get(k)
        def stale(self, k): return self.d.get(k)
        def put(self, k, v): self.d[k] = v
    asked = []

    def fake(cache, syms, got):
        asked.append(list(syms))
        for t in syms:
            if t in ("BIII-UN", "KTWOU", "NEWU", "RFS-UN"):
                got[t] = []
                cache.put(f"splits:{t}", [])
                cache.put(f"lastbar:{t}", ["2026-12-15", "2026-12-16"])  # as the download writes both
        return {t for t in syms if t == "RFSU"}       # Yahoo refused this one: no answer
    deals = {"b": {"ticker": "BIIIU", "exchange": "NYSE", "spac": True, "priced_date": date(2026, 1, 6)},
             "k": {"ticker": "KTWOU", "exchange": "NYSE", "spac": True, "priced_date": date(2026, 1, 29)},
             "n": {"ticker": "NEWU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 2, 1)},
             "c": {"ticker": "CXIVU", "exchange": "NYSE", "spac": True, "priced_date": date(2026, 2, 1)},
             # refused (429) on the guess: the other spelling is not tried on that
             "r": {"ticker": "RFSU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 2, 1)}}
    for d in deals.values():
        d["yahoo_guess"] = ic.yahoo_symbol(d)
    orig = ic._download_splits
    ic._download_splits = fake
    try:
        cache = C({"splits:CXIV-UN": [], "lastbar:CXIV-UN": ["2026-12-15", "2026-12-16"]})  # known: not asked
        ic.split_factors(cache, deals, date(2026, 11, 26), offline=False)
        assert asked == [["BIII-UN", "KTWO-UN", "NEWU", "RFSU"], ["KTWOU"]], asked
        assert [deals[k]["yahoo"] for k in "bkncr"] == ["BIII-UN", "KTWOU", "NEWU", "CXIV-UN", "RFSU"]
        assert deals["r"]["split_factor"] is None
        asked.clear()   # next day: known spellings are not asked; the refused guess is, and only it
        ic.split_factors(cache, deals, date(2026, 11, 27), offline=False)
        assert asked == [["RFSU"]], asked
    finally:
        ic._download_splits = orig


def test_not_on_yahoo_after_a_week_without_history():
    # 2026-12-16: old units Yahoo never listed were asked on every refresh,
    # each a "no quote returned" in the data status.
    class C:
        def __init__(self, d): self.d = d
        def get(self, k, ttl): return self.d.get(k)
        def stale(self, k): return self.d.get(k)
        def put(self, k, v): self.d[k] = v
    asked = []

    def fake(cache, syms, got):
        asked.append(list(syms))
        for t in syms:
            if t == "LIVEU":
                got[t] = []
                cache.put(f"splits:{t}", [])
                cache.put(f"lastbar:{t}", ["2026-12-15", "2026-12-16"])  # as the download writes both
            elif t != "BUSYU":
                cache.put(f"nohist:{t}", True)   # answered: nothing
        return {"BUSYU"} & set(syms)             # refused: no answer
    T = date(2026, 12, 16)
    deals = {"old": {"ticker": "APURU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 5, 21)},
             "new": {"ticker": "FRSHU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 12, 15)},
             "busy": {"ticker": "BUSYU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 5, 1)},
             "live": {"ticker": "LIVEU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 5, 1)}}
    orig = ic._download_splits
    ic._download_splits = fake
    try:
        cache = C({})
        ic.split_factors(cache, deals, T, offline=False)
        assert deals["old"].get("on_yahoo") is False, deals["old"]    # both spellings: nothing, for months
        assert "on_yahoo" not in deals["new"]                          # priced yesterday: no bars yet
        assert "on_yahoo" not in deals["busy"]                         # refused is no answer
        assert "on_yahoo" not in deals["live"]
        # the next pass that day asks nothing Yahoo already answered about a
        # settled deal — only the refused one, and the fresh listing (whose
        # first bar decides its spelling)
        asked.clear()
        for d in deals.values():
            d.pop("on_yahoo", None)
        ic.split_factors(cache, deals, T, offline=False)
        assert asked == [["BUSYU", "FRSHU"], ["FRSH-UN"]], asked
        assert deals["old"].get("on_yahoo") is False
        # the fast pass (offline) reads the same answer
        deals["old"].pop("on_yahoo")
        ic.split_factors(cache, deals, T, offline=True)
        assert deals["old"].get("on_yahoo") is False

        # ...but not an old one: a listing-day "no history" outliving a week
        # of refused daily passes must not hide a stock that trades
        class Aged(C):
            def get(self, k, ttl):
                return None if k.startswith("nohist:") and ttl < 5 * 86400 else self.d.get(k)
        deals["old"].pop("on_yahoo")
        ic.split_factors(Aged(dict(cache.d)), deals, T, offline=True)
        assert "on_yahoo" not in deals["old"], deals["old"]
    finally:
        ic._download_splits = orig


def test_not_on_yahoo_once_it_stopped_trading():
    # IPFXU (units split into shares and warrants) kept its history, last
    # bar Nov 23: every quote ask was "no quote returned"
    class C:
        def __init__(self, d): self.d = d
        def get(self, k, ttl): return self.d.get(k)
        def stale(self, k): return self.d.get(k)
        def put(self, k, v): self.d[k] = v
    T = date(2026, 12, 16)
    deals = {"gone": {"ticker": "IPFXU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 3, 27)},
             "live": {"ticker": "NWAXU", "exchange": "NYSE", "spac": True, "priced_date": date(2025, 12, 4)},
             # seen trading on Dec 1, read on Dec 16: quiet since is not a stop
             "seen": {"ticker": "SEENU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 3, 1)}}
    cache = C({"splits:IPFXU": [], "lastbar:IPFXU": ["2026-11-23", "2026-12-16"],
               "splits:NWAX-UN": [], "lastbar:NWAX-UN": ["2026-12-15", "2026-12-16"],
               "splits:SEENU": [], "lastbar:SEENU": ["2026-12-01", "2026-12-01"]})
    ic.split_factors(cache, deals, T, offline=True)
    assert deals["gone"].get("on_yahoo") is False, deals["gone"]
    assert "on_yahoo" not in deals["live"] and "on_yahoo" not in deals["seen"]
    assert deals["gone"]["split_factor"] == 1.0   # its splits still count


def test_stopped_means_outside_the_quotes_five_sessions():
    # finterm's quote is 5 sessions of bars: KRAQU (last bar Mon Dec 7) and
    # JATT (Tue Dec 8) failed it on Dec 16 but were inside 10 calendar days
    class C:
        def __init__(self, d): self.d = d
        def get(self, k, ttl): return self.d.get(k)
        def stale(self, k): return self.d.get(k)
        def put(self, k, v): self.d[k] = v
    assert ic.sessions_between(date(2026, 12, 8), date(2026, 12, 16)) == 5   # 9 10 11 14 15
    assert ic.sessions_between(date(2026, 12, 9), date(2026, 12, 16)) == 4
    # Thanksgiving (Thu Nov 26) is no session: Nov 25 is inside the window on Dec 3
    assert ic.sessions_between(date(2026, 11, 25), date(2026, 12, 3)) == 4   # 27 30 1 2
    T = date(2026, 12, 16)
    deals = {t: {"ticker": t, "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 1, 28)}
             for t in ("KRAQU", "JATTU", "LIVEU", "HOLIU")}
    cache = C({"splits:KRAQU": [], "lastbar:KRAQU": ["2026-12-07", "2026-12-16"],
               "splits:JATTU": [], "lastbar:JATTU": ["2026-12-08", "2026-12-16"],
               "splits:LIVEU": [], "lastbar:LIVEU": ["2026-12-09", "2026-12-16"],
               "splits:HOLIU": [], "lastbar:HOLIU": ["2026-11-25", "2026-12-03"]})
    ic.split_factors(cache, deals, T, offline=True)
    assert deals["KRAQU"].get("on_yahoo") is False and deals["JATTU"].get("on_yahoo") is False
    assert "on_yahoo" not in deals["LIVEU"]   # Dec 9 is in Dec 16's five
    assert "on_yahoo" not in deals["HOLIU"]   # a holiday is not a session


def test_history_cached_before_lastbar_is_asked_again():
    # splits: rows written before lastbar: existed kept a stopped unit asked
    # for a quote until they expired a day later (IPFXU, 2026-12-16)
    class C:
        def __init__(self, d): self.d = d
        def get(self, k, ttl): return self.d.get(k)
        def stale(self, k): return self.d.get(k)
        def put(self, k, v): self.d[k] = v
    asked = []

    def fake(cache, syms, got):
        asked.append(list(syms))
        for t in syms:
            got[t] = []
            cache.put(f"splits:{t}", [])
            cache.put(f"lastbar:{t}", ["2026-11-23", "2026-12-16"])
        return set()
    T = date(2026, 12, 16)
    deals = {"gone": {"ticker": "IPFXU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 3, 27)},
             "barred": {"ticker": "LIVEU", "exchange": "NASDAQ Global", "spac": True, "priced_date": date(2026, 3, 1)}}
    orig = ic._download_splits
    ic._download_splits = fake
    try:
        cache = C({"splits:IPFXU": [], "splits:LIVEU": [], "lastbar:LIVEU": ["2026-12-15", "2026-12-16"]})
        ic.split_factors(cache, deals, T, offline=True)
        assert asked == [] and "on_yahoo" not in deals["gone"]   # the fast pass downloads nothing
        ic.split_factors(cache, deals, T, offline=False)
        assert asked == [["IPFXU"]], asked                        # only the one without a bar
        assert deals["gone"].get("on_yahoo") is False
        assert "on_yahoo" not in deals["barred"]
        deals["gone"].pop("on_yahoo")
        ic.split_factors(cache, deals, T, offline=False)
        assert asked == [["IPFXU"]], asked                        # once
        assert deals["gone"].get("on_yahoo") is False
    finally:
        ic._download_splits = orig


def test_download_records_no_history_only_for_an_answer():
    import types
    class Cols:
        def get_level_values(self, i): return []
    class Data:
        columns = Cols()
    yf = types.ModuleType("yfinance")
    yf.download = lambda *a, **k: Data()               # nothing for anyone
    yf.shared = types.SimpleNamespace(_ERRORS={"BUSYU": "YFRateLimitError('Too Many Requests')"})
    yd = types.ModuleType("yfinance_data")
    yd._download_refusals = lambda syms, errs: {s: e for s, e in errs.items() if s in syms}
    saved = {k: sys.modules.get(k) for k in ("yfinance", "yfinance_data")}
    sys.modules.update({"yfinance": yf, "yfinance_data": yd})
    try:
        class C:
            def __init__(self): self.d = {}
            def put(self, k, v): self.d[k] = v
        cache, got = C(), {}
        refused = ic._download_splits(cache, ["APURU", "BUSYU"], got)
        assert refused == {"BUSYU"}, refused
        assert cache.d == {"nohist:APURU": True}, cache.d    # the refused one is not "no history"
    finally:
        for k, v in saved.items():
            if v is None:
                sys.modules.pop(k, None)
            else:
                sys.modules[k] = v


def test_build_emits_yahoo_symbol():
    class C:
        def get(self, k, ttl): return None
        def stale(self, k): return None
        def put(self, k, v): pass
        def written_at(self, k): return None
    doc = month(priced=[{"dealID": "1", "companyName": "Black Spade Acquisition III Co",
                         "proposedTickerSymbol": "BIIIU", "proposedExchange": "NYSE",
                         "proposedSharePrice": "10.00", "pricedDate": "1/06/2026"},
                        {"dealID": "2", "companyName": "Bleichroeder Acquisition Corp. II",
                         "proposedTickerSymbol": "BBCQU", "proposedExchange": "NASDAQ Global",
                         "proposedSharePrice": "10.00", "pricedDate": "1/08/2026"}])
    orig = (ic.fetch_months, ic.enrich_deals)
    ic.fetch_months = lambda cache, months, today: ([doc], [], [])
    ic.enrich_deals = lambda *a, **k: False
    try:
        out = ic.build(today=date(2026, 2, 1), cache=C())
    finally:
        ic.fetch_months, ic.enrich_deals = orig
    by = {d["deal_id"]: d for d in out["deals"]}
    assert (by["1"]["ticker"], by["1"]["yahoo"]) == ("BIIIU", "BIII-UN"), by["1"]
    assert (by["2"]["ticker"], by["2"]["yahoo"]) == ("BBCQU", "BBCQU"), by["2"]


def test_overview_dashes_are_absent():
    po = {"SECCIK": {"value": "0002103076"}, "LockupPeriodNumberofDays": {"value": "--"},
          "ProposedSharePrice": {"value": "$19.00-21.00"}, "SharesOffered": {"value": 16000000.0},
          "SharesOverAllotment": {"value": "2,400,000"}}
    ov = ic.parse_overview(po)
    assert ov["cik"] == "2103076" and ov["lockup_days"] is None and ov["shares"] == 16_000_000
    assert ov["overallot"] == 2_400_000


def test_month_copy_taken_while_open_is_not_trusted_for_three_days():
    nov1 = date(2026, 11, 1)
    oct31_10am = ic._month_end_epoch("2026-10") - 14 * 3600
    assert ic._month_ttl("2026-10", nov1, oct31_10am) == 30 * 60
    assert ic._month_ttl("2026-10", nov1, ic._month_end_epoch("2026-10") + 2 * 86400) == 3 * 86400
    assert ic._month_ttl("2026-11", nov1, None) == 30 * 60


def test_pending_overview_is_reread_once_the_deal_prices():
    import tempfile
    c = ic.Cache(os.path.join(tempfile.mkdtemp(), "c.sqlite"))
    c.put("ov:123", {"lockup_days": None})          # cached while pending (no _final)
    calls = []
    real = ic._fetch_overview_net
    ic._fetch_overview_net = lambda did: calls.append(did) or {"lockup_days": 90}
    try:
        assert ic.overviews(c, [("123", False)])["123"] == {"lockup_days": None}
        assert calls == []
        got = ic.overviews(c, [("123", True)])["123"]
        assert calls == ["123"] and got["lockup_days"] == 90 and got["_final"]
        calls.clear()
        assert ic.overviews(c, [("123", True)])["123"]["lockup_days"] == 90 and calls == []
    finally:
        ic._fetch_overview_net = real


def test_fast_pass_reproduces_the_last_enrich_from_the_cache():
    # The fast pass is what the reader waits on; the enrich pass can wait
    # minutes for a Python slot. When the cache can give the last enrich's
    # answer, the fast pass is that answer — with no request at all.
    # Otherwise it stays a plain calendar (no mix of verdicts and blanks).
    import tempfile
    c = ic.Cache(os.path.join(tempfile.mkdtemp(), "c.sqlite"))
    for m in ic.months_to_read(T):
        c.put(f"month:{m}", month())
    oct_filed = [{"dealID": "9-9", "companyName": "Opay Inc", "filedDate": "10/9/2026"},
                 {"dealID": "8-8", "companyName": "Other Inc", "filedDate": "10/12/2026"}]
    c.put("month:2026-10", month(filed=oct_filed))
    c.put("ov:9-9", {"cik": "999"})
    c.put("ov:8-8", {"cik": "888"})
    c.put("sub2:999", OPAY)
    real, real_sec = ic._http_json, ic.sec_http.get

    def no_request(*a, **k):
        raise AssertionError("fast pass made a request")
    ic._http_json = ic.sec_http.get = no_request

    def fast():
        return ic.build(today=T, enrich=False, cache=c)
    try:
        # never enriched: nothing to reproduce
        c.put("sub2:888", sub([("S-1", "2026-10-12")]))
        r = fast()
        assert not r["enriched"] and r["enriched_from"] is None, r
        assert all("stage" not in d for d in r["deals"]), r["deals"]
        # the last enrich had everything
        c.put(ic.ENRICH_RUN_KEY, {"ov": [], "sub": []})
        r = fast()
        assert r["enriched"] and r["enriched_from"] == "cache" and r["enriched_at"], r
        stages = {d["deal_id"]: d.get("stage") for d in r["deals"]}
        assert stages == {"9-9": "effective", "8-8": "on_file"}, stages
        # SEC refused 888 in the last enrich too: still that run's answer
        c.con.execute("DELETE FROM kv WHERE k LIKE '%sub2:888'")
        c.put(ic.ENRICH_RUN_KEY, {"ov": [], "sub": ["888"]})
        r = fast()
        assert r["enriched"], r
        assert {d["deal_id"]: d.get("edgar_failed") for d in r["deals"]} == {"9-9": False, "8-8": True}
        # …but a deal filed since that run is not in the cached picture
        c.put("month:2026-10", month(filed=oct_filed + [
            {"dealID": "7-7", "companyName": "New Inc", "filedDate": "10/30/2026"}]))
        assert not fast()["enriched"]
        c.put("month:2026-10", month(filed=oct_filed))
        # a priced deal whose overview was cached while pending (no lock-up yet)
        c.put("month:2026-10", month(filed=oct_filed, priced=[
            {"dealID": "6-6", "companyName": "Priced Inc", "pricedDate": "10/20/2026",
             "proposedSharePrice": "10.00"}]))
        c.put("ov:6-6", {"cik": "666"})  # no _final
        assert not fast()["enriched"]
        c.put("ov:6-6", {"cik": "666", "lockup_days": 180, "_final": True})
        assert fast()["enriched"]
        # a run older than a week: wait for a real enrich
        c.con.execute("UPDATE kv SET at=at-8*86400 WHERE k LIKE ?", (f"%{ic.ENRICH_RUN_KEY}",))
        c.con.commit()
        assert not fast()["enriched"]
    finally:
        ic._http_json, ic.sec_http.get = real, real_sec


def test_enrich_records_what_it_could_not_get():
    import tempfile
    c = ic.Cache(os.path.join(tempfile.mkdtemp(), "c.sqlite"))
    deals = {"9-9": {"deal_id": "9-9", "company": "A", "status": "filed", "filed_date": T - timedelta(days=20)},
             "8-8": {"deal_id": "8-8", "company": "B", "status": "filed", "filed_date": T - timedelta(days=20)}}
    real_ov, real_sub = ic._fetch_overview_net, ic._fetch_submissions_net
    ic._fetch_overview_net = lambda did: {"cik": "999"} if did == "9-9" else None
    ic._fetch_submissions_net = lambda cik: None
    try:
        assert ic.enrich_deals(deals, c, T, errors=[])
        assert c.get(ic.ENRICH_RUN_KEY, None) == {"ov": ["8-8"], "sub": ["999"]}
    finally:
        ic._fetch_overview_net, ic._fetch_submissions_net = real_ov, real_sub


def test_ladder_floor_uses_the_as_of_date():
    d = {"deal_id": "u", "company": "U", "status": "filed", "filed_date": None, "expected_date": None}
    # As of 2026-06-01 the floor is 2025-06-01: a 2025-07 S-1 is in the
    # ladder (the real date would have cut it off).
    ic.apply_submissions(d, sub([("S-1", "2025-07-01")]), date(2026, 6, 1))
    assert d["stage"] == "on_file" and len(d["ladder"]) == 1, d


def main():
    tests = [v for k, v in sorted(globals().items()) if k.startswith("test_") and callable(v)]
    for t in tests:
        try:
            t()
            print(f"ok   {t.__name__}")
        except AssertionError as e:
            print(f"FAIL {t.__name__}: {e}")
            FAILURES.append(t.__name__)
        except Exception:
            import traceback
            print(f"ERROR: {t.__name__}")
            traceback.print_exc()
            FAILURES.append(t.__name__)
    print()
    if FAILURES:
        print(f"{len(FAILURES)} failure(s): {', '.join(FAILURES)}")
        return 1
    print("all ipo calendar tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
