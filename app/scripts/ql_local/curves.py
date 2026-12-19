"""Yield curves: OIS bootstrap, Nelson-Siegel / Svensson fits, interpolation, forward rates, shifts."""
from __future__ import annotations

import math

import numpy as np
import QuantLib as ql
from scipy.optimize import least_squares

from .common import InputError, chart, choice, iso, num, numbers, pct, pos, set_today, table, texts, val, zero_curve
from .registry import P, endpoint

_MATS = P("maturities", "Maturities (years)", "numbers", "0.25, 0.5, 1, 2, 3, 5, 7, 10, 20, 30")
_YIELDS = P("yields", "Yields", "numbers", "0.0430, 0.0425, 0.0405, 0.0385, 0.0378, 0.0382, 0.0392, 0.0410, 0.0452, 0.0460",
            "Decimals, one per maturity (an example curve: edit to today's)")


def _pairs(p, mname="maturities", yname="yields", min_len=2):
    ts, ys = numbers(p, mname, "Maturities", min_len=min_len), numbers(p, yname, "Yields", min_len=min_len)
    if len(ts) != len(ys):
        raise InputError(f"{len(ts)} maturities but {len(ys)} yields")
    if any(t <= 0 for t in ts) or any(b <= a for a, b in zip(ts, ts[1:])):
        raise InputError("Maturities must be positive and increasing")
    return ts, ys


@endpoint("curves/bootstrap", "Curves", "Bootstrap an OIS curve",
          "Builds a discount curve from overnight-index swap quotes (SOFR conventions), one instrument at a time, "
          "so that every quote reprices exactly; shows zero rates, discount factors and 3-month forwards.",
          [P("tenors", "Tenors", "texts", "1M, 3M, 6M, 1Y, 2Y, 3Y, 5Y, 7Y, 10Y, 20Y, 30Y"),
           P("rates", "OIS rates", "numbers",
             "0.0433, 0.0430, 0.0423, 0.0408, 0.0388, 0.0378, 0.0374, 0.0379, 0.0389, 0.0412, 0.0405",
             "Decimals, one per tenor (an example curve: edit to today's)")])
def bootstrap(p):
    today = set_today()
    tenors = texts(p, "tenors", "Tenors")
    rates = numbers(p, "rates", "OIS rates")
    if len(tenors) != len(rates):
        raise InputError(f"{len(tenors)} tenors but {len(rates)} rates")
    index = ql.Sofr()
    helpers = []
    for tn, r in zip(tenors, rates):
        try:
            period = ql.Period(tn.upper())
        except RuntimeError:
            raise InputError(f"{tn!r} is not a tenor like 3M or 10Y") from None
        helpers.append(ql.OISRateHelper(2, period, ql.QuoteHandle(ql.SimpleQuote(r)), index))
    curve = ql.PiecewiseLogCubicDiscount(0, ql.UnitedStates(ql.UnitedStates.SOFR), helpers, ql.Actual365Fixed())
    curve.enableExtrapolation()
    rows, ts, zs, fs = [], [], [], []
    for tn, h in zip(tenors, helpers):
        d = h.maturityDate()
        t = ql.Actual365Fixed().yearFraction(today, d)
        z = curve.zeroRate(d, ql.Actual365Fixed(), ql.Continuous).rate()
        f = curve.forwardRate(d, d + ql.Period(3, ql.Months), ql.Actual360(), ql.Simple).rate()
        rows.append([tn.upper(), iso(d), round(t, 4), round(z * 100, 4), round(curve.discount(d), 6),
                     round(f * 100, 4), round(h.impliedQuote() * 100, 4)])
    grid = [0.1 * i for i in range(1, int(ql.Actual365Fixed().yearFraction(today, helpers[-1].maturityDate()) * 10) + 1)]
    for t in grid:
        d = today + int(round(t * 365))
        ts.append(t)
        zs.append(curve.zeroRate(d, ql.Actual365Fixed(), ql.Continuous).rate() * 100)
        fs.append(curve.forwardRate(d, d + ql.Period(3, ql.Months), ql.Actual360(), ql.Simple).rate() * 100)
    return {"values": [val("Instruments", len(helpers)), val("Curve date", iso(today))],
            "table": table("Bootstrapped curve", ["Tenor", "Maturity", "Years", "Zero %", "Discount factor",
                                                  "3M forward %", "Repriced quote %"], rows),
            "chart": chart("Zero and forward rates", "Years", "Rate",
                           [("Zero (continuous)", ts, zs), ("3M forward (simple)", ts, fs)], y_unit="%"),
            "notes": ["'Repriced quote' is each swap's rate on the finished curve: equal to the input when the "
                      "bootstrap is exact. Forwards wiggle more than zeros; that is the curve, not noise."]}


