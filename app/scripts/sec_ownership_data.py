#!/usr/bin/env python3
"""
SEC ownership data — Form 4 insider transactions and 5% beneficial-owner stakes.

Powers the OWNERSHIP screen. Everything here comes from EDGAR: public, free, no
API key. EDGAR asks for a descriptive User-Agent and <=10 req/s shared across it.

WHY THIS SCRIPT EXISTS
    sec_data.py (since deleted) had get_insider_trading() and get_institutional_ownership(),
    but both were placeholders that returned FABRICATED rows — a hardcoded
    transaction_type of "P", zeroed prices, and the literal string
    "Extracted from filing" for every name — while reporting success: True.
    Anything consuming them (including the AI chat, which can run any script via
    run_python_script) was being handed invented data that looked real. This
    script does the parse for real; the stubs now delegate here.

WHAT IS AND IS NOT COMPUTED
    Nothing is inferred that the filing does not state. Where a value is absent
    from the XML it is omitted from the payload rather than defaulted, so the UI
    renders a placeholder instead of a confident zero. The routine/opportunistic
    classification is only emitted when there is enough filing history to
    support it; otherwise the insider is reported as "unclassified" and the
    caller is told why.

ACTIONS
    insiders   {"symbol", "months"?, "max_filings"?}  Form 4 transactions
    proposed   {"symbol", "months"?}                  Form 144 notices of proposed sale
    stakes     {"symbol", "months"?}                  SC 13D / 13G filings
    all        {"symbol", "months"?, "max_filings"?,  all three, one round trip
                "history_months"?, "proposed_months"?}

A FILING IS READ ONCE
    A filed Form 4 or Form 144 never changes, so each one is parsed once and
    kept by accession number (form4_filings.sqlite). max_filings and the time
    budget bound what is FETCHED in one call, not what is returned: a busy
    issuer's first load reads the newest filings and says how many it left,
    and each later load reaches further back until the window is whole.
"""

import json
import re
import sqlite3
import sys
import time
from collections import defaultdict
from datetime import date, datetime, timedelta
from xml.etree import ElementTree
import sec_http  # the one SEC client: contact identity, shared pacing, 404 vs refusal

# Form 4 transaction codes. Only P and S are open-market decisions; the rest are
# compensation mechanics or administrative. Splitting them is the whole point —
# a grant vesting is not a director choosing to buy.
OPEN_MARKET = {"P", "S"}
CODE_LABEL = {
    "P": "Purchase", "S": "Sale", "A": "Grant/Award", "D": "Disposition to issuer",
    "F": "Tax withholding", "M": "Option exercise", "G": "Gift",
    "C": "Conversion", "E": "Short expiration", "H": "Long expiration",
    "I": "Discretionary", "J": "Other", "K": "Equity swap", "L": "Small acquisition",
    "U": "Tender", "V": "Early report", "W": "Will/descent", "X": "In-the-money exercise",
    "Z": "Voting trust",
}

# Cohen/Malloy/Pomorski separate insiders who trade the same calendar month every
# year ("routine") from everyone else ("opportunistic"), and find the predictive
# content sits with the latter. Their threshold is 3 consecutive years of a trade
# in the same month.
ROUTINE_MIN_YEARS = 3
# Bumped when a parser's output changes shape, so rows kept from the old one
# are read again instead of served.
FORM4_PARSER = 1
FORM144_PARSER = 1
# Wall-clock ceilings on what one call fetches. The caller's own timeout is
# 180 s for Form 4, Form 144 and the stakes together.
FORM4_BUDGET_S = 85.0
FORM144_BUDGET_S = 20.0
FORM144_MAX_FETCH = 30
# A cluster is >=2 distinct insiders buying on the open market inside this window.
CLUSTER_WINDOW_DAYS = 30
CLUSTER_MIN_INSIDERS = 2


def _pad_cik(cik):
    return str(cik).lstrip("0").zfill(10)


def _norm_form(form):
    """Canonical form name.

    EDGAR carries the beneficial-ownership schedules under two spellings in the
    same submissions index: the historical "SC 13D/A" and the "SCHEDULE 13D/A"
    that the post-2024 structured filings use. GameStop's index has all four
    variants at once. Matching only one spelling silently drops the newer
    filings, which reads as "no activist stakes" on an issuer that has several.
    """
    f = (form or "").upper().strip()
    if f.startswith("SCHEDULE "):
        return "SC " + f[len("SCHEDULE "):]
    return f


def _directory_row(symbol):
    """SEC's directory row for a ticker (sec_directory — the app's one copy),
    or None when EDGAR does not list it. A directory SEC will not serve raises
    sec_directory.Unavailable: a refusal is not "not a registrant"."""
    import sec_directory
    return sec_directory.lookup(str(symbol))


def cik_for_symbol(symbol):
    """Resolve a ticker to a zero-padded CIK, or None when EDGAR does not list it."""
    row = _directory_row(symbol)
    return _pad_cik(row["cik"]) if row else None


def company_name_for_symbol(symbol):
    row = _directory_row(symbol)
    return row["title"] if row else ""


def _company_name_or_blank(symbol):
    # The name is decoration on an answer already in hand: the directory
    # having been readable a moment ago, a refusal now just leaves it blank.
    try:
        return company_name_for_symbol(symbol)
    except Exception:
        return ""


