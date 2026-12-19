"""Shared input parsing, conventions and the result shape of the local QuantLib workbench.

A result is one JSON object:
    {"values": [{"label", "value", "decimals"?, "unit"?}],     the headline numbers, in order
     "table":  {"title", "columns": [...], "rows": [[...]]},  optional
     "chart":  {"title", "x_label", "y_label", "y_unit"?, "series": [{"name", "x": [], "y": []}]},
     "notes":  ["..."]}                                        optional, plain sentences
Rates and volatilities are typed as decimals (0.05 = 5%); a value the screen shows as a percent
is sent already multiplied by 100 with unit "%".
"""
from __future__ import annotations

import datetime as _dt
import math
from typing import Any, Iterable

import QuantLib as ql


class InputError(ValueError):
    """A parameter the user typed is missing or out of range: shown as is, no traceback."""


# ── Parameters ───────────────────────────────────────────────────────────────

def _present(p: dict, name: str) -> bool:
    v = p.get(name)
    return v is not None and not (isinstance(v, str) and not v.strip())


def num(p: dict, name: str, label: str | None = None, *, default: float | None = None,
        lo: float | None = None, hi: float | None = None, lo_open: bool = False) -> float:
    label = label or name
    if not _present(p, name):
        if default is None:
            raise InputError(f"{label} is required")
        return float(default)
    try:
        v = float(p[name])
    except (TypeError, ValueError):
        raise InputError(f"{label} must be a number, got {p[name]!r}") from None
    if not math.isfinite(v):
        raise InputError(f"{label} must be a finite number")
    if lo is not None and (v <= lo if lo_open else v < lo):
        raise InputError(f"{label} must be {'above' if lo_open else 'at least'} {lo:g}, got {v:g}")
    if hi is not None and v > hi:
        raise InputError(f"{label} must be at most {hi:g}, got {v:g}")
    return v


def pos(p: dict, name: str, label: str | None = None, **kw) -> float:
    return num(p, name, label, lo=0.0, lo_open=True, **kw)


def integer(p: dict, name: str, label: str | None = None, *, default: int | None = None,
            lo: int | None = None, hi: int | None = None) -> int:
    v = num(p, name, label, default=default, lo=lo, hi=hi)
    if v != int(v):
        raise InputError(f"{label or name} must be a whole number, got {v:g}")
    return int(v)


def choice(p: dict, name: str, options: Iterable[str], label: str | None = None,
           default: str | None = None) -> str:
    options = list(options)
    v = str(p.get(name) or default or "").strip()
    for o in options:
        if v.lower() == o.lower():
            return o
    raise InputError(f"{label or name} must be one of: {', '.join(options)} (got {v!r})")


def numbers(p: dict, name: str, label: str | None = None, *, min_len: int = 1,
            default: list | None = None) -> list[float]:
    label = label or name
    raw = p.get(name)
    if raw is None or (isinstance(raw, str) and not raw.strip()):
        if default is None:
            raise InputError(f"{label} is required")
        raw = default
    items = raw if isinstance(raw, list) else str(raw).replace(";", ",").split(",")
    out = []
    for it in items:
        s = str(it).strip()
        if not s:
            continue
        try:
            v = float(s)
        except ValueError:
            raise InputError(f"{label}: {s!r} is not a number") from None
        if not math.isfinite(v):
            raise InputError(f"{label}: values must be finite")
        out.append(v)
    if len(out) < min_len:
        raise InputError(f"{label} needs at least {min_len} value(s), got {len(out)}")
    return out


def texts(p: dict, name: str, label: str | None = None, *, default: list | None = None) -> list[str]:
    raw = p.get(name)
    if raw is None or (isinstance(raw, str) and not raw.strip()):
        if default is None:
            raise InputError(f"{label or name} is required")
        raw = default
    items = raw if isinstance(raw, list) else str(raw).replace(";", ",").split(",")
    return [str(s).strip() for s in items if str(s).strip()]


# Today's date, the one source every calculation reads it from (a test pins it).
PINNED_TODAY: _dt.date | None = None


def today() -> _dt.date:
    return PINNED_TODAY or _dt.date.today()


def date(p: dict, name: str, label: str | None = None, *, default: _dt.date | None = None) -> ql.Date:
    """A YYYY-MM-DD parameter; blank = `default` (today when that is None too)."""
    label = label or name
    raw = p.get(name)
    if raw is None or (isinstance(raw, str) and not raw.strip()):
        d = default or today()
    else:
        try:
            d = _dt.date.fromisoformat(str(raw).strip()[:10])
        except ValueError:
            raise InputError(f"{label} must be a date like 2026-01-15, got {raw!r}") from None
    return ql.Date(d.day, d.month, d.year)


def iso(d: ql.Date) -> str:
    return f"{d.year():04d}-{d.month():02d}-{d.dayOfMonth():02d}"


def set_today(d: ql.Date | None = None, calendar: ql.Calendar | None = None) -> ql.Date:
    """QuantLib's evaluation date: every curve and instrument below is valued as of it. With a
    calendar, a weekend or holiday rolls back to its last business day (the last close)."""
    if d is None:
        t = today()
        d = ql.Date(t.day, t.month, t.year)
    if calendar is not None:
        d = calendar.adjust(d, ql.Preceding)
    ql.Settings.instance().evaluationDate = d
    return d


# ── Conventions ──────────────────────────────────────────────────────────────

