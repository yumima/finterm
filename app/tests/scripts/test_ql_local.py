#!/usr/bin/env python3
"""QUANTLIB screen's local engine (scripts/ql_local): every endpoint runs on its own defaults and
returns a well-formed result, and the numbers meet identities with known answers.

77 = skipped when the QuantLib package is not installed in this Python.
"""
import json
import math
import os
import subprocess
import sys

SCRIPTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "scripts")
sys.path.insert(0, SCRIPTS)

try:
    import QuantLib  # noqa: F401
    import scipy  # noqa: F401
except ImportError:
    print("SKIP: QuantLib / scipy not importable")
    sys.exit(77)

from ql_local import cli  # noqa: E402
from ql_local.registry import ENDPOINTS, GROUPS, defaults  # noqa: E402

FAILURES = []


def check(cond, msg):
    if not cond:
        FAILURES.append(msg)


def run(endpoint, **overrides):
    params = defaults(ENDPOINTS[endpoint])
    params.update(overrides)
    r = cli.run(endpoint, params)
    if not r.get("success"):
        FAILURES.append(f"{endpoint} failed: {r.get('error')}")
        return {}
    return r


def value(r, label_start):
    for v in r.get("values", []):
        if v["label"].startswith(label_start):
            return v["value"]
    FAILURES.append(f"{r.get('endpoint')}: no value '{label_start}'")
    return float("nan")


def close(a, b, tol, msg):
    check(isinstance(a, (int, float)) and abs(a - b) <= tol, f"{msg}: {a} vs {b} (±{tol})")


# ── Every endpoint, on its defaults: the shape the screen reads ──────────────
cli._load()
check(len(ENDPOINTS) >= 40, f"only {len(ENDPOINTS)} endpoints registered")
for eid, entry in ENDPOINTS.items():
    check(entry["group"] in GROUPS, f"{eid}: group {entry['group']}")
    check(entry["summary"] and entry["name"], f"{eid}: no name / summary")
    for prm in entry["params"]:
        if prm["type"] == "choice":
            check(prm["default"] in prm.get("choices", []), f"{eid}.{prm['name']}: default not among choices")
    r = cli.run(eid, defaults(entry))
    if not r.get("success"):
        FAILURES.append(f"{eid} fails on its own defaults: {r.get('error')}")
        continue
    json.dumps(r, allow_nan=False)  # NaN never reaches the screen
    check(r.get("values"), f"{eid}: no values")
    for v in r.get("values", []):
        check({"label", "value"} <= set(v), f"{eid}: value without label/value")
    if "table" in r:
        t = r["table"]
        check(all(len(row) == len(t["columns"]) for row in t["rows"]), f"{eid}: ragged table")
    if "chart" in r:
        for s in r["chart"]["series"]:
            check(len(s["x"]) == len(s["y"]) and len(s["x"]) > 1, f"{eid}: chart series {s['name']} malformed")

# ── Known answers and identities ─────────────────────────────────────────────
# Hull's textbook case: S=K=100? Use S=100, K=105, r=5%, σ=20%, T=1 → call 8.0214
r = run("pricing/bs/price", spot=100, strike=105, risk_free_rate=0.05, volatility=0.2, time_to_maturity=1,
        option_type="call", dividend_yield=0)
close(value(r, "Price"), 8.0214, 5e-4, "Black-Scholes call")
call = value(r, "Price")
put = value(run("pricing/bs/price", option_type="put", spot=100, strike=105, risk_free_rate=0.05,
                volatility=0.2, time_to_maturity=1, dividend_yield=0), "Price")
close(call - put, 100 - 105 * math.exp(-0.05), 1e-9, "put-call parity")

iv = value(run("pricing/bs/implied-vol", market_price=call, spot=100, strike=105, risk_free_rate=0.05,
               time_to_maturity=1, option_type="call", dividend_yield=0), "Implied volatility")
close(iv, 20.0, 1e-6, "implied vol round trip (%)")
bad = cli.run("pricing/bs/implied-vol", dict(defaults(ENDPOINTS["pricing/bs/implied-vol"]), market_price=200))
check(not bad["success"] and bad["error_kind"] == "input", "an impossible price must be an input error")

r = run("pricing/barrier", barrier_type="up-and-out", rebate=0)
close(value(r, "up-and-in + up-and-out"), value(r, "Plain European"), 1e-8, "knock-in + knock-out = vanilla")

