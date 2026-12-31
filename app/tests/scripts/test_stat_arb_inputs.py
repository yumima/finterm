#!/usr/bin/env python3
"""The statistical arbitrage agent's peer prices and analyst estimates.

Real data or none: a company without peers or estimates stays without them, a
peer with a gap is left out instead of filled, and price targets from before a
share split are not used. No network: Yahoo is replaced by fixtures.
"""

import importlib.util
import os
import sys
import types
import unittest
from unittest import mock

SCRIPTS = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "scripts"))
sys.path[:0] = [SCRIPTS, os.path.join(SCRIPTS, "agents", "hedgeFundAgents")]

_missing = [m for m in ("pandas", "yfinance", "pydantic", "agno") if importlib.util.find_spec(m) is None]
if _missing:
    print(f"skipped: the app's Python environment is not present (no {', '.join(_missing)})")
    sys.exit(77)

import pandas as pd

from renaissance_technologies_hedge_fund_agent import main as agent
from renaissance_technologies_hedge_fund_agent.strategies import analysis
from renaissance_technologies_hedge_fund_agent.strategies.statistical_arbitrage import detect_statistical_mispricing
from renaissance_technologies_hedge_fund_agent.utils import data_fetcher as df

DAYS = pd.bdate_range("2026-01-05", periods=60, tz="America/New_York")
DATES = [d.date().isoformat() for d in DAYS][::-1]


def bars(closes, days=DAYS, splits=None):
    ratio = [0.0] * len(days)
    for i, r in (splits or {}).items():
        ratio[i] = r
    return pd.DataFrame({"Close": closes, "Stock Splits": ratio}, index=days)


def firm(date, target):
    return {"firm": date, "date": date, "target": target}


class Fixture(unittest.TestCase):
    """Yahoo with the given price bars, peers and price targets."""

    def yahoo(self, frames, peers=None, targets=None):
        def ticker(symbol):
            info = {"marketCap": 5e9, "averageVolume": 1e6}
            return types.SimpleNamespace(
                history=lambda period: frames.get(symbol, bars([], DAYS[:0])), info=info, financials=None)

        app = types.SimpleNamespace(
            get_industry_peers=lambda s: peers or {"error": "Yahoo lists no industry for this symbol"},
            get_analyst_targets=lambda s: targets or {"symbol": s, "firms": []})
        for p in (mock.patch("yfinance.Ticker", ticker), mock.patch.object(df, "_app_market_data", lambda: app)):
            p.start()
            self.addCleanup(p.stop)


class PeerPrices(Fixture):
    def test_average_of_the_peers_each_against_its_own_start(self):
        self.yahoo({"A": bars([10.0] * 59 + [20.0]), "B": bars([1000.0] * 60)}, {"peers": ["A", "B"]})
        got = df.fetch_peer_prices("X", DATES)
        self.assertEqual(len(got), len(DATES))
        self.assertEqual(got[0], 1.5)  # newest first
        self.assertEqual(got[-1], 1.0)

    def test_company_without_peers_has_no_peer_prices(self):
        self.yahoo({})
        self.assertIsNone(df.fetch_peer_prices("X", DATES))

    def test_peer_with_a_missing_day_is_left_out(self):
        gap = [10.0] * 60
        gap[30] = float("nan")
        frames = {"GAP": bars(gap), "NEW": bars([5.0] * 20, DAYS[40:]), "OK": bars([2.0] * 59 + [3.0])}
        self.yahoo(frames, {"peers": ["GAP", "NEW", "OK"]})
        self.assertEqual(df.fetch_peer_prices("X", DATES)[0], 1.5)
        self.yahoo(frames, {"peers": ["GAP", "NEW"]})
        self.assertIsNone(df.fetch_peer_prices("X", DATES))

    def test_a_named_peer_replaces_the_industry(self):
        self.yahoo({"A": bars([1.0] * 60), "ME": bars([1.0] * 59 + [4.0])}, {"peers": ["A"]})
        self.assertEqual(df.fetch_peer_prices("X", DATES, peer_ticker="ME")[0], 4.0)


