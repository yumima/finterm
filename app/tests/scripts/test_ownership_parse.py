#!/usr/bin/env python3
"""Form 4 parsing and insider classification for the OWNERSHIP screen.

These run the SHIPPED functions from sec_ownership_data — no network, no
mirrored copies that could drift away from the code they claim to cover.

Three things here were found by testing against live EDGAR rather than by
reading the code, and each has a test below:

  • EDGAR carries the beneficial-ownership schedules under TWO spellings in the
    same submissions index — "SC 13D/A" and "SCHEDULE 13D/A". GameStop's index
    has all four variants at once. Matching one spelling silently dropped the
    newer structured filings, which reads as "no activist stakes" on an issuer
    that has several.

  • The routine/opportunistic classification needs years of history per insider,
    but the transaction table has to be capped — Ford filed 361 Form 4s in four
    years. Taking the most recent N collapsed the window to about one year and
    left every insider permanently "unclassified" on exactly the large caps
    people look at. Classification now reads each insider's own submissions
    index instead, so the cap and the classification stop fighting.

  • primaryDocument is often the XSL-rendered path; the machine-readable XML
    sits beside it with that prefix stripped.

The recurring principle in the assertions: a field absent from the filing must
be ABSENT from the output, never defaulted. A price of 0 is a real filed value
(a gift, a grant) and a price that was not reported is not, and the UI can only
tell them apart if the parser does.
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))

import sec_http  # noqa: E402
import sec_ownership_data as so  # noqa: E402

FAILURES = []


def check(name, cond, detail=""):
    if cond:
        print(f"PASS : {name}")
    else:
        print(f"FAIL : {name} {detail}")
        FAILURES.append(name)


# A Form 4 with the exact shape EDGAR serves: <value> wrappers on the leaves,
# one reporting owner with two roles, and three transactions — an open-market
# purchase with a price, a grant with no price reported, and a derivative row.
FORM4 = b"""<?xml version="1.0"?>
<ownershipDocument>
  <issuer>
    <issuerCik>0000320193</issuerCik>
    <issuerName>Example Corp</issuerName>
    <issuerTradingSymbol>EXC</issuerTradingSymbol>
  </issuer>
  <reportingOwner>
    <reportingOwnerId>
      <rptOwnerCik>0001111111</rptOwnerCik>
      <rptOwnerName>Doe Jane</rptOwnerName>
    </reportingOwnerId>
    <reportingOwnerRelationship>
      <isDirector>1</isDirector>
      <isOfficer>1</isOfficer>
      <officerTitle>Chief Financial Officer</officerTitle>
    </reportingOwnerRelationship>
  </reportingOwner>
  <nonDerivativeTable>
    <nonDerivativeTransaction>
      <securityTitle><value>Common Stock</value></securityTitle>
      <transactionDate><value>2026-03-04</value></transactionDate>
      <transactionCoding><transactionCode>P</transactionCode></transactionCoding>
      <transactionAmounts>
        <transactionShares><value>1500</value></transactionShares>
        <transactionPricePerShare><value>42.50</value></transactionPricePerShare>
        <transactionAcquiredDisposedCode><value>A</value></transactionAcquiredDisposedCode>
      </transactionAmounts>
      <postTransactionAmounts>
        <sharesOwnedFollowingTransaction><value>20000</value></sharesOwnedFollowingTransaction>
      </postTransactionAmounts>
      <ownershipNature>
        <directOrIndirectOwnership><value>D</value></directOrIndirectOwnership>
      </ownershipNature>
    </nonDerivativeTransaction>
    <nonDerivativeTransaction>
      <securityTitle><value>Common Stock</value></securityTitle>
      <transactionDate><value>2026-02-01</value></transactionDate>
      <transactionCoding><transactionCode>A</transactionCode></transactionCoding>
      <transactionAmounts>
        <transactionShares><value>800</value></transactionShares>
        <transactionAcquiredDisposedCode><value>A</value></transactionAcquiredDisposedCode>
      </transactionAmounts>
    </nonDerivativeTransaction>
  </nonDerivativeTable>
  <derivativeTable>
    <derivativeTransaction>
      <securityTitle><value>Stock Option</value></securityTitle>
      <transactionDate><value>2026-02-01</value></transactionDate>
      <transactionCoding><transactionCode>M</transactionCode></transactionCoding>
      <transactionAmounts>
        <transactionShares><value>500</value></transactionShares>
        <transactionAcquiredDisposedCode><value>D</value></transactionAcquiredDisposedCode>
      </transactionAmounts>
    </derivativeTransaction>
  </derivativeTable>
