#!/usr/bin/env python3
"""AI Quant Lab: on real prices every model of the TRAIN tab gives the names scores of their own.

Offline, with the real libraries (skipped with 77 when one is missing). Real daily returns hold so
little that LightGBM and CatBoost used to stop after a few trees, which left most names with one
score; made-up prices with a trend in them (test_quant_lab_models.py) don't show that. Each model
is trained with its default settings (the networks for one epoch), loaded back from disk as the
app does, and scores the three months after its validation days.

CTest runs each of PARTS as a test of its own: "networks" tests the models in NETWORKS, "others"
every other model of the panel's list and what does not depend on the list. One part is run with
its name, both of them without one:

    python3 test_quant_lab_real_prices.py networks

fixtures/stocks16_1d.csv holds the daily bars of 16 US stocks and SPY from Yahoo Finance,
2022-10-03 to 2024-12-31: prices as traded (splits undone), Yahoo's adjusted close, volume. It was
written by this file, through the app's own download, and is made again (network needed) with

    python3 test_quant_lab_real_prices.py --freeze
"""
import contextlib
import importlib.util
import os
import re
import sys
import tempfile
from pathlib import Path

APP = Path(__file__).resolve().parents[2]
PANEL = APP / "src/screens/ai_quant_lab/QuantModulePanel_Misc.cpp"
FROZEN = Path(__file__).resolve().parent / "fixtures" / "stocks16_1d.csv"
TICKERS = "AAPL JPM XOM JNJ PG HD CAT VZ NEE LIN DIS INTC MSFT CVX KO UNP".split()
START, END = "2022-10-03", "2024-12-31"
COLUMNS = {"open": "Open", "high": "High", "low": "Low", "close": "Close", "adj_close": "AdjClose",
           "volume": "Volume"}
NETWORKS = ("lstm", "gru", "transformer")
PARTS = ("networks", "others")
FAILS = []


def check(name, ok, detail=""):
    print(("ok   - " if ok else "FAIL - ") + name + ("" if ok else f"  {detail}"), flush=True)
    if not ok:
        FAILS.append(name)


def panel_models() -> list:
    m = re.search(r"ml_type->addItems\(\{([^}]*)\}", PANEL.read_text(encoding="utf-8"))
    return re.findall(r'"(\w+)"', m.group(1)) if m else []


def build(qds) -> dict:
    return qds.build_dataset({"universe": "custom", "tickers": TICKERS, "start_date": START, "end_date": END})


@contextlib.contextmanager
def private_folders():
    """Datasets, models and downloads go to a folder that is removed afterwards. Around run() and
    freeze() themselves, not only main(): called from another script, they once wrote their models
    and prices into the folder of the installed app."""
    before, env = os.getcwd(), dict(os.environ)
    with tempfile.TemporaryDirectory(prefix="finterm-quant-real-", ignore_cleanup_errors=True) as tmp:
        for var, sub in (("HOME", "home"), ("FINTERM_DATA_DIR", "root"), ("FINTERM_USER_DIR", "user"),
                         ("FINTERM_USER_DATA_DIR", "user/data"), ("FINTERM_CACHE_DIR", "cache")):
            folder = Path(tmp, sub)
            folder.mkdir(parents=True, exist_ok=True)
            os.environ[var] = str(folder)
        os.environ["CUDA_VISIBLE_DEVICES"] = ""     # the result must not hang on what else uses the GPU
        os.chdir(tmp)
        try:
            yield
        finally:
            os.chdir(before)
            os.environ.clear()
            os.environ.update(env)


@private_folders()
def freeze() -> int:
    """Downloads the bars from Yahoo and writes the fixture; writes nothing when one is missing."""
    import pandas as pd
    import qlib_datasets as qds

    built = build(qds)
    if not built.get("success"):
        print(f"Nothing written: {built.get('error')}")
        return 1
    frames = []
    for sym in TICKERS + ["SPY"]:
        df = qds._Cache().load(sym)
        df = None if df is None else df.loc[START:END]
        if df is None or df.empty or df[list(COLUMNS)].isna().any().any():
            print(f"Nothing written: Yahoo gave no complete bars for {sym}")
            return 1
        df = df[list(COLUMNS)].rename(columns=COLUMNS)
        df["Volume"] = df["Volume"].round().astype("int64")
        df.insert(0, "Symbol", sym)
        frames.append(df)
    if len({len(f) for f in frames}) != 1:
        print(f"Nothing written: not the same days for all: { {f['Symbol'].iloc[0]: len(f) for f in frames} }")
        return 1
    FROZEN.parent.mkdir(exist_ok=True)
    pd.concat(frames).to_csv(FROZEN, index_label="Date", date_format="%Y-%m-%d", float_format="%.4f",
                             lineterminator="\n")
    print(f"{FROZEN}: {sum(map(len, frames))} bars")
    return 0


