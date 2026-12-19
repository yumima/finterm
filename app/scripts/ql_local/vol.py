"""Volatility smiles: SABR (evaluate, calibrate) and raw SVI (calibrate)."""
from __future__ import annotations

import math

import numpy as np
import QuantLib as ql
from scipy.optimize import least_squares

from .common import InputError, chart, num, numbers, pct, pos, table, val
from .registry import P, endpoint

_STRIKES = P("strikes", "Strikes", "numbers", "80, 85, 90, 95, 100, 105, 110, 115, 120")


def _strikes(p, fwd):
    ks = numbers(p, "strikes", "Strikes", min_len=2)
    if any(k <= 0 for k in ks):
        raise InputError("Strikes must be positive")
    return sorted(ks)


@endpoint("volatility/sabr/smile", "Volatility", "SABR smile",
          "Implied volatility across strikes from the SABR model (Hagan's formula). "
          "Alpha sets the level, rho the skew, nu the curvature; beta fixes the backbone.",
          [P("forward", "Forward", "number", 100.0), P("expiry", "Expiry (years)", "number", 1.0),
           P("alpha", "Alpha", "number", 2.0, "Volatility level, in the units of forward^(1-beta)"),
           P("beta", "Beta", "number", 0.5, "0 = normal, 1 = lognormal; usually fixed"),
           P("nu", "Nu (vol of vol)", "number", 0.4), P("rho", "Rho", "number", -0.3), _STRIKES])
def sabr_smile(p):
    f, t = pos(p, "forward", "Forward"), pos(p, "expiry", "Expiry")
    a, b = pos(p, "alpha", "Alpha"), num(p, "beta", "Beta", lo=0, hi=1)
    nu, rho = num(p, "nu", "Nu", lo=0), num(p, "rho", "Rho", lo=-0.999, hi=0.999)
    ks = _strikes(p, f)
    vols = [ql.sabrVolatility(k, f, t, a, b, nu, rho) for k in ks]
    atm = ql.sabrVolatility(f, f, t, a, b, nu, rho)
    return {"values": [pct("At-the-money volatility", atm, 3)],
            "table": table("Smile", ["Strike", "Implied vol %"], [[k, round(v * 100, 4)] for k, v in zip(ks, vols)]),
            "chart": chart("SABR smile", "Strike", "Implied volatility", [("SABR", ks, [v * 100 for v in vols])],
                           y_unit="%")}


@endpoint("volatility/sabr/calibrate", "Volatility", "SABR calibration",
          "Fits alpha, nu and rho (beta held) to market implied volatilities, and shows the fit.",
          [P("forward", "Forward", "number", 100.0), P("expiry", "Expiry (years)", "number", 1.0),
           P("beta", "Beta (held)", "number", 0.5), _STRIKES,
           P("vols", "Market implied vols", "numbers", "0.262, 0.245, 0.229, 0.215, 0.203, 0.194, 0.188, 0.185, 0.184",
             "Decimals, one per strike")])
def sabr_calibrate(p):
    f, t, b = pos(p, "forward", "Forward"), pos(p, "expiry", "Expiry"), num(p, "beta", "Beta", lo=0, hi=1)
    ks = numbers(p, "strikes", "Strikes", min_len=4)
    vs = numbers(p, "vols", "Market implied vols", min_len=4)
    if len(ks) != len(vs):
        raise InputError(f"{len(ks)} strikes but {len(vs)} volatilities")
    if any(v <= 0 for v in vs) or any(k <= 0 for k in ks):
        raise InputError("Strikes and volatilities must be positive")
    order = np.argsort(ks)
    ks, vs = [ks[i] for i in order], [vs[i] for i in order]
    atm = float(np.interp(f, ks, vs))
    interp = ql.SABRInterpolation(ks, vs, t, f, atm * f ** (1 - b), b, 0.3, 0.0, False, True, False, False)
    interp(f, True)  # calibrates
    a, nu, rho = interp.alpha(), interp.nu(), interp.rho()
    fit = [ql.sabrVolatility(k, f, t, a, b, nu, rho) for k in ks]
    err = [(x - y) * 1e4 for x, y in zip(fit, vs)]
    return {"values": [val("Alpha", a, 5), val("Beta (held)", b, 2), val("Nu", nu, 4), val("Rho", rho, 4),
                       val("RMS error (vol bp)", math.sqrt(sum(e * e for e in err) / len(err)), 2),
                       val("Largest error (vol bp)", max(abs(e) for e in err), 2)],
            "table": table("Fit", ["Strike", "Market %", "SABR %", "Error (bp)"],
                           [[k, round(v * 100, 4), round(x * 100, 4), round(e, 2)]
                            for k, v, x, e in zip(ks, vs, fit, err)]),
            "chart": chart("Market vs SABR", "Strike", "Implied volatility",
                           [("Market", ks, [v * 100 for v in vs]), ("SABR fit", ks, [v * 100 for v in fit])],
                           y_unit="%")}