def _submissions(cik):
    r, _ = sec_http.get(f"https://data.sec.gov/submissions/CIK{_pad_cik(cik)}.json")
    if r is None:
        return None
    try:
        return r.json()
    except Exception:
        return None


class IndexUnavailable(Exception):
    """EDGAR did not return a filer's submissions index."""


def recent_filings(cik, forms, since_date, strict=False):
    """Filings of the given form types filed on/after since_date.

    With `strict`, an index EDGAR would not serve raises IndexUnavailable
    instead of reading as an empty one. The per-stock fetchers ask for that:
    "we could not read the index" answered as [] reaches the screen as "no
    Form 4 filings in the last 24 months" — a statement about the company
    made out of a refused request.

    The submissions endpoint splits history: `filings.recent` holds roughly the
    last year or 1000 filings, and older ones live in separate files listed
    under `filings.files`. An issuer with heavy Form 4 traffic can push a year
    of history out of `recent`, so the overflow files are pulled too whenever
    their advertised date range still overlaps the window asked for.
    """
    subs = _submissions(cik)
    if not subs:
        if strict:
            raise IndexUnavailable("EDGAR did not return the filing index — try again shortly")
        return []
    wanted = {_norm_form(f) for f in forms}
    out = []

    def harvest(block):
        acc = block.get("accessionNumber") or []
        frm = block.get("form") or []
        fdt = block.get("filingDate") or []
        pdoc = block.get("primaryDocument") or []
        rdt = block.get("reportDate") or []
        for i in range(len(acc)):
            form = _norm_form(frm[i] if i < len(frm) else "")
            if form not in wanted:
                continue
            filed = fdt[i] if i < len(fdt) else ""
            if filed < since_date:
                continue
            out.append({
                "accession": acc[i],
                "form": form,
                "filed_date": filed,
                "report_date": rdt[i] if i < len(rdt) else "",
                "primary_doc": pdoc[i] if i < len(pdoc) else "",
            })

    harvest((subs.get("filings") or {}).get("recent") or {})
    for extra in ((subs.get("filings") or {}).get("files") or []):
        # Each entry advertises the range it covers; skip files that end before
        # the window opens rather than downloading them to find out.
        if (extra.get("filingTo") or "9999-99-99") < since_date:
            continue
        name = extra.get("name")
        if not name:
            continue
        r, _ = sec_http.get(f"https://data.sec.gov/submissions/{name}")
        try:
            if r is None:
                raise ValueError("refused")
            harvest(r.json())
        except Exception:
            # An older page of the index that overlaps the window and could
            # not be read: under strict that is a failed read, not a filer
            # with fewer filings.
            if strict:
                raise IndexUnavailable("EDGAR did not return the older filing index — try again shortly")
            continue
    return out


def _raw_xml_url(cik, accession, primary_doc):
    """URL of the machine-readable Form 4 XML.

    primaryDocument is often the XSL-rendered path ("xslF345X03/wf-form4_1.xml");
    the raw XML sits beside it with that prefix stripped.
    """
    acc = accession.replace("-", "")
    doc = re.sub(r"^xsl(F345|144)X\d+/", "", primary_doc or "")
    if not doc.lower().endswith(".xml"):
        return None
    return f"https://www.sec.gov/Archives/edgar/data/{int(cik)}/{acc}/{doc}"


def _filing_store():
    """Parsed filings by accession. None when the store cannot be opened — the
    fetch then simply reads everything, as it did before there was a store."""
    try:
        from finterm_paths import market_data_path
        con = sqlite3.connect(market_data_path("form4_filings.sqlite"))
        con.execute("PRAGMA journal_mode=WAL")
        con.execute("PRAGMA busy_timeout=15000")
        con.execute("""CREATE TABLE IF NOT EXISTS doc (
            accession TEXT, kind TEXT, version INTEGER, rows TEXT,
            PRIMARY KEY (accession, kind))""")
        con.commit()
        return con
    except Exception:
        return None


def _stored(con, accession, kind, version):
    if con is None:
        return None
    try:
        row = con.execute("SELECT rows FROM doc WHERE accession=? AND kind=? AND version=?",
                          (accession, kind, version)).fetchone()
        return json.loads(row[0]) if row else None
    except Exception:
        return None


def _store(con, accession, kind, version, rows):
    if con is None:
        return
    try:
        con.execute("INSERT OR REPLACE INTO doc VALUES (?,?,?,?)",
                    (accession, kind, version, json.dumps(rows)))
        con.commit()
    except Exception:
        pass