def frozen_refresh(qds):
    """Stands in for qlib_datasets._refresh_cache: saves the frozen bars instead of Yahoo's."""
    import pandas as pd
    bars = pd.read_csv(FROZEN, parse_dates=["Date"], index_col="Date").rename(
        columns={theirs: ours for ours, theirs in COLUMNS.items()})
    by_symbol = {sym: df.assign(dividends=0.0, splits=0.0) for sym, df in bars.groupby("Symbol")}

    def refresh(symbols, _start, _cutoff, _label):
        status = {}
        for sym in symbols:
            if sym in by_symbol:
                qds._Cache().save(sym, by_symbol[sym], {"status": "ok"})
                status[sym] = {"status": "ok"}
            else:
                status[sym] = {"status": "missing", "reason": "not in the frozen file"}
        return {"status": status, "requests": 0, "rate_limited": 0}

    return refresh


def tied_share(rows) -> float:
    """Of the names of a day, the share whose score is also another name's; the mean over the days."""
    import pandas as pd
    frame = pd.DataFrame(rows)
    frame["score"] = frame["score"].round(6)
    return float(frame.duplicated(["date", "score"], keep=False).groupby(frame["date"]).mean().mean())


def share_loaded_data() -> dict:
    """Lets qlib load each table of factors once and hands out copies of it: the models here ask for
    the same ones again and again. Counts the tables asked for and those really loaded."""
    from qlib.data.dataset.loader import QlibDataLoader
    load, tables, count = QlibDataLoader.load_group_df, {}, {"asked": 0, "loaded": 0}

    def load_once(self, instruments, exprs, names, start_time=None, end_time=None, gp_name=None):
        key = repr((instruments, exprs, names, start_time, end_time, gp_name, self.freq, self.filter_pipe,
                    self.swap_level, self.inst_processors))
        count["asked"] += 1
        if key not in tables:
            count["loaded"] += 1
            tables[key] = load(self, instruments, exprs, names, start_time, end_time, gp_name)
        return tables[key].copy()

    QlibDataLoader.load_group_df = load_once
    return count


@private_folders()
def run(parts=PARTS) -> None:
    import qlib_datasets as qds
    import qlib_service as qs     # before catboost: it caps the threads numpy starts with

    # Every machine looks like one with a GPU that can't be used: catboost must not reach for it.
    import catboost.utils
    catboost.utils.get_gpu_device_count = lambda: 1
    from qlib.data.dataset.processor import ProcessInf
    original = ProcessInf.__call__      # qlib's own: the service replaces it when it opens qlib
    qds._refresh_cache = frozen_refresh(qds)
    built = build(qds)
    check("the dataset is built from the 16 stocks and SPY",
          built.get("success") and built["members"] == len(TICKERS) and built["benchmark"] == "SPY", built)
    if not built.get("success"):
        return
    dataset, err = qds.resolve(built["dataset_id"])
    service = qs.QlibService(dataset)
    check("qlib opens it", service.initialized, err or service.init_error)
    count = share_loaded_data()

    models = panel_models()
    check("the panel's model list is read", len(models) >= 7, models)
    check("the panel lists every network that has a part", set(NETWORKS) <= set(models), models)
    for model in models:
        if ("networks" if model in NETWORKS else "others") not in parts:
            continue
        trained = service.train_model(model, TICKERS, "2023-01-03", "2024-03-28", "2024-04-01", "2024-09-30",
                                      model_config={"n_epochs": 1} if model in NETWORKS else None)
        check(f"{model} trains", trained.get("success"), trained.get("error"))
        if not trained.get("success"):
            continue

        def predict():
            return service.predict(trained["model_id"], [], "2024-10-01", "2024-12-31")

        as_trained = predict() if model == "lightgbm" else None
        service.trained_models.clear()      # each command of the app is a new process
        pred = predict()
        rows = pred.get("predictions", [])
        check(f"{model} scores every name on every day", len(rows) == 64 * len(TICKERS), pred.get("error") or len(rows))
        if not rows:
            continue
        ranking = pred["latest_ranking"]
        check(f"{model} ranks each name by its position, a tied one not at all",
              len(ranking) == len(TICKERS)
              and all(r["rank"] == (None if r["tied"] else k + 1) for k, r in enumerate(ranking)), ranking)
        warnings = [r.get("warning", "") for r in (trained, pred, backtest(service, trained["model_id"]))]
        check(f"{model} is never said to tie the names", not any("cannot tell" in w for w in warnings), warnings)
        tied = tied_share(rows)
        check(f"{model} gives most names a score of their own", tied < 0.5, f"{tied:.0%} share one on an average day")
        if model == "lightgbm":
            check("lightgbm scores the same loaded back from disk", as_trained.get("predictions") == rows)
        if model in ("lightgbm", "catboost"):
            trees = trained.get("trees") or {}
            check(f"{model} keeps at least 100 trees", trees.get("kept", 0) >= 100, trees)
            best = trees.get("best_on_validation", 0)
            warned = f"lowest after {best} tree(s); {trees.get('kept')} were kept" in trained.get("warning", "")
            check(f"{model} says when fewer trees were best", best > 0 and warned == (best < trees["kept"]),
                  (trees, trained.get("warning")))
    if "others" in parts:
        ctest_parts()
        infinities(qs, ProcessInf.__call__, original)
        ties(qs)
        equal_scores(service)
        small_windows(service)
        alias_settings(service)
        stock_list(service)
    check("tables of factors are loaded once and shared", 0 < count["loaded"] < count["asked"], count)