</ownershipDocument>
"""


def test_a_missing_edgar_file_is_not_a_refusal():
    # Labor Day 2026: EDGAR answered the missing daily index 403 with an S3
    # AccessDenied document. Read as a refusal, the scan stopped there for good.
    s3 = ('<?xml version="1.0" encoding="UTF-8"?>\n<Error><Code>AccessDenied</Code>'
          '<Message>Access Denied</Message></Error>')
    check("S3 AccessDenied = no such file", sec_http.missing_archive_object(s3))
    check("SEC's rate-limit page stays a refusal",
          not sec_http.missing_archive_object("<html><h1>Request Rate Threshold Exceeded</h1></html>"))
    check("empty body stays a refusal", not sec_http.missing_archive_object(""))


def test_a_refused_filing_index_is_an_error_not_a_quiet_company():
    """Found by running it: with EDGAR refusing the submissions index, both
    fetchers answered "0 filings" with no error, and the screen said a company
    with a hundred Form 4s had none."""
    real = so._submissions
    so._submissions = lambda cik: None
    try:
        ins = so.fetch_insiders("", cik="320187")
        stakes = so.fetch_stakes("", cik="320187")
        proposed = so.fetch_proposed_sales("", cik="320187")
        quiet = so.recent_filings("320187", ["4"], "2000-01-01")
    finally:
        so._submissions = real
    check("insiders: refused index is an error", bool(ins.get("error")) and "transactions" not in ins, ins)
    check("stakes: refused index is an error", bool(stakes.get("error")) and "stakes" not in stakes, stakes)
    check("proposed sales: refused index is an error", bool(proposed.get("error")), proposed)
    check("an error the caller may retry", ins.get("transient") is True)
    # The per-insider history lookup keeps the lenient reading: one person's
    # index failing leaves them unclassified, it does not fail the page.
    check("lenient callers still get an empty list", quiet == [])


def test_parse_reads_the_filed_values():
    rows = so.parse_form4(FORM4, "http://x/form4.xml")
    check("parse: three transactions", len(rows) == 3, f"got {len(rows)}")
    buy = [r for r in rows if r["code"] == "P"][0]
    check("parse: insider name", buy["insider"] == "Doe Jane", buy["insider"])
    check("parse: issuer symbol", buy["symbol"] == "EXC", buy["symbol"])
    check("parse: shares", buy.get("shares") == 1500.0, str(buy.get("shares")))
    check("parse: price", buy.get("price") == 42.50, str(buy.get("price")))
    check("parse: value is shares x price", buy.get("value") == 1500 * 42.50)
    check("parse: direction", buy.get("direction") == "acquired")
    check("parse: shares held after", buy.get("shares_held_after") == 20000.0)
    check("parse: ownership", buy.get("ownership") == "direct")
    check("parse: source url carried", buy["source_url"] == "http://x/form4.xml")


def test_roles_include_the_officer_title():
    rows = so.parse_form4(FORM4, "u")
    roles = rows[0]["roles"]
    check("roles: director", "Director" in roles, str(roles))
    check("roles: officer title not the word Officer",
          "Chief Financial Officer" in roles, str(roles))


def test_absent_fields_are_absent_not_zero():
    # The grant reports no price. A defaulted 0 would render as "bought at
    # $0.00" — a confident number the filing never stated.
    rows = so.parse_form4(FORM4, "u")
    grant = [r for r in rows if r["code"] == "A"][0]
    check("absent: no price key", "price" not in grant, str(grant.get("price")))
    check("absent: no value key", "value" not in grant)
    check("absent: no shares_held_after", "shares_held_after" not in grant)
    check("absent: shares still present", grant.get("shares") == 800.0)


def test_ten_percent_owner_and_plan_flags():
    # The two exclusions the evidence turns on. A 10% owner's buys rank
    # inverted (Lakonishok & Lee); a 10b5-1 plan trade was decided months
    # before it printed. Both must travel with every row — and the plan flag
    # must be ABSENT on a filing that predates the checkbox, not False.
    rows = so.parse_form4(FORM4, "u")
    check("flags: an ordinary officer is not a 10% owner", rows[0]["ten_percent_owner"] is False)
    check("flags: no checkbox on the filing -> no plan key at all", "plan_10b5_1" not in rows[0],
          str(rows[0].get("plan_10b5_1")))

    flagged = FORM4.replace(b"<issuer>", b"<aff10b5One>1</aff10b5One>\n  <issuer>", 1) \
                   .replace(b"<isOfficer>1</isOfficer>",
                            b"<isOfficer>1</isOfficer>\n      <isTenPercentOwner>true</isTenPercentOwner>", 1)
    rows2 = so.parse_form4(flagged, "u")
    check("flags: 10% owner read from the relationship block", rows2[0]["ten_percent_owner"] is True)
    check("flags: 10% owner appears in roles too", "10% owner" in rows2[0]["roles"], str(rows2[0]["roles"]))
    check("flags: plan checkbox read as True on every row", all(r.get("plan_10b5_1") is True for r in rows2))
    unflagged = FORM4.replace(b"<issuer>", b"<aff10b5One>0</aff10b5One>\n  <issuer>", 1)
    rows3 = so.parse_form4(unflagged, "u")
    check("flags: an unticked checkbox is False, which is not the same as absent",
          rows3[0].get("plan_10b5_1") is False, str(rows3[0].get("plan_10b5_1")))


def test_open_market_flag_separates_decisions_from_mechanics():
    rows = so.parse_form4(FORM4, "u")
    by_code = {r["code"]: r for r in rows}
    check("open_market: P is a decision", by_code["P"]["open_market"] is True)
    check("open_market: A grant is not", by_code["A"]["open_market"] is False)
    check("open_market: M exercise is not", by_code["M"]["open_market"] is False)
    check("derivative flag set on the option row", by_code["M"]["derivative"] is True)
    check("derivative flag clear on common stock", by_code["P"]["derivative"] is False)


def test_both_edgar_spellings_of_schedule_13d():
    # The live bug: GameStop's index carries all four at once.
    check("form: SC 13D/A canonical", so._norm_form("SC 13D/A") == "SC 13D/A")
    check("form: SCHEDULE 13D/A normalises",
          so._norm_form("SCHEDULE 13D/A") == "SC 13D/A", so._norm_form("SCHEDULE 13D/A"))
    check("form: SCHEDULE 13G normalises", so._norm_form("SCHEDULE 13G") == "SC 13G")
    check("form: lowercase input", so._norm_form("schedule 13d") == "SC 13D")
    check("form: Form 4 untouched", so._norm_form("4") == "4")
    check("form: unrelated form untouched", so._norm_form("10-K") == "10-K")


def test_raw_xml_url_strips_the_xsl_wrapper():
    u = so._raw_xml_url("0000320193", "0001140361-26-032884", "xslF345X03/form4.xml")
    check("url: xsl prefix stripped", u.endswith("/form4.xml") and "xsl" not in u, str(u))
    check("url: accession dashes removed", "000114036126032884" in u, str(u))
    check("url: cik not zero-padded in archive path", "/data/320193/" in u, str(u))
    plain = so._raw_xml_url("320193", "0001-26-1", "wf-form4_1.xml")
    check("url: already-raw doc passes through", plain.endswith("wf-form4_1.xml"))
    check("url: non-xml doc refused",
          so._raw_xml_url("1", "0001-26-1", "primary_doc.htm") is None)


def _om(who, day, code="S"):
    return {"insider": who, "date": day, "code": code, "open_market": code in ("P", "S"),
            "derivative": False}


def test_classification_declines_without_enough_history():
    # One year of trades cannot support a same-month-every-year test.
    tx = [_om("Solo Trader", "2026-01-05"), _om("Solo Trader", "2026-06-05")]
    got = {e["insider"]: e for e in so.classify_insiders(tx)}["Solo Trader"]
    check("classify: unclassified on short history",
          got["pattern"] == "unclassified", got["pattern"])
    check("classify: says why", "year" in got.get("reason", ""), got.get("reason", ""))


def test_routine_is_the_same_month_three_years_running():
    tx = [_om("Board Member", d) for d in ("2024-07-12", "2025-07-13", "2026-07-14", "2026-02-01")]
    got = {e["insider"]: e for e in so.classify_insiders(tx)}["Board Member"]
    check("classify: routine", got["pattern"] == "routine", got["pattern"])
    check("classify: names the month", got.get("routine_month") == 7,
          str(got.get("routine_month")))
    # The same month in three years that are not in a row is not the rule.
    gap = [_om("Gappy", d) for d in ("2022-07-12", "2024-07-13", "2026-07-14")]
    got = {e["insider"]: e for e in so.classify_insiders(gap)}["Gappy"]
    check("classify: three years with gaps is not routine", got["pattern"] == "unclassified",
          got["pattern"])


def test_opportunistic_is_scattered_across_consecutive_years():
    tx = [_om("Scattered", d) for d in ("2024-11-02", "2025-03-27", "2026-04-02")]
    got = {e["insider"]: e for e in so.classify_insiders(tx)}["Scattered"]
    check("classify: opportunistic", got["pattern"] == "opportunistic", got["pattern"])
    # With older filings unread, the absence of a pattern proves nothing.
    got = {e["insider"]: e for e in so.classify_insiders(tx, complete=False)}["Scattered"]
    check("classify: no verdict from a partial history", got["pattern"] == "unclassified",
          got["pattern"])
    check("classify: partial history says so", "not read" in got.get("reason", ""))


def test_grants_never_make_an_insider_routine():
    """Found by looking at the screen: a director's September grants at ANOTHER
    company labelled his open-market purchases here "routine, September"."""
    tx = [_om("Granted", d, "A") for d in ("2024-09-15", "2025-09-15", "2026-09-15")]
    tx.append(_om("Granted", "2026-04-10", "P"))
    got = {e["insider"]: e for e in so.classify_insiders(tx)}["Granted"]
    check("classify: grants are not trades", got["pattern"] == "unclassified", got["pattern"])
    check("classify: counts only the open-market trade", got["trades"] == 1, str(got["trades"]))
    only_grants = [_om("Paid", "2026-09-15", "A")]
    got = {e["insider"]: e for e in so.classify_insiders(only_grants)}["Paid"]
    check("classify: an insider with no trades still gets a row",
          got["pattern"] == "unclassified" and "no open-market" in got["reason"])


FORM144 = b"""<?xml version="1.0" encoding="UTF-8"?>
<edgarSubmission xmlns="http://www.sec.gov/edgar/ownership" xmlns:ns2="http://www.sec.gov/edgar/common">
  <headerData><submissionType>144</submissionType></headerData>
  <formData>
    <issuerInfo>
      <issuerCik>0000320193</issuerCik>
      <issuerName>Example Inc.</issuerName>
      <nameOfPersonForWhoseAccountTheSecuritiesAreToBeSold>PAT EXAMPLE</nameOfPersonForWhoseAccountTheSecuritiesAreToBeSold>
      <relationshipsToIssuer><relationshipToIssuer>Officer</relationshipToIssuer></relationshipsToIssuer>
    </issuerInfo>
    <securitiesInformation>
      <securitiesClassTitle>Common</securitiesClassTitle>
      <noOfUnitsSold>22564</noOfUnitsSold>
      <aggregateMarketValue>7717113.64</aggregateMarketValue>
      <approxSaleDate>12/22/2026</approxSaleDate>
    </securitiesInformation>
    <securitiesToBeSold>
      <natureOfAcquisitionTransaction>Restricted Stock Units</natureOfAcquisitionTransaction>
    </securitiesToBeSold>
    <securitiesSoldInPast3Months>
      <saleDate>12/15/2026</saleDate><amountOfSecuritiesSold>2398</amountOfSecuritiesSold>
      <grossProceeds>797143.16</grossProceeds>
    </securitiesSoldInPast3Months>
    <securitiesSoldInPast3Months>
      <saleDate>12/08/2026</saleDate><amountOfSecuritiesSold>2398</amountOfSecuritiesSold>
      <grossProceeds>840187.26</grossProceeds>
    </securitiesSoldInPast3Months>
    <noticeSignature>
      <noticeDate>12/22/2026</noticeDate>
      <planAdoptionDates><planAdoptionDate>05/05/2026</planAdoptionDate></planAdoptionDates>
    </noticeSignature>
  </formData>
