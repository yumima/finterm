"""Bonds and rates: fixed-rate bonds (price, yield, cash flows, z-spread), zero-coupon bonds,
interest-rate swaps, FRAs, FX forwards, CDS, T-bills, IRR / XIRR."""
from __future__ import annotations

import datetime as _dt
import math

import QuantLib as ql
from scipy.optimize import brentq

from .common import (FREQUENCIES, InputError, chart, choice, date, day_count, flat_curve, frequency,
                     integer, iso, num, numbers, pct, pos, set_today, table, texts, val, zero_curve)
from .registry import P, endpoint

_BOND = [
    P("issue_date", "Issue date", "date", "2024-02-15", "Coupons run from here"),
    P("maturity_date", "Maturity date", "date", "2034-02-15"),
    P("settlement_date", "Settlement date", "date", "", "Blank = today"),
    P("coupon_rate", "Coupon rate", "number", 0.04, "Annual, as a decimal"),
    P("frequency", "Coupon frequency", "choice", "Semiannual", choices=list(FREQUENCIES)),
    P("day_count", "Day count", "choice", "ACT/ACT (ICMA, bonds)",
      choices=["ACT/ACT (ICMA, bonds)", "30/360 (Bond basis)", "ACT/360", "ACT/365F"]),
    P("face", "Face value", "number", 100.0,
      "Money amounts (cash flows, value, DV01) are for this face; prices are per 100 of face, as quoted"),
]
_CURVE = [P("curve_times", "Curve maturities (years)", "numbers", "0.25, 0.5, 1, 2, 3, 5, 7, 10, 20, 30"),
          P("curve_rates", "Zero rates", "numbers", "0.043, 0.042, 0.040, 0.038, 0.0375, 0.038, 0.039, 0.041, 0.045, 0.046",
            "Continuously compounded decimals, one per maturity")]


def _bond(p):
    issue, mat = date(p, "issue_date", "Issue date"), date(p, "maturity_date", "Maturity date")
    settle = date(p, "settlement_date", "Settlement date")
    if not issue < mat:
        raise InputError("The issue date must be before maturity")
    if not issue <= settle < mat:
        raise InputError(f"Settlement {iso(settle)} must be on or after issue and before maturity")
    set_today(settle)
    freq = frequency(p)
    dc = day_count(p, default="ACT/ACT (ICMA, bonds)")
    cal = ql.UnitedStates(ql.UnitedStates.GovernmentBond)
    sched = ql.Schedule(issue, mat, ql.Period(freq), cal, ql.Unadjusted, ql.Unadjusted,
                        ql.DateGeneration.Backward, False)
    face = pos(p, "face", "Face value")
    bond = ql.FixedRateBond(0, face, sched, [num(p, "coupon_rate", "Coupon rate", lo=0.0)], dc)
    return bond, settle, dc, freq, face


def _analytics(bond, y, dc, freq, settle, face):
    # QuantLib quotes cleanPrice / dirtyPrice per 100 of face whatever the face (and bondYield reads
    # a price the same way); money amounts come from the cash flows, in units of the face.
    rate = ql.InterestRate(y, dc, ql.Compounded, freq)
    clean = bond.cleanPrice(y, dc, ql.Compounded, freq, settle)
    dirty = bond.dirtyPrice(y, dc, ql.Compounded, freq, settle)
    return [val("Clean price (per 100)", clean, 4), val("Dirty price (per 100)", dirty, 4),
            val("Accrued interest (per 100)", dirty - clean, 4), val(f"Value of {face:g} face", dirty * face / 100, 2),
            pct("Yield to maturity", y, 4),
            val("Macaulay duration (years)", ql.BondFunctions.duration(bond, rate, ql.Duration.Macaulay, settle), 4),
            val("Modified duration", ql.BondFunctions.duration(bond, rate, ql.Duration.Modified, settle), 4),
            val("Convexity", ql.BondFunctions.convexity(bond, rate, settle), 4),
            val(f"DV01 (per {face:g} face, 1bp)", -ql.BondFunctions.basisPointValue(bond, rate, settle), 5)]


