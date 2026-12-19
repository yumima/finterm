"""Options: Black-Scholes, Black-76, Bachelier, American, barrier, Asian, Heston, Merton jumps,
spread and exchange options, FX options."""
from __future__ import annotations

import math

import QuantLib as ql

from .common import (InputError, chart, choice, flat_curve, integer, maturity_from_years, num, numbers,
                     option_type, pct, pos, set_today, table, val)
from .registry import P, endpoint

_SPOT = P("spot", "Spot price", "number", 100.0, "Price of the underlying today")
_STRIKE = P("strike", "Strike", "number", 105.0)
_RATE = P("risk_free_rate", "Risk-free rate", "number", 0.05,
          "Continuously compounded, as a decimal: 0.05 = 5%")
_DIV = P("dividend_yield", "Dividend yield", "number", 0.0, "Continuous, as a decimal (0 = none)")
_VOL = P("volatility", "Volatility", "number", 0.20, "Annualised, as a decimal: 0.20 = 20%")
_T = P("time_to_maturity", "Time to maturity (years)", "number", 1.0, "0.5 = six months")
_TYPE = P("option_type", "Type", "choice", "call", choices=["call", "put"])


def _bs_inputs(p):
    return (pos(p, "spot", "Spot price"), pos(p, "strike", "Strike"), num(p, "risk_free_rate", "Risk-free rate"),
            num(p, "dividend_yield", "Dividend yield", default=0.0), pos(p, "volatility", "Volatility"),
            pos(p, "time_to_maturity", "Time to maturity"))


def _greeks_values(calc: ql.BlackCalculator, spot: float, t: float) -> list:
    """Per-unit Greeks in the units a desk quotes them: vega and rho per 1 point, theta per day."""
    return [val("Delta", calc.delta(spot), 4), val("Gamma", calc.gamma(spot), 5),
            val("Vega (per 1 vol point)", calc.vega(t) / 100.0, 4),
            val("Theta (per day)", calc.theta(spot, t) / 365.0, 4),
            val("Rho (per 1% rate)", calc.rho(t) / 100.0, 4)]


def _payoff_chart(kind: int, strike: float, spot: float, price_at) -> dict:
    """Value today vs payoff at expiry across spot: the curve a learner should see bend."""
    lo, hi = 0.5 * min(spot, strike), 1.5 * max(spot, strike)
    xs = [lo + (hi - lo) * i / 60 for i in range(61)]
    payoff = [max(x - strike, 0.0) if kind == ql.Option.Call else max(strike - x, 0.0) for x in xs]
    return chart("Value today vs payoff at expiry", "Spot", "Option value",
                 [("Value today", xs, [price_at(x) for x in xs]), ("Payoff at expiry", xs, payoff)])


@endpoint("pricing/bs/price", "Options", "Black-Scholes (European)",
          "Price and Greeks of a European option on a stock or index paying a continuous dividend "
          "yield (Black-Scholes-Merton), with the value curve against the payoff at expiry.",
          [_SPOT, _STRIKE, _RATE, _DIV, _VOL, _T, _TYPE])
def bs_price(p):
    s, k, r, q, sigma, t = _bs_inputs(p)
    kind = option_type(p)

    def calc_at(spot):
        fwd = spot * math.exp((r - q) * t)
        return ql.BlackCalculator(ql.PlainVanillaPayoff(kind, k), fwd, sigma * math.sqrt(t), math.exp(-r * t))

    calc = calc_at(s)
    fwd = s * math.exp((r - q) * t)
    d1 = (math.log(fwd / k) + 0.5 * sigma * sigma * t) / (sigma * math.sqrt(t))
    return {
        "values": [val("Price", calc.value(), 4)] + _greeks_values(calc, s, t) + [
            val("Forward", fwd, 4), val("d1", d1, 4), val("d2", d1 - sigma * math.sqrt(t), 4),
            pct("Probability of finishing in the money", calc.itmCashProbability(), 2)],
        "chart": _payoff_chart(kind, k, s, lambda x: calc_at(x).value()),
        "notes": ["Probability of finishing in the money is risk-neutral (N(d2) for a call), not a forecast."],
    }


