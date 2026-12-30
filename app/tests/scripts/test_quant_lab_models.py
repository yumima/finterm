#!/usr/bin/env python3
"""AI Quant Lab: every model the TRAIN tab offers trains, predicts and is scored.

Offline, with the real libraries (skipped with 77 when one is missing): a dataset of 8 made-up
tickers with seeded random prices is built in a temporary folder. The model names are read from
the panel's own list, so a model added there is tested here. Each one is trained on windows of
fewer than 2048 rows, loaded back from disk as the app does, and must give the names different
scores and an IC. A name's score may not depend on which others are asked with it, and a window
before the training days is scored too. One instrument with prices is refused, and so is a
validation window whose returns are not known yet.
"""
import importlib.util
import math
import os
import re
import sys
import tempfile
from pathlib import Path

APP = Path(__file__).resolve().parents[2]
PANEL = APP / "src/screens/ai_quant_lab/QuantModulePanel_Misc.cpp"
TICKERS = [f"ZZT{c}" for c in "ABCDEFGH"]
NETWORKS = ("lstm", "gru", "transformer")
FAILS = []


def check(name, ok, detail=""):
    print(("ok   - " if ok else "FAIL - ") + name + ("" if ok else f"  {detail}"), flush=True)
    if not ok:
        FAILS.append(name)


def panel_models() -> list:
    m = re.search(r"ml_type->addItems\(\{([^}]*)\}", PANEL.read_text(encoding="utf-8"))
    return re.findall(r'"(\w+)"', m.group(1)) if m else []


def fake_refresh(qds):
    """Stands in for qlib_datasets._refresh_cache: saves random prices instead of Yahoo's. Each
    name's drift changes slowly, so there is something to learn."""
    import numpy as np
    import pandas as pd

    def refresh(symbols, start, cutoff, _label):
        rng = np.random.default_rng(11)
        cache = qds._Cache()
        idx = pd.bdate_range(start, cutoff)
        for sym in symbols:
            drift = np.zeros(len(idx))
            for t in range(1, len(idx)):
                drift[t] = 0.95 * drift[t - 1] + rng.normal(0, 0.002)
            close = 100 * np.exp(np.cumsum(drift + rng.normal(0, 0.01, len(idx))))
            open_ = close * (1 + rng.normal(0, 0.003, len(idx)))
            df = pd.DataFrame({
                "open": open_,
                "high": np.maximum(open_, close) * (1 + rng.uniform(0, 0.01, len(idx))),
                "low": np.minimum(open_, close) * (1 - rng.uniform(0, 0.01, len(idx))),
                "close": close, "adj_close": close,
                "volume": rng.integers(1_000_000, 5_000_000, len(idx)).astype(float),
                "dividends": 0.0, "splits": 0.0}, index=idx)
            cache.save(sym, df, {"status": "ok"})
        return {"status": {s: {"status": "ok"} for s in symbols}, "requests": 0, "rate_limited": 0}

    return refresh