def _price_yield_chart(bond, y, dc, freq, settle):
    ys = [max(0.0001, y - 0.04 + 0.08 * i / 40) for i in range(41)]
    return chart("Price against yield", "Yield", "Clean price (per 100)",
                 [("Clean price", [v * 100 for v in ys], [bond.cleanPrice(v, dc, ql.Compounded, freq, settle)
                                                           for v in ys])])


@endpoint("instruments/bond/price", "Bonds & Rates", "Bond price from yield",
          "Clean and dirty price, accrued interest, duration, convexity and DV01 of a fixed-rate bond at a yield "
          "(compounded at the coupon frequency).",
          _BOND + [P("yield", "Yield to maturity", "number", 0.045)])
def bond_price(p):
    bond, settle, dc, freq, face = _bond(p)
    y = num(p, "yield", "Yield", lo=-0.5, hi=5)
    return {"values": _analytics(bond, y, dc, freq, settle, face),
            "chart": _price_yield_chart(bond, y, dc, freq, settle),
            "notes": ["The price-yield curve bends (convexity): a rate fall lifts the price more than the "
                      "same rise lowers it."]}


@endpoint("instruments/bond/yield", "Bonds & Rates", "Bond yield from price",
          "The yield to maturity that a clean price implies, with the same analytics.",
          _BOND + [P("clean_price", "Clean price (per 100)", "number", 97.5, "Per 100 of face, as quoted")])
def bond_yield(p):
    bond, settle, dc, freq, face = _bond(p)
    price = pos(p, "clean_price", "Clean price")
    y = bond.bondYield(ql.BondPrice(price, ql.BondPrice.Clean), dc, ql.Compounded, freq, settle)
    return {"values": _analytics(bond, y, dc, freq, settle, face),
            "chart": _price_yield_chart(bond, y, dc, freq, settle)}


@endpoint("instruments/bond/cashflows", "Bonds & Rates", "Bond cash flows",
          "Every coupon and the redemption still to be paid after settlement, with its present value at a yield.",
          _BOND + [P("yield", "Yield to maturity", "number", 0.045)])
def bond_cashflows(p):
    bond, settle, dc, freq, face = _bond(p)
    y = num(p, "yield", "Yield", lo=-0.5, hi=5)
    rate = ql.InterestRate(y, dc, ql.Compounded, freq)
    # Each flow's present value as the bond's own yield maths sees it: NPV of the leg up to and
    # including it, less the leg before it (a coupon's time is counted in coupon periods, which a
    # flow discounted on its own would lose under ACT/ACT ICMA).
    # A zero coupon (rate 0) stays in the leg - it carries the coupon period the later flows are
    # timed by - but is not a payment, so it gets no row.
    flows = [cf for cf in bond.cashflows() if cf.date() > settle]
    rows, total, prev = [], 0.0, 0.0
    for i, cf in enumerate(flows):
        cum = ql.CashFlows.npv(ql.Leg(flows[:i + 1]), rate, False, settle)
        pv, prev = cum - prev, cum
        total += pv
        if cf.amount() != 0:
            rows.append([iso(cf.date()), round(cf.amount(), 6), round(pv / cf.amount(), 6), round(pv, 6)])
    return {"values": [val("Payments left", len(rows)), val("Present value", total, 2),
                       val("Dirty price (per 100)", total * 100 / face, 4)],
            "table": table("Cash flows", ["Date", "Amount", "Discount factor", "Present value"], rows)}


@endpoint("instruments/bond/z-spread", "Bonds & Rates", "Bond z-spread",
          "The constant spread over a zero curve that discounts the bond's cash flows to its price.",
          _BOND + [P("clean_price", "Clean price (per 100)", "number", 97.5, "Per 100 of face, as quoted")] + _CURVE)