def ctest_parts() -> None:
    """CTest runs every part."""
    listed = re.search(r"foreach\(_part IN ITEMS ([^)]*)\)\s+add_test\(\s+NAME quant_lab_real_prices_",
                       (APP / "tests/CMakeLists.txt").read_text(encoding="utf-8"))
    names = listed.group(1).split() if listed else []
    check("CMakeLists.txt runs exactly the parts of this file", sorted(names) == sorted(PARTS), names)


def infinities(qs, ours, original) -> None:
    """The app's step for infinite values is in use and gives exactly the table of qlib's own."""
    import numpy as np
    import pandas as pd
    check("the app's step for infinite values stands in for qlib's",
          ours is getattr(qs, "_replace_infinities", None), ours)
    days = pd.bdate_range("2024-01-02", periods=45)
    index = pd.MultiIndex.from_product([days, list("abcdefgh")], names=["datetime", "instrument"])
    rng = np.random.default_rng(0)
    values, kind = rng.normal(size=(len(index), 12)), rng.random((len(index), 12))
    values[kind < 0.04] = np.nan
    values[kind < 0.02] = -np.inf
    values[kind < 0.01] = np.inf
    values[index.get_level_values("datetime") == days[3], 0] = np.inf      # no finite value to take a mean of
    table = pd.DataFrame(values, index=index, columns=pd.MultiIndex.from_product([["feature"], range(12)]))
    for what, given in (("a table with infinite values", table),
                        ("a table without one", table.replace([np.inf, -np.inf], 0.0)),
                        ("a table with its rows shuffled", table.sample(frac=1, random_state=0))):
        before = given.copy()
        result, expected = ours(None, given), original(None, given.copy())
        check(f"{what} becomes exactly what qlib makes of it, and is left as it was",
              result.equals(expected) and given.equals(before))


def backtest(service, model_id, **settings) -> dict:
    result = service.run_backtest(model_id, start_date="2024-10-01", end_date="2024-12-31", account=10000, **settings)
    check(f"{model_id} is backtested", result.get("success"), result.get("error"))
    return result


def ties(qs) -> None:
    """Which names are tied, on scores made by hand."""
    import pandas as pd
    days = pd.to_datetime(["2024-01-02"] * 3 + ["2024-01-03"])
    scores = pd.Series([0.1, 0.1 + 1e-9, 0.2, 0.3],
                       index=pd.MultiIndex.from_arrays([days, list("abca")], names=["datetime", "instrument"]))
    check("two equal names of three are tied", list(qs._tied(scores.iloc[:3])) == [True, True, False])
    share = qs._tied_share(scores)
    check("a day with one name does not count", abs(share - 2 / 3) < 1e-9, share)
    check("no day with two scores gives a share of 0",
          qs._tied_share(scores.iloc[3:]) == 0.0 and qs._tied_share(scores * float("nan")) == 0.0)
    check("the warning starts at half of the names",
          qs._tied_warning(0.49, "today", "") is None and "50% of them" in (qs._tied_warning(0.5, "today", "") or ""))