@endpoint("volatility/svi/calibrate", "Volatility", "SVI calibration",
          "Fits Gatheral's raw SVI, total variance w(k) = a + b(ρ(k−m) + √((k−m)² + σ²)) in log-moneyness, "
          "to one expiry's implied volatilities.",
          [P("forward", "Forward", "number", 100.0), P("expiry", "Expiry (years)", "number", 1.0), _STRIKES,
           P("vols", "Market implied vols", "numbers", "0.262, 0.245, 0.229, 0.215, 0.203, 0.194, 0.188, 0.185, 0.184",
             "Decimals, one per strike")])
def svi_calibrate(p):
    f, t = pos(p, "forward", "Forward"), pos(p, "expiry", "Expiry")
    ks = numbers(p, "strikes", "Strikes", min_len=5)
    vs = numbers(p, "vols", "Market implied vols", min_len=5)
    if len(ks) != len(vs):
        raise InputError(f"{len(ks)} strikes but {len(vs)} volatilities")
    if any(v <= 0 for v in vs) or any(k <= 0 for k in ks):
        raise InputError("Strikes and volatilities must be positive")
    k = np.log(np.asarray(ks) / f)
    w = np.asarray(vs) ** 2 * t

    def svi(x, kk):
        a, b, rho, m, sig = x
        return a + b * (rho * (kk - m) + np.sqrt((kk - m) ** 2 + sig * sig))

    x0 = [float(w.min()) * 0.5, 0.1, -0.3, 0.0, 0.1]
    lo, hi = [-1.0, 1e-6, -0.999, -2.0, 1e-4], [float(w.max()) * 2 + 1, 5.0, 0.999, 2.0, 2.0]
    res = least_squares(lambda x: svi(x, k) - w, x0, bounds=(lo, hi))
    a, b, rho, m, sig = res.x
    fit = np.sqrt(np.maximum(svi(res.x, k), 0.0) / t)
    err = (fit - np.asarray(vs)) * 1e4
    min_var = a + b * sig * math.sqrt(1 - rho * rho)
    dense = np.linspace(k.min() - 0.1, k.max() + 0.1, 60)
    dense_k = (f * np.exp(dense)).tolist()
    return {"values": [val("a", a, 6), val("b", b, 6), val("ρ", rho, 4), val("m", m, 4), val("σ", sig, 4),
                       val("RMS error (vol bp)", float(np.sqrt(np.mean(err ** 2))), 2),
                       val("Minimum total variance ≥ 0", "yes" if min_var >= 0 else "no")],
            "table": table("Fit", ["Strike", "Market %", "SVI %", "Error (bp)"],
                           [[x, round(v * 100, 4), round(y * 100, 4), round(e, 2)]
                            for x, v, y, e in zip(ks, vs, fit.tolist(), err.tolist())]),
            "chart": chart("Market vs SVI", "Strike", "Implied volatility",
                           [("Market", ks, [v * 100 for v in vs]),
                            ("SVI fit", dense_k, (np.sqrt(np.maximum(svi(res.x, dense), 0) / t) * 100).tolist())],
                           y_unit="%"),
            "notes": [] if min_var >= 0 else ["The fitted total variance goes negative somewhere: "
                                              "the slice admits arbitrage."]}