def _read_filings(cik, filings, kind, version, parse, max_fetch, budget_s):
    """Parse each filing, newest first, from the store where it is there.

    Returns (parsed, unparsed, left, failed): `parsed` is [(filing, rows)],
    `unparsed` counts filings with nothing to read (no XML document, a refused
    request, a broken body), `left` lists the ones not reached because the
    fetch count or the clock ran out — the oldest, and the next call starts
    where this stopped — and `failed` counts the part of `unparsed` that was a
    refusal or a broken download: filings that exist, were not read, and will
    be tried again. Whoever needs the whole history must check it is zero.
    """
    con = _filing_store()
    parsed, unparsed, left, fetched, failed = [], 0, [], 0, 0
    started = time.monotonic()
    try:
        for f in filings:
            rows = _stored(con, f["accession"], kind, version)
            if rows is None:
                if fetched >= int(max_fetch) or time.monotonic() - started > budget_s:
                    left.append(f)
                    continue
                url = _raw_xml_url(cik, f["accession"], f["primary_doc"])
                if not url:
                    unparsed += 1
                    continue
                fetched += 1
                r, _ = sec_http.get(url)
                if r is None:
                    unparsed += 1  # not stored: a refusal is not the filing's content
                    failed += 1
                    continue
                try:
                    ElementTree.fromstring(r.content)
                except ElementTree.ParseError:
                    # A download cut short parses to no rows. Kept, it would be
                    # served as "this filing has no trades" for good.
                    unparsed += 1
                    failed += 1
                    continue
                rows = parse(r.content, url)
                _store(con, f["accession"], kind, version, rows)
            if not rows:
                unparsed += 1
                continue
            parsed.append((f, rows))
    finally:
        if con is not None:
            con.close()
    return parsed, unparsed, left, failed


def _text(node, path):
    """Text of a child element, or None. Form 4 wraps most leaves in <value>."""
    if node is None:
        return None
    el = node.find(path)
    if el is None:
        return None
    val = el.find("value")
    target = val if val is not None else el
    return (target.text or "").strip() or None


def _num(node, path):
    t = _text(node, path)
    if t is None:
        return None
    try:
        return float(t.replace(",", ""))
    except ValueError:
        return None


def parse_form4(xml_bytes, source_url):
    """Parse one Form 4 into a list of transaction dicts.

    Absent fields are omitted, never defaulted. A price of 0 is a real filed
    value (a gift, a grant) and is preserved as 0; a price that is simply not
    reported is left out so the caller can tell the two apart.
    """
    try:
        root = ElementTree.fromstring(xml_bytes)
    except ElementTree.ParseError:
        return []

    issuer = root.find("issuer")
    issuer_cik = _text(issuer, "issuerCik") or ""
    issuer_name = _text(issuer, "issuerName") or ""
    issuer_symbol = _text(issuer, "issuerTradingSymbol") or ""

    # Document-level 10b5-1 flag (a checkbox mandatory since the 2023 form
    # revision). A trade under a written plan was decided months earlier, and
    # the literature's "routine vs opportunistic" split is a proxy for exactly
    # this. Absent on pre-2023 filings, which is a different fact from false —
    # so it is carried as None, not defaulted.
    plan_flag = None
    for node in root.iter("aff10b5One"):
        plan_flag = (node.text or "").strip().lower() in ("1", "true")
        break

    owners = []
    for ro in root.findall("reportingOwner"):
        name = _text(ro, "reportingOwnerId/rptOwnerName") or ""
        owner_cik = _text(ro, "reportingOwnerId/rptOwnerCik") or ""
        rel = ro.find("reportingOwnerRelationship")
        roles = []
        ten_pct = False
        if rel is not None:
            ten_pct = (_text(rel, "isTenPercentOwner") or "") in ("1", "true")
            if (_text(rel, "isDirector") or "") in ("1", "true"):
                roles.append("Director")
            if (_text(rel, "isOfficer") or "") in ("1", "true"):
                roles.append(_text(rel, "officerTitle") or "Officer")
            if (_text(rel, "isTenPercentOwner") or "") in ("1", "true"):
                roles.append("10% owner")
            if (_text(rel, "isOther") or "") in ("1", "true"):
                roles.append(_text(rel, "otherText") or "Other")
        owners.append({"name": name, "cik": owner_cik, "roles": roles, "ten_pct": ten_pct})

    owner_name = owners[0]["name"] if owners else ""
    owner_cik_first = owners[0]["cik"] if owners else ""
    owner_roles = owners[0]["roles"] if owners else []
    # A 10% owner is a holder, not an insider in the sense the evidence is
    # about: their purchase ranking inverts (Lakonishok & Lee), so the flag
    # travels with every row and the scoring layer excludes them.
    owner_ten_pct = any(o["ten_pct"] for o in owners)

    rows = []
    tables = [("nonDerivativeTable/nonDerivativeTransaction", False),
              ("derivativeTable/derivativeTransaction", True)]
    for path, is_deriv in tables:
        for tx in root.findall(path):
            coding = tx.find("transactionCoding")
            code = _text(coding, "transactionCode") if coding is not None else None
            amounts = tx.find("transactionAmounts")
            shares = _num(amounts, "transactionShares") if amounts is not None else None
            price = _num(amounts, "transactionPricePerShare") if amounts is not None else None
            ad = _text(amounts, "transactionAcquiredDisposedCode") if amounts is not None else None
            post = tx.find("postTransactionAmounts")
            held = _num(post, "sharesOwnedFollowingTransaction") if post is not None else None
            nature = tx.find("ownershipNature")
            direct = _text(nature, "directOrIndirectOwnership") if nature is not None else None

            row = {
                "insider": owner_name,
                "insider_cik": owner_cik_first,
                # Joint filings are common — a fund files alongside its GP or
                # managing member. Their names are carried for display, but
                # they are deliberately NOT counted as separate participants in
                # find_clusters: a fund and its managing member filing together
                # is ONE decision, and treating it as two would manufacture a
                # cluster out of a single filer.
                "co_filers": [o["name"] for o in owners[1:] if o["name"]],
                "roles": owner_roles,
                "issuer": issuer_name,
                "issuer_cik": issuer_cik,
                "symbol": issuer_symbol,
                "date": _text(tx, "transactionDate") or "",
                "code": code or "",
                "code_label": CODE_LABEL.get(code or "", code or ""),
                "security": _text(tx, "securityTitle") or "",
                "derivative": is_deriv,
                "open_market": (code or "") in OPEN_MARKET,
                "source_url": source_url,
                "ten_percent_owner": owner_ten_pct,
            }
            if plan_flag is not None:
                row["plan_10b5_1"] = plan_flag
            if shares is not None:
                row["shares"] = shares
            if price is not None:
                row["price"] = price
            if shares is not None and price is not None:
                row["value"] = shares * price
            if ad:
                row["direction"] = "acquired" if ad == "A" else "disposed"
            if held is not None:
                row["shares_held_after"] = held
            if direct:
                row["ownership"] = "direct" if direct == "D" else "indirect"
            if row["date"]:
                rows.append(row)
    return rows