def equal_scores(service) -> None:
    """A model without a split gives every name one score: each result says so and no name has a rank.
    It is an XGBoost model because training refuses a LightGBM or CatBoost one without a split."""
    trained = service.train_model("xgboost", TICKERS, "2023-01-03", "2024-03-28", "2024-04-01", "2024-09-30",
                                  model_config={"min_child_weight": 1e9})
    check("a model with one score for all trains", trained.get("success"), trained.get("error"))
    if not trained.get("success"):
        return
    pred = service.predict(trained["model_id"], [], "2024-10-01", "2024-12-31")
    tested = backtest(service, trained["model_id"])
    for what, result in (("training", trained), ("prediction", pred), ("backtest", tested)):
        warning = result.get("warning", "")
        check(f"{what} says that the names can't be told apart",
              result.get("tied_share") == 1.0 and "cannot tell" in warning and "100% of them" in warning,
              (result.get("error"), result.get("tied_share"), warning))
    ranking = pred.get("latest_ranking", [])
    check("tied names have no rank", len(ranking) == len(TICKERS)
          and all(r["rank"] is None and r.get("tied") is True for r in ranking), ranking)
    both = backtest(service, trained["model_id"], topk=len(TICKERS)).get("warning", "")
    check("the backtest warns about Top-K, then about the ties", 0 <= both.find("Top-K") < both.find("cannot tell"),
          both)


def small_windows(service) -> None:
    """A few hundred training rows: LightGBM's usual leaf size would not allow a single split there."""
    listed = {m["id"]: m["hyperparameters"] for m in service.list_models()["models"]}["lightgbm"]

    def train(names, start, config=None):
        return service.train_model("lightgbm", names, start, "2024-05-31", "2024-06-03", "2024-07-31",
                                   model_config=config)

    for names, start in ((["AAPL", "JPM"], "2024-01-02"), (TICKERS[:5], "2024-04-01")):
        what = f"lightgbm on {len(names)} names from {start}"
        trained = train(names, start)
        check(f"{what} trains", trained.get("success"), trained.get("error"))
        if not trained.get("success"):
            continue
        used = {key: trained["config"].get(key) for key in listed}
        leaf = used.get("min_data_in_leaf", 0)
        check(f"{what} uses the listed settings with smaller leaves",
              0 < leaf < listed["min_data_in_leaf"] and used == {**listed, "min_data_in_leaf": leaf}, (used, listed))
        pred = service.predict(trained["model_id"], [], "2024-10-01", "2024-12-31")
        rows = pred.get("predictions", [])
        check(f"{what} scores every name on every day", len(rows) == 64 * len(names), pred.get("error") or len(rows))
        if rows:
            tied = tied_share(rows)
            check(f"{what} gives most names a score of their own", tied < 0.5,
                  f"{tied:.0%} share one on an average day, {trained.get('trees')}")

    saved = set(service.trained_models)
    refused = train(["AAPL", "JPM"], "2024-01-02", {"min_data_in_leaf": 100})
    check("a model without a single split is refused and not saved",
          not refused.get("success") and "the same score" in refused.get("error", "")
          and set(service.trained_models) == saved, refused)


def alias_settings(service) -> None:
    """LightGBM knows its settings by several names; the caller's value counts under each of them."""
    in_booster = {"lambda_l2": 0, "min_data_in_leaf": 20, "bagging_fraction": 1.0, "feature_fraction": 1.0}
    main_names = {**in_booster, "num_boost_round": 120, "early_stopping_rounds": 110}
    aliases = {"reg_lambda": 0, "min_child_samples": 20, "subsample": 1.0, "colsample_bytree": 1.0,
               "n_estimators": 120, "early_stopping_round": 110}
    configs, scores = [], []
    for settings in (None, main_names, aliases):
        trained = service.train_model("lightgbm", TICKERS, "2023-01-03", "2024-03-28", "2024-04-01", "2024-09-30",
                                      model_config=settings)
        if not trained.get("success"):
            check(f"lightgbm trains with {settings}", False, trained.get("error"))
            return
        configs.append(trained["config"])
        used = service.trained_models[trained["model_id"]]["model"].model.params
        scores.append(service.predict(trained["model_id"], [], "2024-10-01", "2024-12-31").get("predictions"))
    check("lightgbm trains with the values given under alias names",
          {key: used.get(key) for key in in_booster} == in_booster, used)
    check("the result lists each setting once, with the caller's value",
          configs[2] == configs[1] == {**configs[0], **main_names}, configs)
    check("alias names give the scores of the main names, not of the defaults",
          bool(scores[2]) and scores[2] == scores[1] != scores[0])