@endpoint("pricing/bs/implied-vol", "Options", "Implied volatility",
          "The volatility that makes the Black-Scholes price equal a market price.",
          [_SPOT, _STRIKE, _RATE, _DIV, P("market_price", "Market price", "number", 8.0), _T, _TYPE])
def bs_implied_vol(p):
    s, k, t = pos(p, "spot", "Spot price"), pos(p, "strike", "Strike"), pos(p, "time_to_maturity",
                                                                         "Time to maturity")
    r, q = num(p, "risk_free_rate", "Risk-free rate"), num(p, "dividend_yield", "Dividend yield", default=0.0)
    price = pos(p, "market_price", "Market price")
    kind = option_type(p)
    fwd, disc = s * math.exp((r - q) * t), math.exp(-r * t)
    intrinsic = disc * max(fwd - k, 0.0) if kind == ql.Option.Call else disc * max(k - fwd, 0.0)
    upper = disc * fwd if kind == ql.Option.Call else disc * k
    if price <= intrinsic or price >= upper:
        raise InputError(f"A price of {price:g} is outside the no-arbitrage range ({intrinsic:.4f}, {upper:.4f}): "
                         "no volatility gives it")
    std = ql.blackFormulaImpliedStdDev(kind, k, fwd, price, disc, 0.0, 0.2 * math.sqrt(t), 1e-12, 200)
    vol = std / math.sqrt(t)
    check = ql.blackFormula(kind, k, fwd, std, disc)
    return {"values": [pct("Implied volatility", vol, 3), val("Price at that volatility", check, 6),
                       val("Intrinsic value (discounted)", intrinsic, 4)]}


@endpoint("pricing/bs/digital", "Options", "Digital (binary) option",
          "Cash-or-nothing pays a fixed cash amount if the option finishes in the money; "
          "asset-or-nothing pays the underlying.",
          [_SPOT, _STRIKE, _RATE, _DIV, _VOL, _T, _TYPE,
           P("payoff", "Pays", "choice", "cash-or-nothing", choices=["cash-or-nothing", "asset-or-nothing"]),
           P("cash", "Cash amount", "number", 1.0, "Paid by a cash-or-nothing option")])
def bs_digital(p):
    s, k, r, q, sigma, t = _bs_inputs(p)
    kind = option_type(p)
    if choice(p, "payoff", ["cash-or-nothing", "asset-or-nothing"], "Pays") == "cash-or-nothing":
        payoff = ql.CashOrNothingPayoff(kind, k, pos(p, "cash", "Cash amount"))
    else:
        payoff = ql.AssetOrNothingPayoff(kind, k)
    calc = ql.BlackCalculator(payoff, s * math.exp((r - q) * t), sigma * math.sqrt(t), math.exp(-r * t))
    return {"values": [val("Price", calc.value(), 4), val("Delta", calc.delta(s), 4),
                       val("Gamma", calc.gamma(s), 5), val("Vega (per 1 vol point)", calc.vega(t) / 100, 4)],
            "notes": ["A digital's delta spikes near the strike close to expiry: it is hard to hedge."]}


@endpoint("pricing/black76/price", "Options", "Black-76 (futures option)",
          "European option on a futures or forward price, discounted at the risk-free rate.",
          [P("forward", "Futures / forward price", "number", 100.0), _STRIKE, _RATE, _VOL, _T, _TYPE])