def _consecutive_years(years):
    """The longest run of consecutive calendar years in a set."""
    best = run = 0
    last = None
    for y in sorted(years):
        run = run + 1 if last is not None and y == last + 1 else 1
        best = max(best, run)
        last = y
    return best


def classify_insiders(transactions, complete=True):
    """Split insiders into routine and opportunistic, or decline to.

    Read from the insider's OPEN-MARKET trades in THIS company's stock, and
    nothing else. It used to be read from every Form 4 the person had filed
    anywhere, which made it a statement about their filing calendar: a director
    whose grants at another company vest each September came out "routine,
    September" beside an open-market purchase here in April.

    Cohen, Malloy and Pomorski's rule: an insider with a trade in each of three
    consecutive years can be classified; one who traded in the same calendar
    month in all three is routine, the rest opportunistic. Anyone with less
    history is "unclassified" with the reason — for most insiders that is the
    honest answer, and in the paper it is two-thirds of all trades.

    `complete` is False when older filings in the window were not read yet;
    a pattern can still be FOUND in a partial history but its absence proves
    nothing, so only "routine" is emitted then.
    """
    names, by_insider = [], defaultdict(list)
    for t in transactions:
        name = t.get("insider")
        if not name:
            continue
        if name not in by_insider:
            names.append(name)
            by_insider[name]  # every insider gets an entry, traded or not
        if t.get("open_market") and not t.get("derivative") and t.get("date"):
            by_insider[name].append(t["date"])

    out = []
    for name in names:
        years = set()
        months = defaultdict(set)
        for d in by_insider[name]:
            try:
                y, m = int(d[0:4]), int(d[5:7])
            except (ValueError, IndexError):
                continue
            years.add(y)
            months[m].add(y)
        entry = {"insider": name, "trades": len(by_insider[name]),
                 "trades_in_window": len(by_insider[name]), "years_observed": len(years)}
        routine = [m for m, ys in months.items() if _consecutive_years(ys) >= ROUTINE_MIN_YEARS]
        if routine:
            entry["pattern"] = "routine"
            entry["routine_month"] = max(routine, key=lambda m: (len(months[m]), -m))
        elif not years:
            entry["pattern"] = "unclassified"
            entry["reason"] = "no open-market trades in this stock"
        elif not complete:
            entry["pattern"] = "unclassified"
            entry["reason"] = "older filings not read yet"
        elif _consecutive_years(years) < ROUTINE_MIN_YEARS:
            entry["pattern"] = "unclassified"
            entry["reason"] = (f"open-market trades in {len(years)} year(s), at most "
                               f"{_consecutive_years(years)} in a row; {ROUTINE_MIN_YEARS} in a row are needed")
        else:
            entry["pattern"] = "opportunistic"
        out.append(entry)
    out.sort(key=lambda e: (-e["trades"], e["insider"]))
    return out


def find_clusters(transactions):
    """Windows where >=2 distinct insiders bought on the open market.

    Only code P counts. A cluster of grants vesting in the same week is a
    calendar artifact, not several people independently deciding to buy.
    """
    buys = sorted(
        (t for t in transactions if t.get("code") == "P" and t.get("date")),
        key=lambda t: t["date"])
    clusters = []
    for i, anchor in enumerate(buys):
        try:
            start = datetime.strptime(anchor["date"], "%Y-%m-%d").date()
        except ValueError:
            continue
        members, value, seen = {}, 0.0, set()
        for t in buys[i:]:
            try:
                d = datetime.strptime(t["date"], "%Y-%m-%d").date()
            except ValueError:
                continue
            if (d - start).days > CLUSTER_WINDOW_DAYS:
                break
            members[t["insider"]] = True
            seen.add(t["date"])
            value += t.get("value") or 0.0
        if len(members) >= CLUSTER_MIN_INSIDERS:
            clusters.append({
                "start": anchor["date"],
                "end": max(seen),
                "insiders": sorted(members.keys()),
                "insider_count": len(members),
                "total_value": value,
            })
    # Collapse clusters describing the same episode. Comparing only against the
    # LAST kept entry is not enough: {A,B} -> {A,C} -> {A,B} inside overlapping
    # windows leaves the third standing, because it is not a subset of {A,C}.
    # Every retained cluster has to be considered.
    merged = []
    for c in clusters:
        dup = False
        for kept in merged:
            overlaps = c["start"] <= kept["end"] and kept["start"] <= c["end"]
            if overlaps and set(c["insiders"]) <= set(kept["insiders"]):
                dup = True
                break
        if not dup:
            merged.append(c)
    # Newest first. Callers that show "the" cluster mean the most recent one —
    # an Elevated finding pointing at a buy from ten months ago while a fresh
    # one goes unmentioned is worse than showing nothing.
    merged.sort(key=lambda c: c["start"], reverse=True)
    return merged


