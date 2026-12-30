#!/usr/bin/env python3
"""EDGAR's daily index (edgar_index) and the days the scans write off.

2026-12-07: EDGAR stopped publishing form.*.idx. The scans read "no such file"
as "SEC was closed", recorded business days as holidays and never went back.
Pinned here, no network: company.*.idx is read, its rows mean the same, a day
is closed only when a later one was published, and days already written off
are walked again.
"""

import os
import sys
import tempfile
from datetime import date, timedelta

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))

import edgar_index as e  # noqa: E402

FAILURES = []


def check(name, cond, detail=""):
    print(("PASS : " if cond else "FAIL : ") + name + ("" if cond else f" {detail}"))
    if not cond:
        FAILURES.append(name)


COMPANY = """Description:           Daily Index of EDGAR Dissemination Feed by Company Name
Last Data Received:    Dec 8, 2026

Company Name                                                  Form Type   CIK
      Date Filed  File Name
---------------------------------------------------------------------------------
8X8 INC /DE/                                                  4                1023731     20261208    edgar/data/1023731/0001023731-26-000181.txt
WEALTH  MANAGEMENT LLC                                        13F-HR           1831187     20261208    edgar/data/1831187/0001831187-26-000001.txt
Coursera, Inc.                                                SCHEDULE 13D/A   1651562     20261208    edgar/data/1651562/0001072613-26-000890.txt
"""


class Answer:
    def __init__(self, text):
        self.text = text


def main():
    lines = e.company_lines(COMPANY)
    check("every row, form first", [ln.split("  ")[0] for ln in lines] == ["4", "13F-HR", "SCHEDULE 13D/A"], lines)
    check("a file laid out differently is not an empty day", e.company_lines("<html>") is None)

    have = {}
    asked = []

    def get(url, **_):
        asked.append(url)
        name = url.rsplit("/", 1)[-1]
        return (Answer(have[name]), 200) if name in have else (None, 404)
    e.sec_http.get = get

    d = date(2026, 12, 8)  # a Tuesday
    have["company.20261208.idx"] = COMPANY
    check("company index read", e.day_lines(d)[1] == 200 and len(asked) == 1, asked)
    have["form.20261204.idx"] = "4     X    1   20261204   edgar/data/1/0000000001-26-000001.txt"
    check("form index when there is no company one", len(e.day_lines(date(2026, 12, 4))[0]) == 1)
    check("neither: no index", e.day_lines(date(2026, 12, 9)) == (None, 404))
    have["company.20261210.idx"] = "<html>changed</html>"
    check("an unknown layout is unread", e.day_lines(date(2026, 12, 10)) == (None, None))
    del have["company.20261210.idx"]

    check("closed: a later day was published", e.closed(date(2026, 12, 7), today=date(2026, 12, 11)))
    check("closed: a Friday holiday, on the Sunday", e.closed(date(2026, 12, 25), today=date(2026, 12, 27)))
    check("closed: New Year's Day, on the Sunday", e.closed(date(2027, 1, 1), today=date(2027, 1, 3)))
    check("not closed: a holiday, on the day itself", not e.closed(date(2026, 12, 25), today=date(2026, 12, 25)))
    check("not closed: Good Friday on the Sunday (EDGAR works that day)",
          not e.closed(date(2026, 4, 3), today=date(2026, 4, 5)))
    check("federal holidays of 2026", [d for d in (date(2026, 1, 1) + timedelta(days=n) for n in range(365))
                                       if e.federal_holiday(d)] ==
          [date(2026, 1, 1), date(2026, 1, 19), date(2026, 2, 16), date(2026, 5, 25), date(2026, 6, 19),
           date(2026, 7, 3), date(2026, 9, 7), date(2026, 10, 12), date(2026, 11, 11), date(2026, 11, 26),
           date(2026, 12, 25)])
    check("New Year's Day on a Saturday: the Friday before", e.federal_holiday(date(2027, 12, 31))
          and not e.federal_holiday(date(2028, 1, 1)))
    check("not closed: nothing published since", not e.closed(date(2026, 12, 9), today=date(2026, 12, 14)))
    check("not closed: too recent to say", not e.closed(date(2026, 12, 7), today=date(2026, 12, 9)))

    # The stores that already wrote days off.
    with tempfile.TemporaryDirectory() as tmp:
        import sec_form4_market as f4
        import sec_stakes_market as sk
        for m, seen in ((f4, "INSERT INTO seen VALUES ('a','2026-12-08')"),
                        (sk, "INSERT INTO stakes (accession, filed) VALUES ('a','2026-12-08')")):
            path = os.path.join(tmp, m.__name__ + ".sqlite")
            m.db_path = lambda path=path: path
            con = m.connect()
            con.execute("PRAGMA user_version = 0")  # as the release before left it
            con.executemany("INSERT INTO scanned_days VALUES (?)",
                            [("2026-11-26",), ("2026-12-07",), ("2026-12-08",)])
            con.execute(seen)
            con.commit()
            con.close()

            def days():
                con = m.connect()
                try:
                    return [r[0] for r in con.execute("SELECT filed FROM scanned_days ORDER BY filed")]
                finally:
                    con.close()
            check(f"{m.__name__}: the written-off day is open again, the rest kept",
                  days() == ["2026-11-26", "2026-12-08"], days())
            con = m.connect()
            con.execute("INSERT INTO scanned_days VALUES ('2026-12-25')")
            con.commit()
            con.close()
            check(f"{m.__name__}: once only", "2026-12-25" in days())

        # No index published yet: nothing to read, so nothing "remaining".
        have.clear()
        out = f4.scan(days=3)
        check("days without an index are not work left to do", out["days_remaining"] == 0, out)
        con = f4.connect()
        yesterday = (date.today() - timedelta(days=1)).isoformat()
        check("nor written off", con.execute("SELECT 1 FROM scanned_days WHERE filed=?", (yesterday,)).fetchone() is None)
        con.close()

    if FAILURES:
        print(f"{len(FAILURES)} failure(s)")
        sys.exit(1)
    print("all passed")


if __name__ == "__main__":
    main()
