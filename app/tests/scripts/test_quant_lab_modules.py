#!/usr/bin/env python3
"""QUANT LAB: every module answers one command with its real libraries.

One line per module: ok, or FAIL with the reason. Each script starts as the app starts it
(PythonRunner: a process of its own, `<script> <command> <json>`, JSON on stdout), on seeded
made-up prices, without network and with every data folder in a temporary one. The qlib,
learning and agent modules get a light command, not a training.

The table must hold exactly the modules of AIQuantLabTypes.h, with the same scripts. `hft` needs a
live exchange, so only its list of exchanges is checked: the panel asks for spot pairs (BTC/USDT).
`indicator_ranking` needs prices: that its script starts and answers is checked here with a request it must
refuse, its numbers in test_factor_research.py.

Usage: test_quant_lab_modules.py [python of venv-numpy1, for functime and gluonts]
77 = a library is missing (skipped).
"""

import importlib.util
import json
import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

APP = Path(__file__).resolve().parents[2]
SCRIPTS = APP / "scripts"
TYPES_H = APP / "src/services/ai_quant_lab/AIQuantLabTypes.h"
HFT_CPP = APP / "src/screens/ai_quant_lab/QuantModulePanel_HFT.cpp"

PYTHON1 = sys.argv[1] if len(sys.argv) > 1 else sys.executable
NUMPY1_MODULES = ("functime", "gluonts")  # PythonRunner runs these two in venv-numpy1

LIBRARIES = ("numpy", "pandas", "qlib", "statsmodels", "sklearn", "river", "ccxt")
LIBRARIES1 = ("numpy", "pandas", "sklearn")

INDICATOR_RANKING = "algo_trading/factor_research.py"

TIMEOUT_S = 120


def skip_without_libraries():
    missing = [m for m in LIBRARIES if importlib.util.find_spec(m) is None]
    if missing:
        print(f"SKIP: not installed: {', '.join(missing)}")
        sys.exit(77)
    probe = "import importlib.util as u, sys; sys.exit(any(u.find_spec(m) is None for m in sys.argv[1:]))"
    try:
        found = subprocess.run([PYTHON1, "-c", probe, *LIBRARIES1], timeout=TIMEOUT_S).returncode == 0
    except OSError:
        found = False
    if not found:
        print(f"SKIP: {PYTHON1} lacks one of {', '.join(LIBRARIES1)}")
        sys.exit(77)


def module_table() -> dict:
    """module id -> (script, command, parameters or None)"""
    import numpy as np

    rng = np.random.default_rng(7)
    prices = 100 * np.exp(np.cumsum(rng.normal(0.0004, 0.01, 300)))
    returns = prices[1:] / prices[:-1] - 1
    returns2 = 0.5 * returns + rng.normal(0.0002, 0.01, len(returns))
    names = ["AAA", "BBB", "CCC"]
    three = np.array([returns, returns2, returns2[::-1]])
    market = {"assets": names, "expected_returns": [0.08, 0.10, 0.12], "cov_matrix": (np.cov(three) * 252).tolist()}
    prices, returns, returns2 = prices.tolist(), returns.tolist(), returns2.tolist()

    qlab = "ai_quant_lab/"
    service = qlab + "qlib_service.py"
    return {
        "factor_discovery": (service, "get_factor_library", None),
        "model_library": (service, "list_models", None),
        "live_signals": (service, "check_status", None),
        "backtesting": (qlab + "qlib_advanced_backtest.py", "check_status", None),
        "deep_agent": ("agents/rdagents/cli.py", "check_status", None),
        "rl_trading": (qlab + "qlib_rl.py", "list_algorithms", None),
        "online_learning": (qlab + "qlib_online_learning.py", "create_model", {"model_type": "linear"}),
        "meta_learning": (qlab + "qlib_meta_learning.py", "list_models", None),
        "rolling_retraining": (qlab + "qlib_rolling_retraining.py", "list", None),
        "advanced_models": (qlab + "qlib_advanced_models.py", "list_available", None),
        "feature_engineering": (qlab + "qlib_feature_engineering.py", "rsi", {"data": prices}),
        "portfolio_opt": (qlab + "qlib_portfolio_opt.py", "maximum_sharpe", market),
        "factor_evaluation": (qlab + "qlib_evaluation.py", "calculate_ic",
                              {"predictions": returns2, "returns": returns}),
        "strategy_builder": (qlab + "qlib_strategy.py", "create_mean_variance", market),
        "data_processors": (qlab + "qlib_data_processors.py", "list_processors", None),
        "quant_reporting": (qlab + "qlib_reporting.py", "risk_report", {"returns": returns}),
        "cfa_quant": ("Analytics/quant_analytics_cli.py", "arima_model", {"data": prices, "order": [1, 1, 1]}),
        "gs_quant": ("Analytics/gs_quant_wrapper/gs_quant_service.py", "var_analysis", {"returns": returns}),
        "statsmodels": ("Analytics/statsmodels_wrapper/statsmodels_service.py", "ols",
                        {"y": returns2, "x": returns}),
        "functime": ("Analytics/functime_wrapper/functime_service.py", "forecast",
                     {"values": prices, "model": "ridge"}),
        "fortitudo": ("Analytics/fortitudo_tech_wrapper/fortitudo_service.py", "mean_cvar_optimize",
                      {"returns": dict(zip(names, three.tolist()))}),
        "gluonts": ("Analytics/gluonts_wrapper/gluonts_service.py", "probabilistic_forecast", {"values": prices}),
    }