def _drop_restated(rows):
    """Leave out the rows a later Form 4/A restates.

    An amendment refiles the transaction it corrects. Both filings are in the
    index, so the same purchase arrived twice and was summed twice — a $2M buy
    read as $4M in two trades. A row from an original filing is dropped when an
    amendment filed on or after it carries a row for the same person, day,
    code and security; rows the amendment does not touch stay.
    """
    def key(r):
        return (r.get("insider_cik") or r.get("insider"), r.get("date"), r.get("code"),
                bool(r.get("derivative")), r.get("security"))

    restated = {}
    for r in rows:
        if str(r.get("form", "")).endswith("/A"):
            k = key(r)
            restated[k] = max(restated.get(k, ""), r.get("filed_date", ""))
    return [r for r in rows
            if str(r.get("form", "")).endswith("/A")
            or key(r) not in restated or r.get("filed_date", "") > restated[key(r)]]


def fetch_insiders(symbol, months=24, max_filings=80, cik=None, budget_s=FORM4_BUDGET_S,
                   history_months=None):
    """Form 4 transactions for one issuer over the trailing `months`.

    `history_months`, when longer, is how far back filings are read for the
    routine/opportunistic test, which needs three consecutive years of an
    insider's trades. Those older rows are classified and not returned: the
    table, the totals and every other reader of `transactions` keep the
    `months` they asked for.

    `cik` short-circuits the ticker lookup: a caller may pass a CIK and no
    symbol at all, and resolving "" to a CIK fails for a caller that already
    told us exactly which company it meant.
    """
    try:
        cik = _pad_cik(cik) if cik else cik_for_symbol(symbol)
    except Exception as e:  # sec_directory.Unavailable — SEC refused, ask again
        return {"error": str(e), "transient": True, "symbol": symbol}
    if not cik:
        return {"error": f"No EDGAR CIK for {symbol}", "symbol": symbol}

    since = (date.today() - timedelta(days=int(months * 30.44))).isoformat()
    reach = max(int(months), int(history_months or 0))
    since_history = (date.today() - timedelta(days=int(reach * 30.44))).isoformat()
    try:
        filings = recent_filings(cik, ["4", "4/A"], since_history, strict=True)
    except IndexUnavailable as e:
        return {"error": str(e), "transient": True, "symbol": symbol}
    filings.sort(key=lambda f: f.get("filed_date", ""), reverse=True)

    # The fetch is bounded, and says so — a silently truncated window reads as
    # a quiet period when it is actually a busy one. Filings already read on an
    # earlier call cost nothing, so the bound is on new reads only.
    total = sum(1 for f in filings if f.get("filed_date", "") >= since)
    read, unparsed, left, failed = _read_filings(cik, filings, "form4", FORM4_PARSER, parse_form4,
                                                 max_filings, budget_s)
    # Newest first, so what is left is the oldest: the window shown fills
    # before the older history that only the classification reads.
    truncated = sum(1 for f in left if f.get("filed_date", "") >= since)
    # The newest filing not read. A trade is filed after it is made, so every
    # trade dated after this is in hand; the screen warns only when the period
    # it shows starts before it.
    unread_from = max((f.get("filed_date", "") for f in left
                       if f.get("filed_date", "") >= since), default="")

    transactions, history = [], []
    # Rows dropped because this CIK filed them ABOUT someone else — reported
    # rather than silently discarded, since "Berkshire sold DaVita" is a real
    # filing a reader may have been looking for on the other company's page.
    filed_as_owner, other_issuers, parsed_for_issuer = 0, set(), 0
    for f, rows in read:
        # A CIK's submissions index carries every Form 4 the CIK is a PARTY to,
        # not only the ones where it is the issuer. A holding company that is a
        # 10% owner of other issuers files Form 4s about THEM, and those land
        # here looking like insider trades in this company at another company's
        # share price. Berkshire's 2026-08-04 filing is a DaVita sale at
        # $199.55; shown under BRK-B, whose own insiders were trading at $510,
        # it reads as bad data. It is good data about a different issuer.
        foreign = [row for row in rows
                   if row.get("issuer_cik") and _pad_cik(row["issuer_cik"]) != cik]
        if foreign:
            other_issuers.update(row.get("issuer", "") for row in foreign)
            filed_as_owner += len(foreign)
        rows = [dict(row) for row in rows
                if not row.get("issuer_cik") or _pad_cik(row["issuer_cik"]) == cik]
        if not rows:
            continue
        for row in rows:
            row["filed_date"] = f.get("filed_date", "")
            row["form"] = f.get("form", "4")
        history.extend(rows)
        if f.get("filed_date", "") < since:
            continue
        parsed_for_issuer += 1
        transactions.extend(rows)

    history = _drop_restated(history)
    transactions = _drop_restated(transactions)

    transactions.sort(key=lambda t: (t.get("date", ""), t.get("insider", "")), reverse=True)

    return {
        "symbol": str(symbol).upper(),
        "cik": cik,
        "company": _company_name_or_blank(symbol),
        "window_months": months,
        "since": since,
        "filings_found": total,
        # Filings that yielded at least one row FOR THIS ISSUER. A holding
        # company's Form 4s parse fine and belong to somebody else; counting
        # them as parsed put "60 filings, 60 parsed" over a near-empty table.
        "filings_parsed": parsed_for_issuer,
        "filings_truncated": truncated,
        "filings_unread_from": unread_from,
        "filings_unparsed": unparsed,
        # Form 4 rows this CIK filed about OTHER issuers, dropped from the
        # table above because they are not insider trades in this company.
        "rows_filed_as_owner": filed_as_owner,
        "other_issuers": sorted(x for x in other_issuers if x),
        "transactions": transactions,
        # Classified on the longer history, reported for the people in the
        # window: someone who last traded three years ago is not on the page.
        "insiders": [e for e in classify_insiders(history, complete=not left and failed == 0)
                     if e["insider"] in {t.get("insider") for t in transactions}],
        "history_months": reach,
        "history_filings_left": len(left) - truncated,
        "clusters": find_clusters(transactions),
    }