def run() -> None:
    sys.path.insert(0, str(APP / "scripts" / "ai_quant_lab"))
    import qlib_datasets as qds
    import qlib_service as qs     # before catboost: it caps the threads numpy starts with

    # Every machine looks like one with a GPU that can't be used: catboost must not reach for it.
    import catboost.utils
    catboost.utils.get_gpu_device_count = lambda: 1
    qds._refresh_cache = fake_refresh(qds)
    built = qds.build_dataset({"universe": "custom", "tickers": TICKERS,
                               "start_date": "2024-06-03", "end_date": "2025-12-31"})
    check("the dataset is built", built.get("success"), built)
    if not built.get("success"):
        return
    dataset, err = qds.resolve(built["dataset_id"])
    service = qs.QlibService(dataset)
    check("qlib opens it", service.initialized, err or service.init_error)

    def train(model, names, valid=("2025-07-01", "2025-11-28")):
        return service.train_model(model, names, "2024-11-01", "2025-06-30", *valid,
                                   model_config={"n_epochs": 1} if model in NETWORKS else None)

    models = panel_models()
    check("the panel's model list is read", len(models) >= 7, models)
    # gru first: it must train in a folder where no other model has left a qlib experiment.
    for model in sorted(models, key=lambda m: m != "gru"):
        trained = train(model, TICKERS)
        check(f"{model} trains", trained.get("success"), trained.get("error"))
        if not trained.get("success"):
            continue
        if model in NETWORKS:
            check(f"{model}'s batch fits the window", 0 < trained["config"]["batch_size"] < 2048, trained["config"])
        service.trained_models.clear()      # each command of the app is a new process
        model_id = trained["model_id"]
        pred = service.predict(model_id, [], "2025-12-01", "2025-12-31")
        scores = [r["score"] for r in pred.get("latest_ranking", [])]
        check(f"{model} ranks the 8 names", len(scores) == len(TICKERS) and len(set(scores)) >= 5,
              pred.get("error") or scores)
        # The inputs are scaled as in training, whichever names and days are asked for.
        alone = service.predict(model_id, TICKERS[:1], "2025-12-01", "2025-12-31")
        in_all = [r["score"] for r in pred.get("latest_ranking", []) if r["instrument"].upper() == TICKERS[0]]
        by_itself = [r["score"] for r in alone.get("latest_ranking", [])]
        check(f"{model} scores a name the same alone as among the 8",
              len(in_all) == len(by_itself) == 1 and math.isclose(in_all[0], by_itself[0], rel_tol=1e-3, abs_tol=1e-5),
              alone.get("error") or (in_all, by_itself))
        early = service.predict(model_id, [], "2024-09-16", "2024-10-31")
        scores = [r["score"] for r in early.get("latest_ranking", [])]
        check(f"{model} tells names apart before its training days", len(scores) == len(TICKERS) and len(set(scores)) > 1,
              early.get("error") or scores)
        ic = service.get_factor_analysis(model_id)
        check(f"{model} has an IC", ic.get("success") and ic["results"]["days"] > 0, ic)

    for what, names in (("one instrument", TICKERS[:1]),
                        ("one instrument and one without prices", [TICKERS[0], "NOSUCH"])):
        for model in ("linear", "gru"):
            refused = train(model, names)
            check(f"{what}: {model} is refused, saying why",
                  not refused.get("success") and "at least two instruments" in refused.get("error", ""), refused)

    # The return of the dataset's last two days is not known yet.
    refused = train("lstm", TICKERS, ("2025-12-30", "2025-12-31"))
    check("a validation window without one known return is refused",
          not refused.get("success") and refused.get("error") == "No bars to train on in these windows", refused)
    trained = train("lstm", TICKERS, ("2025-12-29", "2025-12-31"))
    check("one day with a known return is enough to validate on", trained.get("success"), trained.get("error"))


def main() -> int:
    missing = [m for m in ("qlib", "torch", "lightgbm", "xgboost", "catboost") if importlib.util.find_spec(m) is None]
    if missing:
        print(f"SKIP: not installed: {', '.join(missing)}")
        return 77
    before = os.getcwd()
    with tempfile.TemporaryDirectory(prefix="finterm-quant-models-", ignore_cleanup_errors=True) as tmp:
        for var, sub in (("HOME", "home"), ("FINTERM_DATA_DIR", "root"), ("FINTERM_USER_DIR", "user"),
                         ("FINTERM_USER_DATA_DIR", "user/data"), ("FINTERM_CACHE_DIR", "cache")):
            folder = Path(tmp, sub)
            folder.mkdir(parents=True, exist_ok=True)
            os.environ[var] = str(folder)
        os.environ["CUDA_VISIBLE_DEVICES"] = ""     # the result must not hang on what else uses the GPU
        os.chdir(tmp)
        try:
            run()
        finally:
            os.chdir(before)
    print(f"{len(FAILS)} failure(s)")
    return 1 if FAILS else 0


# qlib loads data in worker processes, which may import this file again.
if __name__ == "__main__":
    sys.exit(main())