def black76_price(p):
    f, k, t = pos(p, "forward", "Forward price"), pos(p, "strike", "Strike"), pos(p, "time_to_maturity",
                                                                                 "Time to maturity")
    r, sigma = num(p, "risk_free_rate", "Risk-free rate"), pos(p, "volatility", "Volatility")
    kind = option_type(p)
    calc = ql.BlackCalculator(ql.PlainVanillaPayoff(kind, k), f, sigma * math.sqrt(t), math.exp(-r * t))
    return {"values": [val("Price", calc.value(), 4), val("Delta (to the forward)", calc.deltaForward(), 4),
                       val("Gamma (to the forward)", calc.gammaForward(), 5),
                       val("Vega (per 1 vol point)", calc.vega(t) / 100, 4)]}


@endpoint("pricing/black76/caplet", "Options", "Caplet / floorlet (Black)",
          "One period of an interest-rate cap (or floor): a call (put) on a forward rate.",
          [P("forward_rate", "Forward rate", "number", 0.045, "For the period, as a decimal"),
           P("strike", "Strike rate", "number", 0.05, "As a decimal"),
           P("volatility", "Volatility (lognormal)", "number", 0.25),
           P("fixing_time", "Fixing in (years)", "number", 1.0),
           P("accrual", "Period length (years)", "number", 0.25, "0.25 = a quarter"),
           P("discount_factor", "Discount factor to payment", "number", 0.95),
           P("notional", "Notional", "number", 1_000_000.0),
           P("kind", "Kind", "choice", "caplet", choices=["caplet", "floorlet"])])
def black76_caplet(p):
    f, k = pos(p, "forward_rate", "Forward rate"), pos(p, "strike", "Strike rate")
    sigma, t = pos(p, "volatility", "Volatility"), pos(p, "fixing_time", "Fixing time")
    tau, df = pos(p, "accrual", "Period length"), num(p, "discount_factor", "Discount factor", lo=0, lo_open=True, hi=1.5)
    n = pos(p, "notional", "Notional")
    kind = ql.Option.Call if choice(p, "kind", ["caplet", "floorlet"], "Kind") == "caplet" else ql.Option.Put
    unit = ql.blackFormula(kind, k, f, sigma * math.sqrt(t), df)
    return {"values": [val("Premium", n * tau * unit, 2),
                       val("Premium (bp of notional)", n * tau * unit / n * 1e4, 3)]}


@endpoint("pricing/black76/swaption", "Options", "Swaption (Black)",
          "Option to enter a swap: a payer swaption is a call on the swap rate, a receiver a put.",
          [P("forward_swap_rate", "Forward swap rate", "number", 0.045),
           P("strike", "Strike rate", "number", 0.045),
           P("volatility", "Volatility (lognormal)", "number", 0.20),
           P("expiry", "Expiry (years)", "number", 1.0),
           P("annuity", "Annuity (PV01 per unit)", "number", 4.3,
             "Sum of discounted accrual periods of the underlying swap"),
           P("notional", "Notional", "number", 10_000_000.0),
           P("kind", "Kind", "choice", "payer", choices=["payer", "receiver"])])
def black76_swaption(p):
    f, k = pos(p, "forward_swap_rate", "Forward swap rate"), pos(p, "strike", "Strike rate")
    sigma, t = pos(p, "volatility", "Volatility"), pos(p, "expiry", "Expiry")
    ann, n = pos(p, "annuity", "Annuity"), pos(p, "notional", "Notional")
    kind = ql.Option.Call if choice(p, "kind", ["payer", "receiver"], "Kind") == "payer" else ql.Option.Put
    unit = ql.blackFormula(kind, k, f, sigma * math.sqrt(t), 1.0)
    return {"values": [val("Premium", n * ann * unit, 2), val("Premium (bp of notional)", ann * unit * 1e4, 3)]}


@endpoint("pricing/bachelier/price", "Options", "Bachelier (normal model)",
          "European option when the underlying moves by normally distributed amounts, not percentages: "
          "the model for rates that can go negative.",
          [P("forward", "Forward", "number", 100.0), _STRIKE,
           P("normal_volatility", "Normal volatility", "number", 20.0, "Absolute, per year, in price units"),
           _T, _RATE, _TYPE])