def _ns(x, t):
    b0, b1, b2, tau = x
    a = t / tau
    f1 = (1 - np.exp(-a)) / a
    return b0 + b1 * f1 + b2 * (f1 - np.exp(-a))


def _nss(x, t):
    b0, b1, b2, b3, t1, t2 = x
    a1, a2 = t / t1, t / t2
    f1 = (1 - np.exp(-a1)) / a1
    f2 = (1 - np.exp(-a2)) / a2
    return b0 + b1 * f1 + b2 * (f1 - np.exp(-a1)) + b3 * (f2 - np.exp(-a2))


def _fit_result(name, labels, x, fn, ts, ys):
    t, y = np.asarray(ts), np.asarray(ys)
    fit = fn(x, t)
    err = (fit - y) * 1e4
    dense = np.linspace(min(ts) * 0.5, max(ts), 80)
    return {"values": [val(l, float(v), 6) for l, v in zip(labels, x)] +
                      [val("RMS error (bp)", float(np.sqrt(np.mean(err ** 2))), 2),
                       val("Largest error (bp)", float(np.abs(err).max()), 2)],
            "table": table("Fit", ["Maturity", "Yield %", "Fitted %", "Error (bp)"],
                           [[a, round(b * 100, 4), round(c * 100, 4), round(e, 2)]
                            for a, b, c, e in zip(ts, ys, fit.tolist(), err.tolist())]),
            "chart": chart(f"{name} fit", "Years", "Yield", [("Observed", ts, [v * 100 for v in ys]),
                                                             (name, dense.tolist(), (fn(x, dense) * 100).tolist())],
                           y_unit="%")}


@endpoint("curves/nelson-siegel", "Curves", "Nelson-Siegel fit",
          "Fits level (β0), slope (β1), curvature (β2) and decay (τ) to observed yields: four numbers that "
          "summarise a whole curve.", [_MATS, _YIELDS])
def nelson_siegel(p):
    ts, ys = _pairs(p, min_len=4)
    t, y = np.asarray(ts), np.asarray(ys)
    best = None
    for tau0 in (0.5, 1.0, 2.0, 5.0):
        r = least_squares(lambda x: _ns(x, t) - y, [y[-1], y[0] - y[-1], 0.0, tau0],
                          bounds=([-1, -1, -1, 0.05], [1, 1, 1, 30]))
        if best is None or r.cost < best.cost:
            best = r
    out = _fit_result("Nelson-Siegel", ["β0 (level)", "β1 (slope)", "β2 (curvature)", "τ (decay, years)"],
                      best.x, _ns, ts, ys)
    out["notes"] = ["β0 is the long-run yield, β0 + β1 the very short end; β2 bends the middle."]
    return out


@endpoint("curves/svensson", "Curves", "Svensson (NSS) fit",
          "Nelson-Siegel with a second hump (β3, τ2): the form central banks publish their curves in.",
          [_MATS, _YIELDS])
def svensson(p):
    ts, ys = _pairs(p, min_len=6)
    t, y = np.asarray(ts), np.asarray(ys)
    best = None
    for t1, t2 in ((1.0, 5.0), (0.5, 3.0), (2.0, 10.0)):
        r = least_squares(lambda x: _nss(x, t) - y, [y[-1], y[0] - y[-1], 0.0, 0.0, t1, t2],
                          bounds=([-1, -1, -1, -1, 0.05, 0.05], [1, 1, 1, 1, 30, 30]))
        if best is None or r.cost < best.cost:
            best = r
    return _fit_result("Svensson", ["β0 (level)", "β1 (slope)", "β2 (curvature 1)", "β3 (curvature 2)",
                                    "τ1 (years)", "τ2 (years)"], best.x, _nss, ts, ys)


_METHODS = ["linear on zero rates", "cubic spline on zero rates", "log-linear on discount factors"]