class AnalystEstimates(Fixture):
    def test_each_firms_target(self):
        self.yahoo({"X": bars([10.0] * 60)}, targets={"firms": [firm("2026-03-01", 12.0), firm("2025-12-01", 11.0)]})
        self.assertEqual(df.fetch_analyst_estimates("X"), [12.0, 11.0])

    def test_no_targets_and_failed_lookup_stay_missing(self):
        self.yahoo({"X": bars([10.0] * 60)})
        self.assertIsNone(df.fetch_analyst_estimates("X"))
        self.yahoo({"X": bars([10.0] * 60)}, targets={"error": "Yahoo refused", "transient": True})
        self.assertIsNone(df.fetch_analyst_estimates("X"))

    def test_targets_from_before_a_split_are_dropped(self):
        old, new = firm("2026-01-06", 1070.0), firm("2026-03-20", 104.0)
        split = {"X": bars([100.0] * 60, splits={10: 10.0})}
        self.yahoo(split, targets={"firms": [new, old]})
        self.assertEqual(df.fetch_analyst_estimates("X"), [104.0])
        self.yahoo(split, targets={"firms": [old]})
        self.assertIsNone(df.fetch_analyst_estimates("X"))

    def test_unreadable_splits_mean_no_estimates(self):
        self.yahoo({}, targets={"firms": [firm("2026-03-01", 12.0)]})
        self.assertIsNone(df.fetch_analyst_estimates("X"))

    def test_one_estimate_is_never_a_detected_mispricing(self):
        self.assertEqual(detect_statistical_mispricing(50.0, [100.0]), (False, -0.5, 0.0))


class WholeAgent(Fixture):
    PRICES = [100.0 + (i % 5) for i in range(60)]

    def analyze(self):
        with mock.patch.object(agent, "run_stat_arb_analysis", wraps=agent.run_stat_arb_analysis) as run:
            decision = agent.RenaissanceTechnologiesSystem().analyze("X")
        return run.call_args.kwargs, decision

    def test_peers_and_estimates_reach_the_analysis(self):
        self.yahoo({"X": bars(self.PRICES), "A": bars([10.0] * 60)}, {"peers": ["A"]},
                   {"firms": [firm("2026-03-01", 120.0), firm("2026-02-01", 110.0)]})
        given, _ = self.analyze()
        self.assertEqual(given["peer_prices"], [1.0] * 60)
        self.assertEqual(given["intrinsic_estimates"], [120.0, 110.0])

    def test_without_either_the_analysis_still_runs_and_invents_nothing(self):
        self.yahoo({"X": bars(self.PRICES)})
        given, decision = self.analyze()
        self.assertIsNone(given["peer_prices"])
        self.assertIsNone(given["intrinsic_estimates"])
        self.assertNotIn("Analysis failed", decision.reasoning)
        mispricing = analysis.run_stat_arb_analysis("X", self.PRICES)["mispricing"]
        self.assertIsNone(mispricing["fair_value_estimate"])
        self.assertIsNone(mispricing["mispricing_percentage"])


class Direction(unittest.TestCase):
    def composite(self, estimates):
        arb = analysis.run_stat_arb_analysis("X", WholeAgent.PRICES, intrinsic_estimates=estimates)
        decision = analysis.synthesize_decision("X", {}, {}, {}, arb)
        return arb, decision.signal_strength["statistical_arbitrage"]

    def test_an_overvalued_share_counts_against_buying(self):
        cheap, cheap_strength = self.composite([200.0, 202.0])
        dear, dear_strength = self.composite([50.0, 50.5])
        self.assertEqual((cheap["direction"], dear["direction"]), (1, -1))
        self.assertGreater(dear["arbitrage_score"], 5)
        self.assertGreater(cheap_strength, 0)
        self.assertLess(dear_strength, 0)


if __name__ == "__main__":
    unittest.main()