def bond_z_spread(p):
    bond, settle, dc, freq, face = _bond(p)
    price = pos(p, "clean_price", "Clean price")
    curve = zero_curve(settle, numbers(p, "curve_times", "Curve maturities"), numbers(p, "curve_rates", "Zero rates"))
    z = ql.BondFunctions.zSpread(bond, ql.BondPrice(price, ql.BondPrice.Clean), curve.currentLink(),
                                 ql.Actual365Fixed(), ql.Continuous, ql.Annual, settle)
    y = bond.bondYield(ql.BondPrice(price, ql.BondPrice.Clean), dc, ql.Compounded, freq, settle)
    return {"values": [val("Z-spread (bp)", z * 1e4, 2), pct("Yield to maturity", y, 4)]}


@endpoint("instruments/bond/zero-coupon", "Bonds & Rates", "Zero-coupon bond",
          "Price of a bond that pays only its face value at maturity, and the yield in other compoundings.",
          [P("face", "Face value", "number", 100.0), P("yield", "Yield", "number", 0.045),
           P("years", "Years to maturity", "number", 10.0),
           P("compounding", "Yield compounding", "choice", "Semiannual",
             choices=["Annual", "Semiannual", "Quarterly", "Monthly", "Continuous"])])
def zero_coupon(p):
    face, y, t = pos(p, "face", "Face value"), num(p, "yield", "Yield", lo=-0.5, hi=5), pos(p, "years", "Years")
    comp = choice(p, "compounding", ["Annual", "Semiannual", "Quarterly", "Monthly", "Continuous"], "Compounding")
    rate = (ql.InterestRate(y, ql.Actual365Fixed(), ql.Continuous, ql.Annual) if comp == "Continuous" else
            ql.InterestRate(y, ql.Actual365Fixed(), ql.Compounded, FREQUENCIES[comp]))
    df = rate.discountFactor(t)
    cont = rate.equivalentRate(ql.Continuous, ql.Annual, t).rate()
    annual = rate.equivalentRate(ql.Compounded, ql.Annual, t).rate()
    return {"values": [val("Price", face * df, 4), val("Discount factor", df, 6), pct("Continuous yield", cont, 4),
                       pct("Annual-compounded yield", annual, 4),
                       val("Modified duration", t / (1 + y / ({"Annual": 1, "Semiannual": 2, "Quarterly": 4,
                                                               "Monthly": 12}.get(comp, 1e12))), 4)]}


@endpoint("instruments/swap/irs", "Bonds & Rates", "Interest-rate swap",
          "Value, par rate and DV01 of a fixed-for-floating swap, fixed and floating legs discounted and "
          "projected on one zero curve (single-curve).",
          [P("notional", "Notional", "number", 10_000_000.0), P("fixed_rate", "Fixed rate", "number", 0.04),
           P("tenor_years", "Tenor (years)", "int", 5),
           P("side", "You", "choice", "pay fixed", choices=["pay fixed", "receive fixed"]),
           P("fixed_frequency", "Fixed leg frequency", "choice", "Semiannual", choices=list(FREQUENCIES)),
           P("float_frequency", "Floating leg frequency", "choice", "Quarterly", choices=list(FREQUENCIES))] + _CURVE)