def _us_date(s):
    """Form 144 writes dates MM/DD/YYYY; everything else here is ISO."""
    try:
        return datetime.strptime((s or "").strip(), "%m/%d/%Y").date().isoformat()
    except ValueError:
        return ""


def parse_form144(xml_bytes, source_url):
    """A notice of proposed sale under Rule 144, as a one-element list.

    What the form states and no more: who means to sell, how much, about when.
    It is a notice, not a trade — the sale may be smaller, later, or not happen.
    For a US issuer the Form 4 follows within two business days; for a foreign
    private issuer, whose insiders file no Form 4 at all, this is the only
    insider selling EDGAR ever shows.
    """
    try:
        root = ElementTree.fromstring(xml_bytes)
    except ElementTree.ParseError:
        return []
    # The form's elements sit in a namespace; strip it so the paths read as the
    # form does.
    for el in root.iter():
        if isinstance(el.tag, str) and "}" in el.tag:
            el.tag = el.tag.split("}", 1)[1]
    form = root.find("formData")
    if form is None:
        return []
    issuer = form.find("issuerInfo")
    blocks = form.findall("securitiesInformation")
    person = _text(issuer, "nameOfPersonForWhoseAccountTheSecuritiesAreToBeSold") if issuer is not None else None
    if not person or not blocks:
        return []
    # One block per class of security or per broker; the notice is the sum.
    classes = []
    for b in blocks:
        c = _text(b, "securitiesClassTitle")
        if c and c not in classes:
            classes.append(c)
    row = {
        "person": person,
        "relationships": [r.text.strip() for r in issuer.findall("relationshipsToIssuer/relationshipToIssuer")
                          if r.text and r.text.strip()],
        "issuer_cik": _text(issuer, "issuerCik") or "",
        "security": ", ".join(classes),
        "source_url": source_url,
    }
    shares = [_num(b, "noOfUnitsSold") for b in blocks]
    values = [_num(b, "aggregateMarketValue") for b in blocks]
    # A total only when every block states the figure: a sum over the blocks
    # that happen to have one would be a smaller number passed off as the whole.
    if all(v is not None for v in shares):
        row["shares"] = sum(shares)
    if all(v is not None for v in values):
        row["value"] = sum(values)
    sales = sorted(d for d in (_us_date(_text(b, "approxSaleDate")) for b in blocks) if d)
    if sales:
        row["approx_sale_date"] = sales[0]
    # How the shares came to be held: "Restricted Stock Units" says the sale is
    # of pay, "Open Market Purchase" that it is of a position once bought.
    natures = []
    for held in form.findall("securitiesToBeSold"):
        n = _text(held, "natureOfAcquisitionTransaction")
        if n and n not in natures:
            natures.append(n)
    if natures:
        row["acquired_as"] = natures[:3]
    # Sales already made in the three months before the notice, as the form
    # reports them — the running total a single notice does not show.
    past = form.findall("securitiesSoldInPast3Months")
    sold = [_num(p, "amountOfSecuritiesSold") for p in past]
    proceeds = [_num(p, "grossProceeds") for p in past]
    if any(v is not None for v in sold):
        row["sold_past_3m_shares"] = sum(v for v in sold if v is not None)
    if any(v is not None for v in proceeds):
        row["sold_past_3m_value"] = sum(v for v in proceeds if v is not None)
    adopted = [_us_date(d.text) for d in form.findall("noticeSignature/planAdoptionDates/planAdoptionDate")]
    adopted = sorted(d for d in adopted if d)
    if adopted:
        row["plan_adopted"] = adopted[-1]
    return [row]