def calendars() -> dict:
    return {
        "United States (NYSE)": ql.UnitedStates(ql.UnitedStates.NYSE),
        "United States (Government bond)": ql.UnitedStates(ql.UnitedStates.GovernmentBond),
        "United States (SOFR)": ql.UnitedStates(ql.UnitedStates.SOFR),
        "United States (Settlement)": ql.UnitedStates(ql.UnitedStates.Settlement),
        "United Kingdom (Exchange)": ql.UnitedKingdom(ql.UnitedKingdom.Exchange),
        "TARGET (euro)": ql.TARGET(),
        "Germany (Frankfurt)": ql.Germany(ql.Germany.FrankfurtStockExchange),
        "Switzerland": ql.Switzerland(),
        "Japan": ql.Japan(),
        "China (Shanghai SE)": ql.China(ql.China.SSE),
        "Hong Kong (HKEx)": ql.HongKong(ql.HongKong.HKEx),
        "Canada (TSX)": ql.Canada(ql.Canada.TSX),
        "Australia (ASX)": ql.Australia(ql.Australia.ASX),
    }


CALENDAR_NAMES = list(calendars())


def calendar(p: dict, name: str = "calendar", default: str = "United States (NYSE)") -> ql.Calendar:
    return calendars()[choice(p, name, CALENDAR_NAMES, "Calendar", default)]


def day_counts() -> dict:
    return {
        "ACT/360": ql.Actual360(),
        "ACT/365F": ql.Actual365Fixed(),
        "30/360 (Bond basis)": ql.Thirty360(ql.Thirty360.BondBasis),
        "30E/360 (Eurobond)": ql.Thirty360(ql.Thirty360.European),
        "ACT/ACT (ISDA)": ql.ActualActual(ql.ActualActual.ISDA),
        "ACT/ACT (ICMA, bonds)": ql.ActualActual(ql.ActualActual.Bond),
    }


DAY_COUNT_NAMES = list(day_counts())


def day_count(p: dict, name: str = "day_count", default: str = "ACT/365F") -> ql.DayCounter:
    return day_counts()[choice(p, name, DAY_COUNT_NAMES, "Day count", default)]


FREQUENCIES = {"Annual": ql.Annual, "Semiannual": ql.Semiannual, "Quarterly": ql.Quarterly,
               "Monthly": ql.Monthly}


def frequency(p: dict, name: str = "frequency", default: str = "Semiannual") -> int:
    return FREQUENCIES[choice(p, name, list(FREQUENCIES), "Frequency", default)]


def option_type(p: dict, name: str = "option_type") -> int:
    return ql.Option.Call if choice(p, name, ["call", "put"], "Option type", "call") == "call" else ql.Option.Put


# ── Curves ───────────────────────────────────────────────────────────────────

def flat_curve(today: ql.Date, rate: float, dc: ql.DayCounter | None = None) -> ql.YieldTermStructureHandle:
    """A flat continuously-compounded curve: what a single 'risk-free rate' input means."""
    return ql.YieldTermStructureHandle(ql.FlatForward(today, rate, dc or ql.Actual365Fixed()))


def zero_curve(today: ql.Date, times: list[float], rates: list[float]) -> ql.YieldTermStructureHandle:
    """Continuously-compounded zero rates at times (years, ACT/365F), linear in the zero rate,
    flat beyond the last point."""
    if len(times) != len(rates):
        raise InputError(f"{len(times)} maturities but {len(rates)} rates")
    if any(t <= 0 for t in times) or any(b <= a for a, b in zip(times, times[1:])):
        raise InputError("Maturities must be positive and increasing")
    dc = ql.Actual365Fixed()
    dates = [today] + [today + ql.Period(int(round(t * 365)), ql.Days) for t in times]
    if len(set(int(d.serialNumber()) for d in dates)) != len(dates):
        raise InputError("Two maturities fall on the same day")
    curve = ql.ZeroCurve(dates, [rates[0]] + list(rates), dc, ql.NullCalendar(), ql.Linear(),
                         ql.Continuous, ql.Annual)
    curve.enableExtrapolation()
    return ql.YieldTermStructureHandle(curve)


def maturity_from_years(today: ql.Date, t: float) -> ql.Date:
    days = int(round(t * 365))
    if days < 1:
        raise InputError("Time to maturity must be at least one day")
    return today + ql.Period(days, ql.Days)


# ── Result helpers ───────────────────────────────────────────────────────────

def val(label: str, value: Any, decimals: int | None = None, unit: str | None = None) -> dict:
    out: dict = {"label": label, "value": value}
    if isinstance(value, float) and not math.isfinite(value):
        out["value"] = None
    if decimals is not None:
        out["decimals"] = decimals
    if unit:
        out["unit"] = unit
    return out


def pct(label: str, fraction: float | None, decimals: int = 4) -> dict:
    return val(label, None if fraction is None else fraction * 100.0, decimals, "%")


def chart(title: str, x_label: str, y_label: str, series: list, y_unit: str | None = None) -> dict:
    out = {"title": title, "x_label": x_label, "y_label": y_label,
           "series": [{"name": n, "x": [float(a) for a in x], "y": [None if b is None or not math.isfinite(b)
                                                                   else float(b) for b in y]}
                      for n, x, y in series]}
    if y_unit:
        out["y_unit"] = y_unit
    return out


def table(title: str, columns: list[str], rows: list[list]) -> dict:
    return {"title": title, "columns": columns, "rows": rows}