</edgarSubmission>"""


def test_form144_reads_what_the_notice_states():
    rows = so.parse_form144(FORM144, "https://example.test/144.xml")
    check("144: one notice", len(rows) == 1, str(len(rows)))
    n = rows[0]
    check("144: who", n["person"] == "PAT EXAMPLE" and n["relationships"] == ["Officer"], str(n))
    check("144: how much", n["shares"] == 22564 and abs(n["value"] - 7717113.64) < 0.01)
    check("144: dates are ISO", n["approx_sale_date"] == "2026-12-22" and n["plan_adopted"] == "2026-05-05")
    check("144: how the shares were acquired", n["acquired_as"] == ["Restricted Stock Units"])
    check("144: sales of the last three months are summed",
          n["sold_past_3m_shares"] == 4796 and abs(n["sold_past_3m_value"] - 1637330.42) < 0.01)
    check("144: the document it was read from", n["source_url"].endswith("144.xml"))


def test_form144_with_several_blocks_is_their_sum():
    block = (b"<securitiesInformation><securitiesClassTitle>Common</securitiesClassTitle>"
             b"<noOfUnitsSold>40000</noOfUnitsSold><aggregateMarketValue>1000000</aggregateMarketValue>"
             b"<approxSaleDate>12/20/2026</approxSaleDate></securitiesInformation>")
    two = FORM144.replace(b"<securitiesToBeSold>", block + b"<securitiesToBeSold>")
    n = so.parse_form144(two, "u")[0]
    check("144: shares summed over the blocks", n["shares"] == 62564, str(n.get("shares")))
    check("144: value summed over the blocks", abs(n["value"] - 8717113.64) < 0.01)
    check("144: the earliest sale date", n["approx_sale_date"] == "2026-12-20")
    partial = two.replace(b"<noOfUnitsSold>40000</noOfUnitsSold>", b"")
    check("144: no total when a block has no figure", "shares" not in so.parse_form144(partial, "u")[0])


def test_an_amended_filing_replaces_the_rows_it_restates():
    """A $2M buy refiled as a 4/A read as $4M in two trades."""
    def row(form, filed, day="2026-04-10", code="P", shares=1000):
        return {"insider": "Ada", "insider_cik": "1", "date": day, "code": code, "derivative": False,
                "security": "Common Stock", "shares": shares, "form": form, "filed_date": filed}
    rows = [row("4", "2026-04-12"), row("4/A", "2026-04-20", shares=1100),
            row("4", "2026-04-12", day="2026-04-11"),      # not restated: stays
            row("4", "2026-05-01")]                        # filed after the amendment: stays
    kept = so._drop_restated(rows)
    check("amendment: the restated original is dropped", len(kept) == 3, str(len(kept)))
    check("amendment: the amended figure is the one kept",
          sorted(r["shares"] for r in kept if r["date"] == "2026-04-10") == [1000, 1100]
          and any(r["form"] == "4/A" for r in kept))
    check("amendment: nothing changes without one", len(so._drop_restated(rows[2:])) == 2)


def test_an_amendment_restates_one_row_each_not_every_row_like_it():
    def row(form, filed, shares, acc, day="2026-04-10", **more):
        return {"insider": "Ada", "insider_cik": "1", "date": day, "code": "S", "derivative": False,
                "security": "Common Stock", "shares": shares, "form": form, "filed_date": filed,
                "accession": acc, **more}
    lots = [row("4", "2026-04-12", n, "a1") for n in (1000, 2000, 3000)]
    kept = so._drop_restated(lots + [row("4/A", "2026-04-20", 2500, "a2")])
    check("amendment: one lot of three corrected leaves three lots",
          sorted(r["shares"] for r in kept) == [1000, 2500, 3000], str(sorted(r["shares"] for r in kept)))
    twice = so._drop_restated([row("4", "2026-04-12", 1000, "a1"), row("4/A", "2026-04-20", 1100, "a2"),
                               row("4/A", "2026-04-25", 1200, "a3")])
    check("amendment: a second amendment replaces the first",
          [r["shares"] for r in twice] == [1200], str([r["shares"] for r in twice]))
    moved = so._drop_restated([row("4", "2026-04-12", 1000, "a1"),
                               row("4/A", "2026-04-20", 1000, "a2", day="2026-04-09",
                                   original_filed="2026-04-12")])
    check("amendment: a corrected date still replaces its original",
          [(r["date"], r["form"]) for r in moved] == [("2026-04-09", "4/A")], str(moved))
    added = so._drop_restated([row("4", "2026-04-12", 1000, "a1"),
                               row("4/A", "2026-04-20", 1000, "a2", original_filed="2026-04-12"),
                               row("4/A", "2026-04-20", 700, "a2", day="2026-04-11",
                                   original_filed="2026-04-12")])
    only_adds = so._drop_restated([row("4", "2026-04-12", 1000, "a1"),
                                   row("4/A", "2026-04-20", 700, "a2", day="2026-04-11",
                                       original_filed="2026-04-12")])
    check("amendment: one that only adds a trade takes none out",
          sorted(r["shares"] for r in only_adds) == [700, 1000], str(only_adds))
    merged = so._drop_restated([row("4", "2026-04-12", 1000, "a1") for _ in range(3)]
                               + [row("4/A", "2026-04-20", 3000, "a2", original_filed="2026-04-12")])
    check("amendment: three lots refiled as one row are one sale",
          [r["shares"] for r in merged] == [3000], str([r["shares"] for r in merged]))
    check("amendment: a row it adds is kept beside the one it restates",
          sorted(r["shares"] for r in added) == [700, 1000] and all(r["form"] == "4/A" for r in added),
          str(added))


def test_a_refusal_stops_the_reading_and_a_missing_filing_is_final():
    import tempfile
    real_get, real_dir = sec_http.get, os.environ.get("FINTERM_DATA_DIR")
    asked = []

    class Resp:
        content = b"<ownershipDocument/>"

    with tempfile.TemporaryDirectory() as d:
        os.environ["FINTERM_DATA_DIR"] = d
        try:
            filings = [{"accession": f"0001-26-{n:02d}", "primary_doc": "f.xml", "filed_date": f"2026-01-{n:02d}"}
                       for n in range(1, 41)]

            def refuse(url, *a, **k):
                asked.append(url)
                return None, 403
            sec_http.get = refuse
            got, unparsed, left, failed = so._read_filings("1", filings, "form4", 1, lambda c, u: [], 40, 60.0)
            check("refusal: the reading stops instead of asking for every filing",
                  len(asked) <= so.READERS * 2 and len(left) == 40, str((len(asked), len(left))))
            check("refusal: the newest unread comes first", left[0]["filed_date"] == "2026-01-40"[:10] or
                  left[0]["filed_date"] >= left[-1]["filed_date"])

            asked.clear()
            sec_http.get = lambda url, *a, **k: (asked.append(url), (None, 404))[1]
            from datetime import date as _date
            fresh = [{"accession": "0001-26-99", "primary_doc": "f.xml", "filed_date": _date.today().isoformat()}]
            so._read_filings("1", fresh, "form4", 1, lambda c, u: [], 5, 60.0)
            _, _, left, failed = so._read_filings("1", fresh, "form4", 1, lambda c, u: [], 5, 60.0)
            check("missing: a filing of today that is not there yet is asked for again",
                  len(asked) == 2 and len(left) == 1, str((len(asked), len(left))))
            asked.clear()
            one = filings[:1]
            so._read_filings("1", one, "form4", 1, lambda c, u: [], 5, 60.0)
            _, unparsed, left, failed = so._read_filings("1", one, "form4", 1, lambda c, u: [], 5, 60.0)
            check("missing: a 404 is asked for once and is not unread", len(asked) == 1 and not left and not failed,
                  str((len(asked), len(left), failed)))

            sec_http.get = lambda url, *a, **k: (Resp(), 200)
            empty = [{"accession": "0001-26-90", "primary_doc": "f.xml"}]
            got, unparsed, left, failed = so._read_filings("1", empty, "form4", 1, lambda c, u: [], 5, 60.0)
            check("holdings-only: a filing with no trades is read, not unreadable",
                  (got, unparsed, left, failed) == ([], 0, [], 0), str((got, unparsed, left, failed)))
        finally:
            sec_http.get = real_get
            if real_dir is None:
                os.environ.pop("FINTERM_DATA_DIR", None)
            else:
                os.environ["FINTERM_DATA_DIR"] = real_dir


def test_a_damaged_store_is_replaced():
    import tempfile
    real_dir = os.environ.get("FINTERM_DATA_DIR")
    with tempfile.TemporaryDirectory() as d:
        os.environ["FINTERM_DATA_DIR"] = d
        try:
            con = so._filing_store()
            path = con.execute("PRAGMA database_list").fetchone()[2]
            con.close()
            for ext in ("-wal", "-shm"):
                if os.path.exists(path + ext):
                    os.remove(path + ext)
            with open(path, "wb") as f:
                f.write(b"this is not a database" * 200)
            con = so._filing_store()
            check("store: a damaged file is replaced by a working one", con is not None)
            if con is not None:
                so._store(con, "x", "form4", 1, [{"a": 1}])
                check("store: and it keeps what is put in it", so._stored(con, "x", "form4", 1) == [{"a": 1}])
                con.close()
        finally:
            if real_dir is None:
                os.environ.pop("FINTERM_DATA_DIR", None)
            else:
                os.environ["FINTERM_DATA_DIR"] = real_dir


def test_form4_flags_and_dates_as_filers_write_them():
    check("form4: TRUE is true",
          "Director" in so.parse_form4(FORM4.replace(b"<isDirector>1</isDirector>",
                                                     b"<isDirector>TRUE</isDirector>"), "u")[0]["roles"])
    first = so.parse_form4(FORM4, "u")[0]["date"].encode()
    rows = so.parse_form4(FORM4.replace(first, first + b"-05:00"), "u")
    check("form4: a date with a zone is the day", bool(rows) and all(len(r["date"]) == 10 for r in rows),
          str([r["date"] for r in rows][:2]))


def test_classification_waits_for_filings_that_failed_to_download():
    tx = [_om("Scattered", d) for d in ("2024-11-02", "2025-03-27", "2026-04-02")]
    got = {e["insider"]: e for e in so.classify_insiders(tx, complete=False)}["Scattered"]
    check("classify: a failed download is an incomplete history", got["pattern"] == "unclassified")


def test_a_refused_older_index_page_is_an_error_when_strict():
    real_subs, real_get = so._submissions, sec_http.get
    so._submissions = lambda cik: {"filings": {"recent": {}, "files": [
        {"name": "CIK1-submissions-001.json", "filingTo": "2099-01-01"}]}}
    sec_http.get = lambda url, *a, **k: (None, 403)
    try:
        lenient = so.recent_filings("1", ["4"], "2000-01-01")
        try:
            so.recent_filings("1", ["4"], "2000-01-01", strict=True)
            raised = False
        except so.IndexUnavailable:
            raised = True
    finally:
        so._submissions, sec_http.get = real_subs, real_get
    check("index: a refused older page fails a strict read", raised)
    check("index: lenient callers carry on", lenient == [])


def test_form144_absent_fields_stay_absent():
    bare = FORM144.replace(b"<noOfUnitsSold>22564</noOfUnitsSold>", b"")
    bare = bare.replace(b"<planAdoptionDates><planAdoptionDate>05/05/2026</planAdoptionDate></planAdoptionDates>", b"")
    bare = bare[:bare.index(b"<securitiesSoldInPast3Months>")] + bare[bare.index(b"<noticeSignature>"):]
    n = so.parse_form144(bare, "u")[0]
    check("144: no share count is not zero shares", "shares" not in n, str(n))
    check("144: no plan is not a plan", "plan_adopted" not in n)
    check("144: nothing sold is not reported as 0 sold", "sold_past_3m_shares" not in n)
    check("144: malformed is nothing, not a raise", so.parse_form144(b"<edgarSubmission><formData>", "u") == [])
    check("144: the rendered path is unwrapped",
          so._raw_xml_url("320193", "0001-26-1", "xsl144X01/primary_doc.xml").endswith("/primary_doc.xml"))


def test_a_filing_is_fetched_once_and_the_rest_is_counted():
    """max_filings bounds what one call FETCHES. What an earlier call read is
    free, so a busy issuer's window fills in over successive loads instead of
    stopping at the same 80 filings forever."""
    import sqlite3
    con = sqlite3.connect(":memory:")
    con.execute("CREATE TABLE doc (accession TEXT, kind TEXT, version INTEGER, rows TEXT, "
                "PRIMARY KEY (accession, kind))")

    class Keep:  # the store outlives each call; the real one is a file
        def __getattr__(self, name):
            return (lambda: None) if name == "close" else getattr(con, name)

    fetched = []

    class Resp:
        content = b"<ownershipDocument/>"

    def get(url, *a, **k):
        fetched.append(url)
        return Resp(), 200

    real_store, real_get = so._filing_store, sec_http.get
    so._filing_store, sec_http.get = (lambda: Keep()), get
    try:
        filings = [{"accession": f"0001-26-{i}", "primary_doc": "f.xml"} for i in range(5)]
        parse = lambda content, url: [{"n": url}]
        got, unparsed, left, failed = so._read_filings("1", filings, "form4", 1, parse, 3, 60.0)
        check("store: first call reads up to the cap", (len(got), unparsed, len(left)) == (3, 0, 2),
              str((len(got), unparsed, len(left))))
        got, unparsed, left, failed = so._read_filings("1", filings, "form4", 1, parse, 3, 60.0)
        check("store: second call reaches the rest", (len(got), len(left)) == (5, 0), str((len(got), len(left))))
        check("store: nothing was fetched twice", len(fetched) == 5 and len(set(fetched)) == 5,
              str(len(fetched)))
        got, _, left, _ = so._read_filings("1", filings, "form4", 2, parse, 1, 60.0)
        check("store: a new parser version reads again", (len(got), len(left)) == (1, 4), str((len(got), len(left))))
        sec_http.get = lambda url, *a, **k: (None, 403)
        more = [{"accession": "0001-26-99", "primary_doc": "f.xml"}]
        got, unparsed, left, failed = so._read_filings("1", more, "form4", 1, parse, 3, 60.0)
        sec_http.get = get
        again, _, _, _ = so._read_filings("1", more, "form4", 1, parse, 3, 60.0)
        check("store: a refusal is not kept as the filing, and is still to read",
              len(left) == 1 and failed == 1 and len(again) == 1, str((len(left), failed, len(again))))
        # A download cut short is not the filing either.
        Resp.content = b"<ownershipDocument><broken"
        cut = [{"accession": "0001-26-77", "primary_doc": "f.xml"}]
        got, unparsed, left, failed = so._read_filings("1", cut, "form4", 1, lambda c, u: [], 3, 60.0)
        Resp.content = b"<ownershipDocument/>"
        again, _, _, _ = so._read_filings("1", cut, "form4", 1, parse, 3, 60.0)
        check("store: a broken body is read again, not kept as empty",
              failed == 1 and len(again) == 1, str((failed, len(again))))
    finally:
        so._filing_store, sec_http.get = real_store, real_get


def test_clusters_need_two_distinct_insiders_buying():
    same_person = [
        {"insider": "A", "code": "P", "date": "2026-05-01", "value": 10.0},
        {"insider": "A", "code": "P", "date": "2026-05-08", "value": 10.0},
    ]
    check("cluster: one person twice is not a cluster",
          so.find_clusters(same_person) == [], str(so.find_clusters(same_person)))

    two_people = [
        {"insider": "A", "code": "P", "date": "2026-05-01", "value": 10.0},
        {"insider": "B", "code": "P", "date": "2026-05-08", "value": 25.0},
    ]
    got = so.find_clusters(two_people)
    check("cluster: two people inside the window", len(got) == 1, str(got))
    if got:
        check("cluster: both named", got[0]["insiders"] == ["A", "B"])
        check("cluster: value summed", got[0]["total_value"] == 35.0)


def test_clusters_ignore_grants_and_distant_dates():
    grants = [
        {"insider": "A", "code": "A", "date": "2026-05-01", "value": 10.0},
        {"insider": "B", "code": "A", "date": "2026-05-02", "value": 10.0},
    ]
    check("cluster: simultaneous grants are a calendar artifact, not a cluster",
          so.find_clusters(grants) == [], str(so.find_clusters(grants)))

    far_apart = [
        {"insider": "A", "code": "P", "date": "2026-01-01", "value": 10.0},
        {"insider": "B", "code": "P", "date": "2026-04-01", "value": 10.0},
    ]
    check("cluster: outside the 30-day window",
          so.find_clusters(far_apart) == [], str(so.find_clusters(far_apart)))


def test_malformed_xml_yields_nothing_rather_than_raising():
    check("robust: garbage in, empty out", so.parse_form4(b"<not xml", "u") == [])
    check("robust: empty document", so.parse_form4(b"<ownershipDocument/>", "u") == [])


def main():
    tests = [v for k, v in sorted(globals().items()) if k.startswith("test_")]
    for t in tests:
        try:
            t()
        except Exception:
            import traceback
            print(f"ERROR: {t.__name__}")
            traceback.print_exc()
            FAILURES.append(t.__name__)
    print()
    if FAILURES:
        print(f"{len(FAILURES)} failure(s): {', '.join(FAILURES)}")
        return 1
    print("all Form 4 / ownership parsing tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