def fetch_proposed_sales(symbol, months=12, cik=None, max_fetch=FORM144_MAX_FETCH,
                         budget_s=FORM144_BUDGET_S):
    """Form 144 notices for one issuer over the trailing `months`, newest first."""
    try:
        cik = _pad_cik(cik) if cik else cik_for_symbol(symbol)
    except Exception as e:  # sec_directory.Unavailable — SEC refused, ask again
        return {"error": str(e), "transient": True, "symbol": symbol}
    if not cik:
        return {"error": f"No EDGAR CIK for {symbol}", "symbol": symbol}

    since = (date.today() - timedelta(days=int(months * 30.44))).isoformat()
    try:
        filings = recent_filings(cik, ["144", "144/A"], since, strict=True)
    except IndexUnavailable as e:
        return {"error": str(e), "transient": True, "symbol": symbol}
    filings.sort(key=lambda f: f.get("filed_date", ""), reverse=True)
    read, unparsed, left, _failed = _read_filings(cik, filings, "form144", FORM144_PARSER, parse_form144,
                                                  max_fetch, budget_s)
    left = len(left)
    notices = []
    for f, rows in read:
        for row in rows:
            # The index lists a 144 under every party to it. Keep the ones
            # whose issuer is this company.
            if row.get("issuer_cik") and _pad_cik(row["issuer_cik"]) != cik:
                continue
            row = dict(row)
            row["filed_date"] = f.get("filed_date", "")
            row["amendment"] = f.get("form", "").endswith("/A")
            notices.append(row)
    return {
        "symbol": str(symbol).upper(),
        "cik": cik,
        "window_months": months,
        "since": since,
        "filings_found": len(filings),
        "filings_truncated": left,
        # Paper and PDF notices (allowed until April 2023, and still for some
        # filers) have no XML to read.
        "filings_unparsed": unparsed,
        "notices": notices,
    }


# Verifying who filed a beneficial-ownership schedule costs one ranged GET
# each, on top of the Form 4 fetches already running under the caller's
# wall-clock ceiling. Two bounds, because one alone is the wrong shape:
#   - a COUNT, so the result is the same every run and the note is stable;
#   - a wall-clock backstop, so a slow EDGAR cannot still overrun the caller
#     and take the insider half down with the stakes half.
# Both are applied newest-first, so what goes unchecked is the oldest.
_STAKE_VERIFY_MAX = 30
_STAKE_VERIFY_BUDGET_S = 35.0

_PARTY_RE = re.compile(
    r"(SUBJECT COMPANY|FILED BY):(.*?)CENTRAL INDEX KEY:\s*(\d+)", re.S)
_NAME_RE = re.compile(r"COMPANY CONFORMED NAME:\s*(.+)")


def _filing_parties(cik, accession):
    """(subject_cik, filer_cik, filer_name) for one accession, or None.

    A beneficial-ownership schedule names both sides in the SGML header at the
    top of the full submission text file, and nowhere in the submissions JSON.
    Only the first few KB are needed, so this is a ranged GET — servers that
    ignore Range simply send more than was asked for, which still parses.
    """
    if not accession:
        return None
    url = "https://www.sec.gov/Archives/edgar/data/{}/{}/{}.txt".format(
        int(cik), accession.replace("-", ""), accession)
    # No Accept-Encoding: a ranged GET of a gzip stream comes back as a
    # truncated member, and decoding it raises out of r.text — which is lazy,
    # so sec_http.get's "never raises" does not cover it. Identity encoding on 6 KB
    # costs nothing and cannot half-decode.
    headers = {"Range": "bytes=0-6000", "Accept-Encoding": "identity"}
    r, _ = sec_http.get(url, headers=headers)
    if r is None:
        # One retry (sec_http's gate spaces it). These run on top of the Form 4
        # fetches against the same 10 req/s budget, so a transient 403 is
        # expected — and treating it as an answer would drop a real 13D.
        r, _ = sec_http.get(url, headers=headers)
    if r is None:
        return None
    try:
        text = r.text or ""
    except Exception:
        return None
    subject_cik, filer_cik, filer_name = "", "", ""
    for role, block, party_cik in _PARTY_RE.findall(text):
        name_hit = _NAME_RE.search(block)
        name = name_hit.group(1).strip() if name_hit else ""
        if role == "SUBJECT COMPANY":
            subject_cik = _pad_cik(party_cik)
        elif not filer_cik:
            filer_cik, filer_name = _pad_cik(party_cik), name
    # A header with neither side named is not evidence of anything.
    if not subject_cik and not filer_cik:
        return None
    return subject_cik, filer_cik, filer_name