def bachelier_price(p):
    f, k, t = num(p, "forward", "Forward"), num(p, "strike", "Strike"), pos(p, "time_to_maturity",
                                                                             "Time to maturity")
    vn, r = pos(p, "normal_volatility", "Normal volatility"), num(p, "risk_free_rate", "Risk-free rate")
    kind = option_type(p)
    price = ql.bachelierBlackFormula(kind, k, f, vn * math.sqrt(t), math.exp(-r * t))
    d = (f - k) / (vn * math.sqrt(t))
    delta = math.exp(-r * t) * (ql.CumulativeNormalDistribution()(d) if kind == ql.Option.Call
                                else ql.CumulativeNormalDistribution()(d) - 1.0)
    return {"values": [val("Price", price, 4), val("Delta (to the forward)", delta, 4)]}


@endpoint("pricing/american", "Options", "American option",
          "An option that can be exercised any day up to expiry, priced on a finite-difference grid "
          "or a binomial tree; the early-exercise premium is its value over the European one.",
          [_SPOT, _STRIKE, _RATE, _DIV, _VOL, _T, P("option_type", "Type", "choice", "put", choices=["call", "put"]),
           P("method", "Method", "choice", "finite differences", choices=["finite differences", "binomial (CRR)"]),
           P("steps", "Steps", "int", 400, "Grid or tree steps: more is slower and closer")])
def american(p):
    s, k, r, q, sigma, t = _bs_inputs(p)
    kind = option_type(p)
    steps = integer(p, "steps", "Steps", lo=10, hi=5000)
    today = set_today()
    mat = maturity_from_years(today, t)
    proc = _process(today, s, r, q, sigma)
    payoff = ql.PlainVanillaPayoff(kind, k)
    opt = ql.VanillaOption(payoff, ql.AmericanExercise(today, mat))
    if choice(p, "method", ["finite differences", "binomial (CRR)"], "Method") == "finite differences":
        opt.setPricingEngine(ql.FdBlackScholesVanillaEngine(proc, steps, steps))
    else:
        opt.setPricingEngine(ql.BinomialCRRVanillaEngine(proc, steps))
    euro = ql.VanillaOption(payoff, ql.EuropeanExercise(mat))
    euro.setPricingEngine(ql.AnalyticEuropeanEngine(proc))
    am, eu = opt.NPV(), euro.NPV()
    return {"values": [val("American price", am, 4), val("European price", eu, 4),
                       val("Early-exercise premium", am - eu, 4), val("Delta", opt.delta(), 4),
                       val("Gamma", opt.gamma(), 5)],
            "notes": ["An American call on a stock with no dividend is never worth exercising early, so its "
                      "premium is ~0; a put's is not."]}


def _process(today, s, r, q, sigma):
    return ql.BlackScholesMertonProcess(
        ql.QuoteHandle(ql.SimpleQuote(s)), flat_curve(today, q), flat_curve(today, r),
        ql.BlackVolTermStructureHandle(ql.BlackConstantVol(today, ql.NullCalendar(), sigma, ql.Actual365Fixed())))


_BARRIERS = {"up-and-out": ql.Barrier.UpOut, "up-and-in": ql.Barrier.UpIn,
             "down-and-out": ql.Barrier.DownOut, "down-and-in": ql.Barrier.DownIn}


@endpoint("pricing/barrier", "Options", "Barrier option",
          "A European option that dies (knock-out) or comes alive (knock-in) if the price touches a barrier "
          "before expiry; knock-in + knock-out = the plain option.",
          [_SPOT, _STRIKE, _RATE, _DIV, _VOL, _T, _TYPE,
           P("barrier_type", "Barrier", "choice", "up-and-out", choices=list(_BARRIERS)),
           P("barrier", "Barrier level", "number", 125.0), P("rebate", "Rebate", "number", 0.0,
                                                               "Paid if knocked out")])
