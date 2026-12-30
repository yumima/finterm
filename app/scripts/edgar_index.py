"""EDGAR's daily index of filings: the one reader for every script that walks
filings by day (Form 4, 13D/13G, 13F).

EDGAR published each day's list in several files. On 2026-12-07 it stopped
writing form.*.idx (and master, crawler, sitemap); company.*.idx — the same
rows, sorted by company — carried on. A missing file reads as "SEC was closed
that day", so the three scans wrote business days off as holidays and had no
new filings. Hence both rules here: company.*.idx first, form.*.idx when it is
missing; and a missing day counts as closed only when EDGAR published a later one, or
the markets were shut, or it was a federal holiday.

    day_lines(d)  -> (lines, 200)   one "FORM  company  cik  date  path" line
                                    per entry, in form.*.idx's column order
                     (None, 404)    no index for the day: closed, or not yet
                     (None, other)  could not be read — ask again
    closed(d)     -> True only for a day known to have no index for good
"""

import re
from datetime import date, timedelta

import exchange_sessions
import sec_http

_BASE = "https://www.sec.gov/Archives/edgar/daily-index"
# EDGAR may publish late; a missing index says nothing before this.
_SETTLED_DAYS = 3


def _url(kind, d):
    return f"{_BASE}/{d.year}/QTR{(d.month - 1) // 3 + 1}/{kind}.{d.strftime('%Y%m%d')}.idx"


def company_lines(text):
    """company.*.idx rows with the form type moved to the front. The company
    column's width is the header's; the rest is split on runs of spaces (the
    CIK column does not sit under its own heading)."""
    lines = (text or "").splitlines()
    at = next((ln.index("Form Type") for ln in lines if ln.startswith("Company Name") and "Form Type" in ln), None)
    if at is None:
        return None
    out = []
    for ln in lines:
        rest = re.split(r"\s{2,}", ln[at:].strip())
        if len(rest) == 4 and rest[3].startswith("edgar/"):
            out.append("  ".join([rest[0], ln[:at].strip(), *rest[1:]]))
    return out


def day_lines(d, **kw):
    """Keyword arguments go to sec_http.get (timeout, gap)."""
    r, status = sec_http.get(_url("company", d), **kw)
    if r is not None:
        lines = company_lines(r.text)
        # Not the file we know (its layout changed too): unread, never "empty".
        return (lines, 200) if lines else (None, None)
    if status != 404:
        return None, status
    r, status = sec_http.get(_url("form", d), **kw)
    return (None, status) if r is None else (r.text.splitlines(), 200)


def _nth(y, m, weekday, n):
    """The n-th @weekday (Monday 0) of a month; -1 for the last."""
    if n < 0:
        last = (date(y, m, 28) + timedelta(days=4)).replace(day=1) - timedelta(days=1)
        return last - timedelta(days=(last.weekday() - weekday) % 7)
    first = date(y, m, 1)
    return first + timedelta(days=(weekday - first.weekday()) % 7 + 7 * (n - 1))


def federal_holiday(d):
    """Whether d is a day off of the US government, on which EDGAR publishes
    nothing: known beforehand, unlike a closure by order (24 December 2026).
    Not the market's holidays: EDGAR works on Good Friday and is closed on
    Columbus Day and Veterans Day. On a Saturday the day off is the Friday
    before (New Year's, too: 31 December), on a Sunday the Monday after."""
    y = d.year
    if d in (_nth(y, 1, 0, 3), _nth(y, 2, 0, 3), _nth(y, 5, 0, -1), _nth(y, 9, 0, 1), _nth(y, 10, 0, 2),
             _nth(y, 11, 3, 4)):
        return True
    fixed = [date(y, 1, 1), date(y, 7, 4), date(y, 11, 11), date(y, 12, 25), date(y + 1, 1, 1)]
    if y >= 2021:
        fixed.append(date(y, 6, 19))
    return any(d == f + timedelta(days={5: -1, 6: 1}.get(f.weekday(), 0)) for f in fixed)


def closed(d, today=None):
    """Whether a day without an index will never have one: it was a federal
    holiday (known at once: the weekly brief, built on a Sunday, called the
    Friday holiday before it unread), EDGAR has published a later day's, or it
    was a market holiday. Without that a missing index may be EDGAR running
    late or publishing it somewhere else, and the day must be asked again."""
    today = today or date.today()
    if d < today and federal_holiday(d):
        return True
    if (today - d).days < _SETTLED_DAYS:
        return False
    if exchange_sessions.is_us_market_holiday(d):
        return True
    later = d + timedelta(days=1)
    while later < today and (later - d).days <= 7:
        if later.weekday() < 5:
            for kind in ("company", "form"):
                r, _ = sec_http.get(_url(kind, later), max_bytes=1024)
                if r is not None:
                    return True
        later += timedelta(days=1)
    return False