def fetch_stakes(symbol, months=24, cik=None, max_filings=80):
    """SC 13D / 13G beneficial-ownership filings against one issuer.

    Reports what the submissions index states — filer, form, dates, document.
    The percentage owned lives inside the filing body, which is free-form HTML
    for most filers, so it is deliberately NOT extracted here: a regex over
    prose would produce a number that looks authoritative and is sometimes
    wrong. The document link is provided instead.
    """
    try:
        cik = _pad_cik(cik) if cik else cik_for_symbol(symbol)
    except Exception as e:  # sec_directory.Unavailable — SEC refused, ask again
        return {"error": str(e), "transient": True, "symbol": symbol}
    if not cik:
        return {"error": f"No EDGAR CIK for {symbol}", "symbol": symbol}

    since = (date.today() - timedelta(days=int(months * 30.44))).isoformat()
    forms = ["SC 13D", "SC 13D/A", "SC 13G", "SC 13G/A"]
    try:
        filings = recent_filings(cik, forms, since, strict=True)
    except IndexUnavailable as e:
        return {"error": str(e), "transient": True, "symbol": symbol}
    filings.sort(key=lambda f: f.get("filed_date", ""), reverse=True)
    total = len(filings)
    truncated = max(0, total - int(max_filings))
    filings = filings[:int(max_filings)]

    acc_dir = "https://www.sec.gov/Archives/edgar/data/{}/{}/{}"
    out, filed_by_this_cik, unverified = [], 0, 0
    # Header verification costs a request each, on top of the Form 4 fetches
    # already running under the caller's wall-clock ceiling. Overrunning it
    # kills the WHOLE ownership call, insider table included — so the
    # verification gets its own budget and stops when it is spent, reporting
    # what it did not reach instead of racing the timeout.
    # `filings` is sorted newest-first, so when the budget runs out it is the
    # OLDEST schedules that go unverified — the right end to lose.
    verify_deadline = time.time() + _STAKE_VERIFY_BUDGET_S
    verified_count = 0
    for f in filings:
        form = f.get("form", "")
        if verified_count >= _STAKE_VERIFY_MAX or time.time() > verify_deadline:
            # Past the budget: LIST it, do not delete it. Dropping a real 13D
            # because we ran out of requests hides a stake that exists; listing
            # it with no filer says exactly what is known and what is not.
            unverified += 1
            out.append({
                "form": form,
                "activist": form.startswith("SC 13D"),
                "amendment": form.endswith("/A"),
                "filed_date": f.get("filed_date", ""),
                "accession": f.get("accession", ""),
                "filer": "",
                "filer_cik": "",
                "subject_verified": False,
                "url": acc_dir.format(int(cik), f["accession"].replace("-", ""),
                                      f.get("primary_doc", "")),
            })
            continue
        verified_count += 1
        # Same trap as Form 4: a CIK's submissions index lists the schedules it
        # FILED about other companies alongside the ones filed AGAINST it. A
        # 13G Berkshire filed on Delta Air Lines is not a stake in Berkshire.
        # The submissions JSON does not say which side this CIK is on, but the
        # submission header does, and it is the first few KB of the file.
        parties = _filing_parties(cik, f.get("accession", ""))
        if parties is None:
            unverified += 1          # counted, not guessed at
            continue
        subject_cik, filer_cik, filer_name = parties
        # Either side is enough to place the filing. Without the second test a
        # header whose SUBJECT block fell outside the 6 KB range would keep a
        # schedule this company filed on somebody else — the Berkshire-on-Delta
        # case, shown as a stake in Berkshire, which is the whole defect.
        if (subject_cik and subject_cik != cik) or (not subject_cik and filer_cik == cik):
            filed_by_this_cik += 1
            continue
        out.append({
            "form": form,
            "activist": form.startswith("SC 13D"),
            "amendment": form.endswith("/A"),
            "filed_date": f.get("filed_date", ""),
            "accession": f.get("accession", ""),
            # Who took the stake. It was in the header all along; without it
            # the list could only say that SOMEBODY filed.
            "filer": filer_name,
            "filer_cik": filer_cik,
            "subject_verified": True,
            "url": acc_dir.format(int(cik), f["accession"].replace("-", ""),
                                  f.get("primary_doc", "")),
        })
    return {
        "symbol": str(symbol).upper(),
        "cik": cik,
        "company": _company_name_or_blank(symbol),
        "window_months": months,
        "since": since,
        "filings_found": total,
        "filings_truncated": truncated,
        # Schedules this CIK filed about other companies, and schedules whose
        # header could not be read — neither is a stake in this company.
        "filed_by_this_cik": filed_by_this_cik,
        "filings_unverified": unverified,
        "stakes": out,
    }


def handle_action(action, payload):
    symbol = payload.get("symbol") or ""
    months = int(payload.get("months") or 24)
    max_filings = int(payload.get("max_filings") or 80)
    if action in ("insiders", "proposed", "stakes", "all") and not symbol and not payload.get("cik"):
        return {"error": "symbol or cik required"}

    cik = payload.get("cik")
    proposed_months = int(payload.get("proposed_months") or 12)
    history = payload.get("history_months")
    if action == "insiders":
        return fetch_insiders(symbol, months, max_filings, cik, history_months=history)
    if action == "proposed":
        return fetch_proposed_sales(symbol, proposed_months, cik)
    if action == "stakes":
        return fetch_stakes(symbol, months, cik, max_filings)
    if action == "all":
        ins = fetch_insiders(symbol, months, max_filings, cik, history_months=history)
        prop = fetch_proposed_sales(symbol, proposed_months, cik)
        stk = fetch_stakes(symbol, months, cik, max_filings)
        return {
            "symbol": str(symbol).upper(),
            "insiders": ins,
            "proposed": prop,
            "stakes": stk,
        }
    return {"error": f"Unknown action: {action}"}


if __name__ == "__main__":
    act = sys.argv[1] if len(sys.argv) > 1 else "all"
    pl = json.loads(sys.argv[2]) if len(sys.argv) > 2 else {}
    print(json.dumps(handle_action(act, pl), indent=2, default=str))