def barrier(p):
    s, k, r, q, sigma, t = _bs_inputs(p)
    kind = option_type(p)
    btype = choice(p, "barrier_type", list(_BARRIERS), "Barrier")
    h, rebate = pos(p, "barrier", "Barrier level"), num(p, "rebate", "Rebate", default=0.0, lo=0.0)
    if (btype.startswith("up") and s >= h) or (btype.startswith("down") and s <= h):
        raise InputError(f"The spot {s:g} is already past the {btype} barrier {h:g}")
    today = set_today()
    mat = maturity_from_years(today, t)
    proc = _process(today, s, r, q, sigma)
    payoff = ql.PlainVanillaPayoff(kind, k)

    def price(bt):
        o = ql.BarrierOption(_BARRIERS[bt], h, rebate, payoff, ql.EuropeanExercise(mat))
        o.setPricingEngine(ql.AnalyticBarrierEngine(proc))
        return o.NPV()

    euro = ql.VanillaOption(payoff, ql.EuropeanExercise(mat))
    euro.setPricingEngine(ql.AnalyticEuropeanEngine(proc))
    side = btype.split("-")[0]
    p_this, p_in, p_out = price(btype), price(f"{side}-and-in"), price(f"{side}-and-out")
    return {"values": [val(f"Price ({btype})", p_this, 4), val("Plain European", euro.NPV(), 4),
                       val(f"{side}-and-in + {side}-and-out", p_in + p_out, 4)],
            "notes": ["With no rebate the in and out prices add up to the plain option: one of the two "
                      "always ends up holding it."]}


@endpoint("pricing/asian", "Options", "Asian option",
          "Pays on the average price over the life of the option, observed at equal intervals: "
          "geometric averaging has a closed form, arithmetic is priced by Monte Carlo.",
          [_SPOT, _STRIKE, _RATE, _DIV, _VOL, _T, _TYPE,
           P("average", "Average", "choice", "arithmetic", choices=["arithmetic", "geometric"]),
           P("fixings", "Observations", "int", 12, "Equally spaced up to expiry"),
           P("paths", "Monte Carlo paths", "int", 20000, "Arithmetic only; seeded, so a re-run repeats")])
def asian(p):
    s, k, r, q, sigma, t = _bs_inputs(p)
    kind = option_type(p)
    n = integer(p, "fixings", "Observations", lo=2, hi=1000)
    today = set_today()
    mat = maturity_from_years(today, t)
    days = mat.serialNumber() - today.serialNumber()
    fixings = sorted({today + max(1, int(round(days * (i + 1) / n))) for i in range(n)})
    proc = _process(today, s, r, q, sigma)
    payoff, ex = ql.PlainVanillaPayoff(kind, k), ql.EuropeanExercise(mat)
    euro = ql.VanillaOption(payoff, ex)
    euro.setPricingEngine(ql.AnalyticEuropeanEngine(proc))
    if choice(p, "average", ["arithmetic", "geometric"], "Average") == "geometric":
        o = ql.DiscreteAveragingAsianOption(ql.Average.Geometric, fixings, payoff, ex)
        o.setPricingEngine(ql.AnalyticDiscreteGeometricAveragePriceAsianEngine(proc))
        values = [val("Price (geometric)", o.NPV(), 4)]
    else:
        paths = integer(p, "paths", "Monte Carlo paths", lo=1000, hi=1_000_000)
        # The time goes with paths x observations (1e8 is about 4 s here); a click has 30 s and holds
        # the quick lane every screen's clicks share.
        if paths * n > 20_000_000:
            raise InputError(f"{paths:,} paths x {n} observations is too slow for one click: keep the product "
                             f"under 20 million (about a second)")
        o = ql.DiscreteAveragingAsianOption(ql.Average.Arithmetic, fixings, payoff, ex)
        o.setPricingEngine(ql.MCDiscreteArithmeticAPEngine(proc, "pseudorandom", requiredSamples=paths,
                                                            seed=42, controlVariate=True))
        values = [val("Price (arithmetic)", o.NPV(), 4), val("Monte Carlo standard error", o.errorEstimate(), 4)]
    return {"values": values + [val("Plain European", euro.NPV(), 4)],
            "notes": ["Averaging damps the volatility the option sees, so it costs less than the plain one."]}