r = run("pricing/american", option_type="call", dividend_yield=0, method="binomial (CRR)", steps=800)
close(value(r, "Early-exercise premium"), 0.0, 5e-3, "American call, no dividend: no early-exercise premium")
r = run("pricing/american", option_type="put")
check(value(r, "Early-exercise premium") > 0.1, "American put carries an early-exercise premium")

close(value(run("models/merton/price", jump_intensity=0), "Jump premium"), 0.0, 1e-9, "Merton with no jumps = BS")

r = run("pricing/asian", average="arithmetic")
check(value(r, "Price") < value(r, "Plain European"), "averaging lowers the price")

# Bond: the cash flows' present values add up to the dirty price
dirty = value(run("instruments/bond/price"), "Dirty price")
close(value(run("instruments/bond/cashflows"), "Present value"), dirty, 1e-6, "cash flows sum to the dirty price")
# Price → yield → price
clean = value(run("instruments/bond/price", **{"yield": 0.05}), "Clean price")
close(value(run("instruments/bond/yield", clean_price=clean), "Yield to maturity"), 5.0, 1e-6, "bond yield round trip")
# A bond priced at par yields its coupon (on a coupon date)
r = run("instruments/bond/yield", issue_date="2024-02-15", settlement_date="2026-02-17",
        maturity_date="2034-02-15", coupon_rate=0.04, clean_price=100.0)
close(value(r, "Yield to maturity"), 4.0, 5e-3, "par bond yields its coupon")

# Swap struck at its own par rate is worth nothing
par = value(run("instruments/swap/irs"), "Par (fair) fixed rate") / 100
close(value(run("instruments/swap/irs", fixed_rate=par), "Value"), 0.0, 1.0, "IRS at par rate has zero value")
check(value(run("instruments/swap/irs", side="pay fixed"), "DV01") > 0, "paying fixed gains when rates rise")

# CDS at coupon = par spread: upfront ≈ 0 and the fair spread is the quote
r = run("instruments/cds", par_spread_bps=100, coupon_bps=100)
close(value(r, "Fair spread"), 100.0, 0.5, "CDS reprices its par spread (bp)")
check(abs(value(r, "Upfront (% of notional)")) < 0.05, "CDS at par: upfront ≈ 0")

close(value(run("solver/irr", cashflows="-100, 110", dates=""), "IRR"), 10.0, 1e-8, "IRR of -100, 110")
close(value(run("solver/irr", cashflows="-100, 110", dates="2025-01-01, 2026-01-01"), "XIRR"), 10.0, 1e-8,
      "XIRR over 365 days")

r = run("instruments/tbill", face=100, days=91, discount_rate=0.04)
close(value(r, "Price"), 100 * (1 - 0.04 * 91 / 360), 1e-9, "T-bill price")

# Curves: the bootstrap reprices every quote; NS fits its own curve exactly
r = run("curves/bootstrap")
quotes = [float(x) for x in defaults(ENDPOINTS["curves/bootstrap"])["rates"].split(",")]
for row, q in zip(r.get("table", {}).get("rows", []), quotes):
    close(row[-1], q * 100, 1e-4, f"bootstrap reprices {row[0]}")
ts = [0.5, 1, 2, 3, 5, 7, 10, 20, 30]
b0, b1, b2, tau = 0.045, -0.01, 0.02, 2.0
ys = [b0 + b1 * (1 - math.exp(-t / tau)) / (t / tau) + b2 * ((1 - math.exp(-t / tau)) / (t / tau) - math.exp(-t / tau))
      for t in ts]
r = run("curves/nelson-siegel", maturities=ts, yields=ys)
close(value(r, "RMS error"), 0.0, 0.01, "Nelson-Siegel fits an exact NS curve")
close(value(r, "β0"), b0, 1e-4, "Nelson-Siegel recovers β0")

# SABR calibration recovers the parameters that made the smile
import QuantLib as ql  # noqa: E402
ks = [70, 80, 90, 100, 110, 120, 130]
vols = [ql.sabrVolatility(k, 100.0, 1.0, 2.0, 0.5, 0.5, -0.4) for k in ks]
r = run("volatility/sabr/calibrate", strikes=ks, vols=vols, forward=100, expiry=1, beta=0.5)
close(value(r, "Rho"), -0.4, 0.01, "SABR recovers rho")
close(value(r, "Nu"), 0.5, 0.01, "SABR recovers nu")

# Calendars: a known US holiday and a T+2 across a weekend
r = run("scheduling/business-day", calendar="United States (NYSE)", date="2026-07-03")
check(str(value(r, "Business day")).startswith("no"), "2026-07-03 (Independence Day observed) is an NYSE holiday")
r = run("scheduling/add-business-days", calendar="United States (NYSE)", date="2026-12-24", days=2)
check(value(r, "Result") == "2026-12-29", f"T+2 from 2026-12-24 over Christmas: {value(r, 'Result')}")