def irs(p):
    cal = ql.UnitedStates(ql.UnitedStates.SOFR)
    # On a weekend or holiday the first floating rate would fix on a day already past, which only a
    # stored history of fixings could answer: value as of the last business day instead.
    today = set_today(calendar=cal)
    n, k = pos(p, "notional", "Notional"), num(p, "fixed_rate", "Fixed rate")
    years = integer(p, "tenor_years", "Tenor", lo=1, hi=50)
    payer = choice(p, "side", ["pay fixed", "receive fixed"], "You") == "pay fixed"
    curve = zero_curve(today, numbers(p, "curve_times", "Curve maturities"), numbers(p, "curve_rates", "Zero rates"))
    ffix = frequency(p, "fixed_frequency", "Semiannual")
    fflt = frequency(p, "float_frequency", "Quarterly")

    def build(handle):
        index = ql.IborIndex("Floating", ql.Period(fflt), 2, ql.USDCurrency(), cal, ql.ModifiedFollowing, False,
                             ql.Actual360(), handle)
        start = cal.advance(today, 2, ql.Days)
        end = cal.advance(start, years, ql.Years)
        fsch = ql.Schedule(start, end, ql.Period(ffix), cal, ql.ModifiedFollowing, ql.ModifiedFollowing,
                           ql.DateGeneration.Forward, False)
        lsch = ql.Schedule(start, end, ql.Period(fflt), cal, ql.ModifiedFollowing, ql.ModifiedFollowing,
                           ql.DateGeneration.Forward, False)
        sw = ql.VanillaSwap(ql.Swap.Payer if payer else ql.Swap.Receiver, n, fsch, k,
                            ql.Thirty360(ql.Thirty360.BondBasis), lsch, index, 0.0, ql.Actual360())
        sw.setPricingEngine(ql.DiscountingSwapEngine(handle))
        return sw

    sw = build(curve)
    bumped = ql.YieldTermStructureHandle(ql.ZeroSpreadedTermStructure(curve, ql.QuoteHandle(ql.SimpleQuote(1e-4))))
    dv01 = build(bumped).NPV() - sw.NPV()
    return {"values": [val("Value (to you)", sw.NPV(), 2), pct("Par (fair) fixed rate", sw.fairRate(), 4),
                       val("Fixed leg value", sw.fixedLegNPV(), 2), val("Floating leg value", sw.floatingLegNPV(), 2),
                       val("DV01 (+1bp parallel)", dv01, 2)],
            "notes": ["Paying fixed gains when rates rise: its DV01 is positive."]}


@endpoint("instruments/fra", "Bonds & Rates", "Forward rate agreement",
          "Forward rate between two dates from a zero curve, and the value of an FRA struck at a rate.",
          [P("notional", "Notional", "number", 10_000_000.0), P("start_months", "Starts in (months)", "int", 3),
           P("end_months", "Ends in (months)", "int", 6), P("fra_rate", "Contract rate", "number", 0.042),
           P("side", "You", "choice", "pay fixed", choices=["pay fixed", "receive fixed"])] + _CURVE)
def fra(p):
    today = set_today()
    n, k = pos(p, "notional", "Notional"), num(p, "fra_rate", "Contract rate")
    m1, m2 = integer(p, "start_months", "Start", lo=0, hi=600), integer(p, "end_months", "End", lo=1, hi=600)
    if m2 <= m1:
        raise InputError("The FRA must end after it starts")
    curve = zero_curve(today, numbers(p, "curve_times", "Curve maturities"), numbers(p, "curve_rates", "Zero rates"))
    d1, d2 = today + ql.Period(m1, ql.Months), today + ql.Period(m2, ql.Months)
    tau = ql.Actual360().yearFraction(d1, d2)
    fwd = (curve.discount(d1) / curve.discount(d2) - 1) / tau
    sign = 1 if choice(p, "side", ["pay fixed", "receive fixed"], "You") == "pay fixed" else -1
    value = sign * n * tau * (fwd - k) * curve.discount(d2)
    return {"values": [pct("Forward rate (ACT/360, simple)", fwd, 4), val("Value (to you)", value, 2),
                       val("Accrual (years)", tau, 4)]}


@endpoint("instruments/fx/forward", "Bonds & Rates", "FX forward",
          "The forward exchange rate from covered interest parity, and forward points.",
          [P("spot", "Spot rate", "number", 1.10, "Domestic per unit of foreign"),
           P("domestic_rate", "Domestic rate", "number", 0.045), P("foreign_rate", "Foreign rate", "number", 0.025),
           P("days", "Days to delivery", "int", 90),
           P("domestic_basis", "Domestic day basis", "choice", "360", choices=["360", "365"]),
           P("foreign_basis", "Foreign day basis", "choice", "360", choices=["360", "365"])])