@endpoint("models/heston/price", "Options", "Heston (stochastic vol)",
          "European option when variance itself moves (mean-reverting, correlated with the price); "
          "the chart is the volatility smile the model implies.",
          [_SPOT, _STRIKE, _RATE, _DIV, _T, _TYPE,
           P("v0", "Initial variance", "number", 0.04, "0.04 = 20% volatility today"),
           P("kappa", "Mean reversion speed", "number", 1.5),
           P("theta", "Long-run variance", "number", 0.04),
           P("sigma_v", "Volatility of variance", "number", 0.5),
           P("rho", "Correlation (price, variance)", "number", -0.7, "Negative for equities: the skew")])
def heston(p):
    s, k, t = pos(p, "spot", "Spot price"), pos(p, "strike", "Strike"), pos(p, "time_to_maturity",
                                                                         "Time to maturity")
    r, q = num(p, "risk_free_rate", "Risk-free rate"), num(p, "dividend_yield", "Dividend yield", default=0.0)
    v0, kappa = pos(p, "v0", "Initial variance"), pos(p, "kappa", "Mean reversion speed")
    theta, sv = pos(p, "theta", "Long-run variance"), pos(p, "sigma_v", "Volatility of variance")
    rho = num(p, "rho", "Correlation", lo=-0.999, hi=0.999)
    kind = option_type(p)
    today = set_today()
    mat = maturity_from_years(today, t)
    t_used = ql.Actual365Fixed().yearFraction(today, mat)
    model = ql.HestonModel(ql.HestonProcess(flat_curve(today, r), flat_curve(today, q),
                                            ql.QuoteHandle(ql.SimpleQuote(s)), v0, kappa, theta, sv, rho))
    engine = ql.AnalyticHestonEngine(model)
    fwd, disc = s * math.exp((r - q) * t_used), math.exp(-r * t_used)

    def price_iv(strike, kd):
        o = ql.VanillaOption(ql.PlainVanillaPayoff(kd, strike), ql.EuropeanExercise(mat))
        o.setPricingEngine(engine)
        v = o.NPV()
        try:
            iv = ql.blackFormulaImpliedStdDev(kd, strike, fwd, v, disc, 0.0, math.sqrt(v0 * t_used),
                                              1e-10, 200) / math.sqrt(t_used)
        except RuntimeError:
            iv = float("nan")
        return v, iv

    price, iv = price_iv(k, kind)
    strikes = [s * (0.6 + 0.8 * i / 40) for i in range(41)]
    # Out-of-the-money options carry the smile's information: puts below the forward, calls above.
    smile = [price_iv(x, ql.Option.Put if x < fwd else ql.Option.Call)[1] * 100 for x in strikes]
    feller = 2 * kappa * theta > sv * sv
    return {"values": [val("Price", price, 4), pct("Black-Scholes implied volatility", iv, 3),
                       val("Feller condition (2κθ > σ²)", "met" if feller else "not met")],
            "chart": chart("Implied volatility smile", "Strike", "Implied volatility", [("Heston", strikes, smile)],
                           y_unit="%"),
            "notes": [] if feller else ["The Feller condition is not met: variance can touch zero."]}


@endpoint("models/merton/price", "Options", "Merton jump-diffusion",
          "European option when the price also jumps (Poisson arrivals, lognormal jump sizes): "
          "the series of Black-Scholes prices conditioned on the number of jumps.",
          [_SPOT, _STRIKE, _RATE, _DIV, _VOL, _T, _TYPE,
           P("jump_intensity", "Jumps per year", "number", 0.5),
           P("jump_mean", "Mean log jump", "number", -0.10, "-0.10 ≈ a 10% drop per jump"),
           P("jump_vol", "Jump size volatility", "number", 0.15)])