def app_modules() -> dict:
    """module id -> script, as AIQuantLabTypes.h lists them (its comments left out)."""
    text = re.sub(r"^\s*//.*$", "", TYPES_H.read_text(encoding="utf-8"), flags=re.M)
    return dict(re.findall(r'\{"(\w+)",\s*"[^"]*",.*?"([\w/]+\.py)"', text, flags=re.S))


def script_env(tmp: str) -> dict:
    env = dict(os.environ, HOME=tmp, USERPROFILE=tmp, PYTHONPATH=str(SCRIPTS), PYTHONIOENCODING="utf-8",
               PYTHONDONTWRITEBYTECODE="1")
    for name in ("DATA", "USER", "USER_DATA", "CACHE"):
        folder = Path(tmp) / name.lower()
        folder.mkdir()
        env[f"FINTERM_{name}_DIR"] = str(folder)
    return env


def no_constant(token):
    raise ValueError(f"{token} is not JSON")


def run_module(module: str, script: str, command: str, params, env: dict, cwd: str) -> str:
    """'' when the module answers, else the reason it did not."""
    python = PYTHON1 if module in NUMPY1_MODULES else sys.executable
    args = [python, str(SCRIPTS / script), command] + ([json.dumps(params)] if params is not None else [])
    try:
        p = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace",
                           env=env, cwd=cwd, timeout=TIMEOUT_S)
    except subprocess.TimeoutExpired:
        return f"{command}: no answer after {TIMEOUT_S} s"
    last_words = (p.stderr.strip().splitlines() or ["nothing on stderr"])[-1]
    # As the app reads it (PythonRunner extract_json): everything from the first bracket on
    start = re.search(r"[{\[]", p.stdout)
    if not start:
        return f"{command}: no JSON, exit code {p.returncode}: {last_words}"
    try:
        answer = json.loads(p.stdout[start.start():], parse_constant=no_constant)
    except ValueError as e:
        return f"{command}: malformed JSON ({e})"
    fields = answer if isinstance(answer, dict) else {}
    if fields.get("error"):
        return f"{command}: {fields['error']}"
    if p.returncode != 0:
        return f"{command}: exit code {p.returncode}: {last_words}"
    if fields.get("success") is not True:
        return f"{command}: the answer has no success: true"
    if module == "strategy_builder":
        weights = fields.get("weights") or {}
        if set(weights) != set(params["assets"]) or abs(sum(weights.values()) - 1) > 1e-6:
            return f"{command}: not a portfolio of the three assets: {weights}"
    return ""


def check_hft() -> str:
    m = re.search(r"hft_exchange->addItems\(\{([^}]*)\}\)", HFT_CPP.read_text(encoding="utf-8"))
    exchanges = re.findall(r'"(\w+)"', m.group(1)) if m else []
    if not exchanges:
        return f"no exchange list found in {HFT_CPP.name}"
    sys.path[:0] = [str(SCRIPTS), str(SCRIPTS / "exchange")]
    from exchange_client import get_default_type

    not_spot = [e for e in exchanges if get_default_type(e) != "spot"]
    return f"no spot market (BTC/USDT) on {', '.join(not_spot)}" if not_spot else ""


def check_indicator_ranking(env: dict, cwd: str) -> str:
    reason = run_module("indicator_ranking", INDICATOR_RANKING, "run", {"symbols": []}, env, cwd)
    if not reason or "Traceback" in reason or "no JSON" in reason or "malformed" in reason:
        return reason or "run: a request without symbols was not refused"
    return ""


def main() -> int:
    skip_without_libraries()
    table = module_table()
    listed = app_modules()

    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        env = script_env(tmp)
        with ThreadPoolExecutor(max_workers=4) as pool:
            runs = {mod: pool.submit(run_module, mod, *entry, env, tmp) for mod, entry in table.items()}
            reasons = {mod: run.result() for mod, run in runs.items()}
        reasons["indicator_ranking"] = check_indicator_ranking(env, tmp)
    reasons["hft"] = check_hft()

    for mod in listed.keys() - reasons.keys():
        reasons[mod] = "in AIQuantLabTypes.h but not in this test's table"
    for mod in reasons.keys() - listed.keys():
        reasons[mod] = "in this test's table but not in AIQuantLabTypes.h"
    scripts = {mod: script for mod, (script, _, _) in table.items()} | {"indicator_ranking": INDICATOR_RANKING}
    for mod, script in scripts.items():
        if mod in listed and listed[mod] != script:
            reasons[mod] = f"AIQuantLabTypes.h starts {listed[mod]}, this test {script}"

    for mod, reason in reasons.items():
        print(f"FAIL {mod}: {reason}" if reason else f"ok   {mod}")
    failed = sum(1 for reason in reasons.values() if reason)
    print(f"{len(reasons) - failed}/{len(reasons)} QUANT LAB modules ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