def fx_forward(p):
    s, rd, rf = pos(p, "spot", "Spot rate"), num(p, "domestic_rate", "Domestic rate"), num(p, "foreign_rate",
                                                                                           "Foreign rate")
    days = integer(p, "days", "Days", lo=1, hi=36500)
    bd = int(choice(p, "domestic_basis", ["360", "365"], "Domestic basis"))
    bf = int(choice(p, "foreign_basis", ["360", "365"], "Foreign basis"))
    f = s * (1 + rd * days / bd) / (1 + rf * days / bf)
    return {"values": [val("Forward rate", f, 6), val("Forward points (×10,000)", (f - s) * 1e4, 2),
                       pct("Annualised premium", (f / s - 1) * 365 / days, 3)],
            "notes": ["Simple money-market interest on each currency, as the interbank market quotes it."]}


@endpoint("instruments/cds", "Bonds & Rates", "Credit default swap",
          "Prices a CDS paying a running coupon against a par spread: implied hazard rate, survival "
          "probability, the upfront the protection buyer pays, and the risky annuity.",
          [P("notional", "Notional", "number", 10_000_000.0), P("par_spread_bps", "Par spread (bp)", "number", 150.0),
           P("coupon_bps", "Running coupon (bp)", "number", 100.0, "100 or 500 on standard contracts"),
           P("recovery", "Recovery rate", "number", 0.40), P("years", "Maturity (years)", "int", 5),
           P("risk_free_rate", "Risk-free rate", "number", 0.04)])
def cds(p):
    today = set_today()
    n = pos(p, "notional", "Notional")
    spread, coupon = pos(p, "par_spread_bps", "Par spread") / 1e4, num(p, "coupon_bps", "Coupon", lo=0) / 1e4
    rec = num(p, "recovery", "Recovery rate", lo=0, hi=0.99)
    years = integer(p, "years", "Maturity", lo=1, hi=30)
    disc = flat_curve(today, num(p, "risk_free_rate", "Risk-free rate"))
    cal = ql.WeekendsOnly()
    helper = ql.SpreadCdsHelper(spread, ql.Period(years, ql.Years), 0, cal, ql.Quarterly, ql.Following,
                                ql.DateGeneration.CDS2015, ql.Actual360(), rec, disc)
    hz = ql.PiecewiseFlatHazardRate(0, cal, [helper], ql.Actual365Fixed())
    hz.enableExtrapolation()
    handle = ql.DefaultProbabilityTermStructureHandle(hz)
    # The standard contract, as the helper prices it: rolls to the next IMM date, accrual settled
    # and paid at default, last period ACT/360 counting its final day.
    end = ql.cdsMaturity(today, ql.Period(years, ql.Years), ql.DateGeneration.CDS2015)
    sched = ql.Schedule(today, end, ql.Period(ql.Quarterly), cal, ql.Following, ql.Unadjusted,
                        ql.DateGeneration.CDS2015, False)
    c = ql.CreditDefaultSwap(ql.Protection.Buyer, n, coupon, sched, ql.Following, ql.Actual360(), True, True,
                             today, ql.FaceValueClaim(), ql.Actual360(True))
    c.setPricingEngine(ql.MidPointCdsEngine(handle, rec, disc))
    surv = hz.survivalProbability(end)
    hazard = hz.hazardRate(today + ql.Period(1, ql.Years))
    # couponLegBPS: the coupon leg's value per 1bp of coupon, in currency; per unit of notional and
    # per unit of rate it is the risky annuity, in years.
    risky_annuity = abs(c.couponLegBPS()) / (n * 1e-4)
    times = [i / 4 for i in range(1, 4 * years + 1)]
    return {"values": [val("Upfront (buyer pays)", c.NPV(), 2), pct("Upfront (% of notional)", c.NPV() / n, 3),
                       val("Fair spread (bp)", c.fairSpread() * 1e4, 2), pct("Hazard rate", hazard, 3),
                       pct(f"Survival to {years}y", surv, 2), pct(f"Default by {years}y", 1 - surv, 2),
                       val("Risky annuity (years)", risky_annuity, 4)],
            "chart": chart("Survival probability", "Years", "Survival", [
                ("Survival", times, [hz.survivalProbability(today + int(round(t * 365))) * 100 for t in times])],
                y_unit="%"),
            "notes": ["Hazard ≈ spread / (1 − recovery): the market's default intensity, not a rating."]}