def merton(p):
    s, k, r, q, sigma, t = _bs_inputs(p)
    lam = num(p, "jump_intensity", "Jumps per year", lo=0.0)
    mu_j, d_j = num(p, "jump_mean", "Mean log jump"), num(p, "jump_vol", "Jump size volatility", lo=0.0)
    kind = option_type(p)
    kbar = math.exp(mu_j + 0.5 * d_j * d_j) - 1.0
    lam_p = lam * (1.0 + kbar)
    total, weight, n = 0.0, math.exp(-lam_p * t), 0
    while True:
        sig_n = math.sqrt(sigma * sigma + n * d_j * d_j / t)
        r_n = r - lam * kbar + n * math.log(1.0 + kbar) / t
        total += weight * ql.blackFormula(kind, k, s * math.exp((r_n - q) * t), sig_n * math.sqrt(t),
                                          math.exp(-r_n * t))
        n += 1
        weight *= lam_p * t / n
        if (weight < 1e-14 and n > lam_p * t) or n > 400:
            break
    bs = ql.blackFormula(kind, k, s * math.exp((r - q) * t), sigma * math.sqrt(t), math.exp(-r * t))
    return {"values": [val("Price", total, 4), val("Black-Scholes price (no jumps)", bs, 4),
                       val("Jump premium", total - bs, 4), val("Terms summed", n)]}


@endpoint("pricing/spread", "Options", "Spread option (Kirk)",
          "Option on the difference of two futures prices, F1 − F2 − K (crack and spark spreads), "
          "by Kirk's approximation.",
          [P("forward1", "Futures price 1", "number", 110.0), P("forward2", "Futures price 2", "number", 100.0),
           P("strike", "Strike", "number", 5.0), P("vol1", "Volatility 1", "number", 0.30),
           P("vol2", "Volatility 2", "number", 0.25), P("correlation", "Correlation", "number", 0.8),
           _RATE, _T, _TYPE])
def spread(p):
    f1, f2 = pos(p, "forward1", "Futures price 1"), pos(p, "forward2", "Futures price 2")
    k = num(p, "strike", "Strike")
    s1, s2 = pos(p, "vol1", "Volatility 1"), pos(p, "vol2", "Volatility 2")
    rho = num(p, "correlation", "Correlation", lo=-1, hi=1)
    r, t = num(p, "risk_free_rate", "Risk-free rate"), pos(p, "time_to_maturity", "Time to maturity")
    if f2 + k <= 0:
        raise InputError("Kirk's approximation needs futures price 2 + strike above 0")
    w = f2 / (f2 + k)
    sig = math.sqrt(s1 * s1 - 2 * rho * s1 * s2 * w + (s2 * w) ** 2)
    price = (f2 + k) * ql.blackFormula(option_type(p), 1.0, f1 / (f2 + k), sig * math.sqrt(t), math.exp(-r * t))
    return {"values": [val("Price", price, 4), pct("Effective volatility", sig, 3)]}


@endpoint("pricing/exchange", "Options", "Exchange option (Margrabe)",
          "The right to swap asset 2 for asset 1 at expiry: pays max(S1 − S2, 0).",
          [P("spot1", "Asset 1 price", "number", 100.0), P("spot2", "Asset 2 price", "number", 95.0),
           P("vol1", "Volatility 1", "number", 0.25), P("vol2", "Volatility 2", "number", 0.20),
           P("correlation", "Correlation", "number", 0.5), P("div1", "Dividend yield 1", "number", 0.0),
           P("div2", "Dividend yield 2", "number", 0.0), _T])