def stock_list(service) -> None:
    """On a built-in list a backtest says that the stocks were picked with hindsight; its figures stay."""
    trained = service.train_model("linear", TICKERS, "2023-01-03", "2024-03-28", "2024-04-01", "2024-09-30")
    check("linear trains for the stock list", trained.get("success"), trained.get("error"))
    if not trained.get("success"):
        return

    def summary() -> str:
        return next((row["metrics_summary"] for row in service.list_trained_models()["models"]
                     if row["id"] == trained["model_id"]), "")

    custom = service.dataset
    own, own_summary = backtest(service, trained["model_id"]), summary()
    check("a backtest on one's own tickers has no note about a list",
          "stock_list" not in own and "backtest" in own_summary and "hindsight" not in own_summary,
          (own.get("stock_list"), own_summary))
    service.dataset = {**custom, "universe": "starter", "universe_label": "Starter", "universe_as_of": "2026-11-17"}
    try:
        listed, listed_summary = backtest(service, trained["model_id"]), summary()
    finally:
        service.dataset = custom
    told = listed.get("stock_list") or {}
    check("a backtest on a built-in list says it was made with hindsight",
          told.get("hindsight") is True and told.get("names") == len(TICKERS)
          and all(word in told.get("note", "") for word in ("Starter", "2026-11-17", "hindsight")), told)
    check("the saved model says it too", "2026-11-17" in listed_summary and "hindsight" in listed_summary,
          listed_summary)
    check("the note changes nothing else in the result",
          bool(own.get("metrics")) and {k: v for k, v in listed.items() if k != "stock_list"} == own,
          (own.get("metrics"), listed.get("metrics")))

    # The same stocks in equal parts, worked out here from the frozen prices.
    import pandas as pd
    bars = pd.read_csv(FROZEN, parse_dates=["Date"])
    shown = [row["date"] for row in own.get("equity_curve") or [{"date": END}]]  # qlib leaves out the last day
    bars = bars[bars.Symbol.isin(TICKERS) & bars.Date.between(shown[0], shown[-1])].sort_values("Date")
    growth = bars.groupby("Symbol").AdjClose.agg(lambda c: c.iloc[-1] / c.iloc[0]).mean() * (1 - 0.0005)
    m = own.get("metrics") or {}
    got = m.get("equal_weight_return")
    check("equal parts earn what the prices say", got is not None and abs(1 + got - growth) < 1e-3, (got, growth))
    check("all the stocks were held", own.get("equal_weight") == {"names": len(TICKERS), "of": len(TICKERS)},
          own.get("equal_weight"))
    last = (own.get("equity_curve") or [{}])[-1]
    check("the chart ends on the figures shown", got is not None and abs(last.get("equal_weight", 0) - 1 - got) < 1e-9
          and abs(last.get("benchmark", 0) - 1 - m.get("benchmark_return", 9)) < 1e-9, last)
    check("the difference is the model's return minus that of the equal parts",
          got is not None and abs(m["total_return"] - got - m["model_minus_equal_weight"]) < 1e-9, m)


def main() -> int:
    freezing = "--freeze" in sys.argv[1:]
    parts = [arg for arg in sys.argv[1:] if arg != "--freeze"] or PARTS
    if not set(parts) <= set(PARTS):
        print(f"Unknown part in: {' '.join(parts)}. The parts are: {', '.join(PARTS)}")
        return 2
    needed = ("pandas", "yfinance") if freezing else ("qlib", "torch", "lightgbm", "xgboost", "catboost")
    missing = [m for m in needed if importlib.util.find_spec(m) is None]
    if missing:
        print(f"SKIP: not installed: {', '.join(missing)}")
        return 77
    sys.path.insert(0, str(APP / "scripts" / "ai_quant_lab"))
    if freezing:
        return freeze()
    run(parts)
    print(f"{len(FAILS)} failure(s)")
    return 1 if FAILS else 0


# qlib loads data in worker processes, which may import this file again.
if __name__ == "__main__":
    sys.exit(main())
