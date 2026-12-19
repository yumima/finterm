"""Calendars and conventions: business days, holidays, day counts, schedules."""
from __future__ import annotations

import QuantLib as ql

from .common import (CALENDAR_NAMES, FREQUENCIES, InputError, calendar, calendars, choice, date,
                     day_counts, integer, iso, set_today, table, today, val)
from .registry import P, endpoint

_CAL = P("calendar", "Calendar", "choice", "United States (NYSE)", choices=CALENDAR_NAMES)
_ROLLS = {"Following": ql.Following, "Modified following": ql.ModifiedFollowing, "Preceding": ql.Preceding,
          "Modified preceding": ql.ModifiedPreceding, "Unadjusted": ql.Unadjusted}


@endpoint("scheduling/business-day", "Calendars", "Is it a business day?",
          "Whether a date is a business day on a calendar, and the business days either side.",
          [_CAL, P("date", "Date", "date", "")])
def business_day(p):
    cal, d = calendar(p), date(p, "date", "Date")
    is_bd = cal.isBusinessDay(d)
    why = "business day" if is_bd else ("weekend" if cal.isWeekend(d.weekday()) else "holiday")
    return {"values": [val("Date", iso(d)), val("Business day", "yes" if is_bd else f"no ({why})"),
                       val("Previous business day", iso(cal.adjust(d - 1, ql.Preceding))),
                       val("Next business day", iso(cal.adjust(d + 1, ql.Following)))]}


@endpoint("scheduling/add-business-days", "Calendars", "Add business days",
          "The date a number of business days from a start date (negative counts back): T+2 settlement and the like.",
          [_CAL, P("date", "Start date", "date", ""), P("days", "Business days", "int", 2)])
def add_business_days(p):
    cal, d = calendar(p), date(p, "date", "Start date")
    n = integer(p, "days", "Business days", lo=-10000, hi=10000)
    out = cal.advance(d, n, ql.Days)
    return {"values": [val("Result", iso(out)), val("Calendar days later", out.serialNumber() - d.serialNumber())]}


@endpoint("scheduling/business-days-between", "Calendars", "Business days between",
          "Counts the business days from one date to another.",
          [_CAL, P("start", "From", "date", "", "Blank = today"), P("end", "To", "date", "", "Blank = a year after From"),
           P("include_end", "Count the last day", "choice", "yes", choices=["yes", "no"])])
def business_days_between(p):
    cal, a = calendar(p), date(p, "start", "From")
    b = date(p, "end", "To") if str(p.get("end") or "").strip() else a + ql.Period(1, ql.Years)
    if b < a:
        raise InputError("'To' is before 'From'")
    last = choice(p, "include_end", ["yes", "no"], "Count the last day") == "yes"
    n = cal.businessDaysBetween(a, b, True, last)
    return {"values": [val("Business days", n), val("Calendar days", b.serialNumber() - a.serialNumber())]}


@endpoint("scheduling/holidays", "Calendars", "Holidays in a year",
          "Every weekday holiday of a calendar in one year.",
          [_CAL, P("year", "Year", "int", "", "Blank = this year")])
def holidays(p):
    cal = calendar(p)
    y = integer(p, "year", "Year", default=today().year, lo=1901, hi=2199)
    days = cal.holidayList(ql.Date(1, 1, y), ql.Date(31, 12, y), False)
    return {"values": [val("Holidays", len(days))],
            "table": table(f"{choice(p, 'calendar', CALENDAR_NAMES, 'Calendar')} {y}", ["Date", "Weekday"],
                           [[iso(d), ["", "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
                                      "Saturday"][d.weekday()]] for d in days]),
            "notes": ["QuantLib's rule-based calendar: one-off closures (a national day of mourning) may be missing."]}


@endpoint("scheduling/year-fraction", "Calendars", "Day count fractions",
          "The fraction of a year between two dates under each day-count convention: why the same coupon "
          "accrues differently in different markets.",
          [P("start", "From", "date", "2026-01-15"), P("end", "To", "date", "2026-07-15")])
def year_fraction(p):
    a, b = date(p, "start", "From"), date(p, "end", "To")
    if b <= a:
        raise InputError("'To' must be after 'From'")
    rows = [[name, round(dc.yearFraction(a, b), 8), dc.dayCount(a, b)] for name, dc in day_counts().items()]
    return {"values": [val("Calendar days", b.serialNumber() - a.serialNumber())],
            "table": table("Year fraction by convention", ["Convention", "Year fraction", "Day count"], rows)}


@endpoint("scheduling/schedule", "Calendars", "Payment schedule",
          "The coupon dates between two dates at a frequency, rolled to business days.",
          [_CAL, P("start", "Start", "date", "2026-01-15"), P("end", "End", "date", "2031-01-15"),
           P("frequency", "Frequency", "choice", "Semiannual", choices=list(FREQUENCIES)),
           P("roll", "Business-day roll", "choice", "Modified following", choices=list(_ROLLS)),
           P("direction", "Generate", "choice", "backward from end", choices=["backward from end", "forward from start"]),
           P("end_of_month", "End-of-month rule", "choice", "no", choices=["yes", "no"])])
def schedule(p):
    set_today()
    cal = calendar(p)
    a, b = date(p, "start", "Start"), date(p, "end", "End")
    if b <= a:
        raise InputError("The end must be after the start")
    roll = _ROLLS[choice(p, "roll", list(_ROLLS), "Roll")]
    rule = (ql.DateGeneration.Backward if choice(p, "direction", ["backward from end", "forward from start"],
                                                 "Generate").startswith("backward") else ql.DateGeneration.Forward)
    eom = choice(p, "end_of_month", ["yes", "no"], "End-of-month rule") == "yes"
    freq = FREQUENCIES[choice(p, "frequency", list(FREQUENCIES), "Frequency")]
    sch = ql.Schedule(a, b, ql.Period(freq), cal, roll, roll, rule, eom)
    dates = list(sch)
    rows = [[i, iso(d), ["", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"][d.weekday()],
             "" if i == 0 else d.serialNumber() - dates[i - 1].serialNumber()] for i, d in enumerate(dates)]
    return {"values": [val("Dates", len(dates)), val("Periods", len(dates) - 1)],
            "table": table("Schedule", ["#", "Date", "Day", "Days in period"], rows)}


@endpoint("scheduling/calendars", "Calendars", "Available calendars",
          "The market calendars this workbench knows, and whether today is a business day on each.", [])
def list_calendars(p):
    t = today()
    now = ql.Date(t.day, t.month, t.year)
    return {"values": [val("Calendars", len(CALENDAR_NAMES)), val("Today", iso(now))],
            "table": table("Calendars", ["Calendar", "Today is a business day", "Next business day"],
                           [[n, "yes" if c.isBusinessDay(now) else "no", iso(c.adjust(now + 1, ql.Following))]
                            for n, c in calendars().items()])}