@endpoint("curves/interpolate", "Curves", "Interpolate a curve",
          "Reads zero rates at maturities between the given points, by the chosen method, with the forward "
          "rates each method implies.",
          [_MATS, _YIELDS, P("method", "Method", "choice", _METHODS[0], choices=_METHODS),
           P("at", "Read at (years)", "numbers", "1.5, 4, 8, 15, 25")])
def interpolate(p):
    ts, ys = _pairs(p)
    at = numbers(p, "at", "Read at")
    method = choice(p, "method", _METHODS, "Method")
    if method.startswith("log-linear"):
        dfs = [math.exp(-y * t) for t, y in zip(ts, ys)]
        f = ql.LogLinearInterpolation([0.0] + ts, [1.0] + dfs)

        def zero(x):
            return -math.log(f(x, True)) / x
    else:
        f = (ql.LinearInterpolation(ts, ys) if method.startswith("linear") else ql.CubicNaturalSpline(ts, ys))

        def zero(x):
            return f(x, True)
    rows = [[x, round(zero(x) * 100, 4)] for x in at]
    grid = np.linspace(ts[0], ts[-1], 120).tolist()
    zs = [zero(x) for x in grid]
    fw = [(zs[i + 1] * grid[i + 1] - zs[i] * grid[i]) / (grid[i + 1] - grid[i]) for i in range(len(grid) - 1)]
    return {"values": [val("Method", method)],
            "table": table("Read values", ["Years", "Zero %"], rows),
            "chart": chart("Zero and instantaneous forward", "Years", "Rate",
                           [("Zero", grid, [z * 100 for z in zs]), ("Forward", grid[1:], [v * 100 for v in fw])],
                           y_unit="%"),
            "notes": ["Linear zeros give a saw-tooth forward curve; the spline smooths it. The forward curve is "
                      "where interpolation choices show."]}


@endpoint("curves/forward-rate", "Curves", "Forward rate between two dates",
          "The rate locked in today for borrowing from t1 to t2, implied by the zero curve.",
          [_MATS, _YIELDS, P("t1", "From (years)", "number", 2.0), P("t2", "To (years)", "number", 5.0)])
def forward_rate(p):
    ts, ys = _pairs(p)
    t1, t2 = num(p, "t1", "From", lo=0.0), pos(p, "t2", "To")
    if t2 <= t1:
        raise InputError("'To' must be after 'From'")
    today = set_today()
    curve = zero_curve(today, ts, ys)
    df1, df2 = curve.discount(t1, True), curve.discount(t2, True)
    cont = math.log(df1 / df2) / (t2 - t1)
    return {"values": [pct("Forward (continuous)", cont, 4),
                       pct("Forward (annual compounding)", math.exp(cont) - 1, 4),
                       val("Discount factor to t1", df1, 6), val("Discount factor to t2", df2, 6)]}


@endpoint("curves/shift", "Curves", "Shift a curve",
          "Moves a zero curve by a parallel shift, a twist (short end one way, long end the other) or a "
          "butterfly (wings against the belly): the scenarios risk reports use.",
          [_MATS, _YIELDS, P("shape", "Shift", "choice", "parallel", choices=["parallel", "twist", "butterfly"]),
           P("size_bp", "Size (bp)", "number", 25.0), P("pivot", "Pivot (years)", "number", 5.0,
                                                        "Twist / butterfly centre")])
def shift(p):
    ts, ys = _pairs(p)
    shape = choice(p, "shape", ["parallel", "twist", "butterfly"], "Shift")
    size, pivot = num(p, "size_bp", "Size") / 1e4, pos(p, "pivot", "Pivot")
    span = max(ts) - min(ts)
    out = []
    for t, y in zip(ts, ys):
        if shape == "parallel":
            d = size
        elif shape == "twist":
            d = size * (t - pivot) / span
        else:
            d = size * (abs(t - pivot) / span * 2 - 0.5)
        out.append(y + d)
    return {"values": [val("Shift", shape), val("Size (bp)", size * 1e4, 1)],
            "table": table("Shifted curve", ["Years", "Before %", "After %", "Change (bp)"],
                           [[t, round(a * 100, 4), round(b * 100, 4), round((b - a) * 1e4, 2)]
                            for t, a, b in zip(ts, ys, out)]),
            "chart": chart("Before and after", "Years", "Yield", [("Before", ts, [v * 100 for v in ys]),
                                                                ("After", ts, [v * 100 for v in out])], y_unit="%")}