def exchange(p):
    s1, s2 = pos(p, "spot1", "Asset 1 price"), pos(p, "spot2", "Asset 2 price")
    v1, v2 = pos(p, "vol1", "Volatility 1"), pos(p, "vol2", "Volatility 2")
    rho = num(p, "correlation", "Correlation", lo=-1, hi=1)
    q1, q2 = num(p, "div1", "Dividend yield 1", default=0.0), num(p, "div2", "Dividend yield 2", default=0.0)
    t = pos(p, "time_to_maturity", "Time to maturity")
    sig = math.sqrt(max(v1 * v1 + v2 * v2 - 2 * rho * v1 * v2, 1e-16))
    price = ql.blackFormula(ql.Option.Call, s2 * math.exp(-q2 * t), s1 * math.exp(-q1 * t), sig * math.sqrt(t), 1.0)
    return {"values": [val("Price", price, 4), pct("Volatility of the ratio", sig, 3)],
            "notes": ["No interest rate appears: asset 2 is the numeraire."]}


@endpoint("pricing/fx/garman-kohlhagen", "Options", "FX option (G-K)",
          "European option on an exchange rate: Black-Scholes with the foreign rate as the dividend yield.",
          [P("spot", "Spot rate", "number", 1.10, "Domestic per unit of foreign, e.g. USD per EUR"),
           P("strike", "Strike", "number", 1.12), P("domestic_rate", "Domestic rate", "number", 0.045),
           P("foreign_rate", "Foreign rate", "number", 0.025), _VOL, _T, _TYPE,
           P("notional", "Foreign notional", "number", 1_000_000.0)])
def fx_option(p):
    s, k = pos(p, "spot", "Spot rate"), pos(p, "strike", "Strike")
    rd, rf = num(p, "domestic_rate", "Domestic rate"), num(p, "foreign_rate", "Foreign rate")
    sigma, t = pos(p, "volatility", "Volatility"), pos(p, "time_to_maturity", "Time to maturity")
    n = pos(p, "notional", "Foreign notional")
    calc = ql.BlackCalculator(ql.PlainVanillaPayoff(option_type(p), k), s * math.exp((rd - rf) * t),
                              sigma * math.sqrt(t), math.exp(-rd * t))
    return {"values": [val("Price per unit", calc.value(), 6), val("Premium (domestic)", calc.value() * n, 2),
                       pct("Premium (% of foreign notional)", calc.value() / s, 4),
                       val("Delta", calc.delta(s), 4), val("Vega (per 1 vol point, per unit)", calc.vega(t) / 100, 6),
                       val("Forward", s * math.exp((rd - rf) * t), 6)]}


@endpoint("pricing/bs/greeks-profile", "Options", "Greeks across spot",
          "How delta, gamma and vega change as the underlying moves: the table a hedger reads.",
          [_STRIKE, _RATE, _DIV, _VOL, _T, _TYPE,
           P("spots", "Spot prices", "numbers", "80, 90, 95, 100, 105, 110, 120")])
def greeks_profile(p):
    k, r, q = pos(p, "strike", "Strike"), num(p, "risk_free_rate", "Risk-free rate"), num(
        p, "dividend_yield", "Dividend yield", default=0.0)
    sigma, t = pos(p, "volatility", "Volatility"), pos(p, "time_to_maturity", "Time to maturity")
    kind = option_type(p)
    spots = numbers(p, "spots", "Spot prices")
    if any(x <= 0 for x in spots):
        raise InputError("Spot prices must be positive")
    rows, deltas, gammas = [], [], []
    for x in spots:
        c = ql.BlackCalculator(ql.PlainVanillaPayoff(kind, k), x * math.exp((r - q) * t), sigma * math.sqrt(t),
                               math.exp(-r * t))
        rows.append([x, round(c.value(), 4), round(c.delta(x), 4), round(c.gamma(x), 5), round(c.vega(t) / 100, 4),
                     round(c.theta(x, t) / 365, 4)])
        deltas.append(c.delta(x))
        gammas.append(c.gamma(x))
    return {"values": [val("Points", len(spots))],
            "table": table("Greeks by spot", ["Spot", "Price", "Delta", "Gamma", "Vega", "Theta/day"], rows),
            "chart": chart("Delta across spot", "Spot", "Delta", [("Delta", spots, deltas)])}