@endpoint("instruments/tbill", "Bonds & Rates", "Treasury bill",
          "Price of a discount bill from its quoted discount rate, and the money-market and "
          "bond-equivalent yields.",
          [P("face", "Face value", "number", 100.0), P("days", "Days to maturity", "int", 91),
           P("discount_rate", "Discount rate (quoted)", "number", 0.042, "As a decimal")])
def tbill(p):
    face, d = pos(p, "face", "Face value"), num(p, "discount_rate", "Discount rate", lo=0, hi=1)
    t = integer(p, "days", "Days", lo=1, hi=366)
    price = face * (1 - d * t / 360)
    if price <= 0:
        raise InputError("That discount rate gives a non-positive price")
    mmy = (face - price) / price * 360 / t
    if t <= 182:
        bey = (face - price) / price * 365 / t
    else:  # Treasury's formula for bills past half a year: one coupon in between
        a, b, c = t / (2 * 365) - 0.25, t / 365, (price - face) / price
        bey = (-b + math.sqrt(b * b - 4 * a * c)) / (2 * a)
    return {"values": [val("Price", price, 6), pct("Money-market yield (ACT/360)", mmy, 4),
                       pct("Bond-equivalent yield", bey, 4)]}


@endpoint("solver/irr", "Bonds & Rates", "IRR / XIRR",
          "The internal rate of return of a series of cash flows: by period, or on dates (XIRR, ACT/365).",
          [P("cashflows", "Cash flows", "numbers", "-1000, 300, 320, 340, 360", "First is usually the outlay"),
           P("dates", "Dates (optional)", "texts", "", "YYYY-MM-DD, one per cash flow; blank = equal periods"),
           P("rate", "Discount rate for NPV", "number", 0.08)])
def irr(p):
    cfs = numbers(p, "cashflows", "Cash flows", min_len=2)
    if not (any(c < 0 for c in cfs) and any(c > 0 for c in cfs)):
        raise InputError("Cash flows need at least one negative and one positive amount")
    ds = texts(p, "dates", "Dates", default=[])
    if ds:
        if len(ds) != len(cfs):
            raise InputError(f"{len(cfs)} cash flows but {len(ds)} dates")
        try:
            dd = [_dt.date.fromisoformat(s) for s in ds]
        except ValueError as e:
            raise InputError(f"Dates must look like 2026-01-15 ({e})") from None
        times = [(x - dd[0]).days / 365.0 for x in dd]
    else:
        times = list(range(len(cfs)))

    def npv(r):
        """NaN where a discount factor overflows (a rate near -100% over many periods)."""
        try:
            v = math.fsum(c * math.exp(-t * math.log1p(r)) for c, t in zip(cfs, times))
        except OverflowError:
            return math.nan
        return v if math.isfinite(v) else math.nan

    hi = 1.0
    while npv(hi) > 0 and hi < 1e6:
        hi *= 2
    # From -50% toward -100% only as far as a sign change needs (and the numbers stay finite).
    lo = -0.5
    while not npv(lo) * npv(hi) <= 0:
        nxt = -1.0 + (1.0 + lo) / 10.0
        if math.isnan(npv(lo)) or math.isnan(npv(nxt)) or 1.0 + nxt < 1e-9:
            raise InputError("No rate between -100% and very large solves NPV = 0 for these cash flows")
        lo = nxt
    r = brentq(npv, lo, hi, xtol=1e-12)
    rate = num(p, "rate", "Discount rate", default=0.08, lo=-0.99)
    xs = [max(-0.5, r - 0.3) + i * 0.6 / 40 for i in range(41)]
    return {"values": [pct("IRR" if not ds else "XIRR", r, 4), val(f"NPV at {rate * 100:g}%", npv(rate), 2)],
            "chart": chart("NPV against the discount rate", "Discount rate", "NPV",
                           [("NPV", [x * 100 for x in xs], [npv(x) for x in xs])]),
            "notes": ["Where the line crosses zero is the IRR. Cash flows that change sign more than once can "
                      "have more than one."]}