# The CLI: catalog lists every endpoint; a bad endpoint and bad JSON are input errors, not crashes
# ── Any day: weekends, holidays and a new year (every default still runs) ────
import datetime as _dt  # noqa: E402
from ql_local import common  # noqa: E402
for day in (_dt.date(2026, 12, 19), _dt.date(2026, 12, 25), _dt.date(2027, 1, 1), _dt.date(2027, 7, 4)):
    common.PINNED_TODAY = day
    for eid, entry in ENDPOINTS.items():
        r = cli.run(eid, defaults(entry))
        check(r.get("success"), f"{eid} fails on {day} ({day:%a}): {r.get('error')}")
common.PINNED_TODAY = None

# ── Bonds: prices per 100 whatever the face; a zero-coupon's cash flows ──────
B = {"settlement_date": "2026-12-18"}
y100 = value(run("instruments/bond/yield", **B), "Yield")
y1000 = value(run("instruments/bond/yield", face=1000, **B), "Yield")
close(y1000, y100, 1e-9, "yield from a price per 100 does not depend on the face")
d100 = value(run("instruments/bond/price", face=1000, **B), "Dirty price (per 100)")
cf = run("instruments/bond/cashflows", face=1000, **B)
close(value(cf, "Dirty price (per 100)"), d100, 1e-6, "cash flows per 100 = the price per 100 (face 1000)")
close(value(cf, "Present value"), d100 * 10, 1e-4, "cash flows in money = 10 x per 100 (face 1000)")
z = run("instruments/bond/cashflows", coupon_rate=0.0, **B)
check(value(z, "Payments left") == 1, "a zero-coupon bond has one payment left")
close(value(z, "Dirty price (per 100)"), value(run("instruments/bond/price", coupon_rate=0.0, **B), "Dirty price"),
      1e-6, "zero-coupon cash flows = its price")

# ── IRR over many periods (a bracket near -100% underflows) ─────────────────
loan = [-10000.0] + [100.0] * 120
r = run("solver/irr", cashflows=", ".join(f"{c:g}" for c in loan))
irr_m = value(r, "IRR") / 100
close(sum(c / (1 + irr_m) ** t for t, c in enumerate(loan)), 0.0, 1e-3, "121-period IRR solves NPV = 0")

# ── A click stays quick: Asian paths x observations is capped ────────────────
r = cli.run("pricing/asian", dict(defaults(ENDPOINTS["pricing/asian"]), average="arithmetic", paths=1_000_000,
                                  fixings=100))
check(not r.get("success") and r.get("error_kind") == "input", f"a 1e8 Asian is not refused: {r.get('error')}")

out = subprocess.run([sys.executable, os.path.join(SCRIPTS, "ql_local", "cli.py"), "catalog"],
                     capture_output=True, text=True, timeout=120)
cat = json.loads(out.stdout)
check(cat["success"] and len(cat["endpoints"]) == len(ENDPOINTS), "catalog lists every endpoint")
check(all("fn" not in e for e in cat["endpoints"]), "catalog leaks a function")
out = subprocess.run([sys.executable, os.path.join(SCRIPTS, "ql_local", "cli.py"), "run", "nope/nope", "{}"],
                     capture_output=True, text=True, timeout=120)
check(json.loads(out.stdout)["error_kind"] == "input", "unknown endpoint is an input error")
out = subprocess.run([sys.executable, os.path.join(SCRIPTS, "ql_local", "cli.py"), "run", "pricing/bs/price",
                      "{bad"], capture_output=True, text=True, timeout=120)
check(json.loads(out.stdout)["error_kind"] == "input", "bad JSON is an input error")
out = subprocess.run([sys.executable, os.path.join(SCRIPTS, "ql_local", "cli.py"), "run", "pricing/bs/price",
                      '{"vol": 0.5}'], capture_output=True, text=True, timeout=120)
stray = json.loads(out.stdout)
check(stray["error_kind"] == "input" and "'vol'" in stray["error"], f"a stray input name is refused: {stray}")

if FAILURES:
    print("FAIL:\n  " + "\n  ".join(FAILURES))
    sys.exit(1)
print(f"OK: {len(ENDPOINTS)} endpoints run on their defaults; pricing, bond, swap, CDS, curve, SABR and "
      "calendar identities hold")
