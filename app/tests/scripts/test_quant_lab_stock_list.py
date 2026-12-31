#!/usr/bin/env python3
"""AI Quant Lab: a model backtest on a built-in stock list says that the list was made with hindsight.

The lists of qlib_universes.json hold the companies that are large on the day they were compiled; a
backtest applies them to the years before. The date told must be the one stored with the dataset.
stdlib only; the backtest itself runs in test_quant_lab_real_prices.py.
"""
import inspect
import re
import sys
from pathlib import Path

APP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(APP / "scripts/ai_quant_lab"))
import qlib_service as qs  # noqa: E402

DISPLAY = APP / "src/screens/ai_quant_lab/QuantModulePanel_CoreDisplays.cpp"
PAST = ("2024-01-02", "2024-12-31")

failures = []


def check(ok: bool, what: str) -> None:
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


def dataset(universe: str, label: str, as_of) -> dict:
    return {"id": f"yahoo_{universe}", "source": "yahoo", "universe": universe, "universe_label": label,
            "universe_as_of": as_of}


def notes() -> None:
    lists = qs.qds.load_universes()
    as_of = lists["as_of"]
    check({"starter", "us_large"} <= set(lists["universes"]), "the built-in lists are read")
    for universe, entry in lists["universes"].items():
        label = entry["label"]
        built = dataset(universe, label, as_of)
        past = qs._stock_list(built, 12, *PAST) or {}
        check(past.get("hindsight") is True and past.get("names") == 12 and past.get("label") == label
              and past.get("as_of") == as_of, f"{universe}: a period before the list's date is hindsight")
        check(all(word in past.get("note", "") for word in (label, as_of, "flattered by hindsight")),
              f"{universe}: the note has the list's name, its date and the word")

        after = qs._stock_list(built, 12, as_of, "2099-12-31") or {}
        check(after.get("hindsight") is False and label in after.get("note", "") and as_of in after.get("note", "")
              and "not flattered by hindsight" in after.get("note", ""),
              f"{universe}: a period from the list's date on is not")

        stored = qs._stock_list(dataset(universe, label, "2020-02-03"), 12, "2020-02-02", "2020-12-31") or {}
        check(stored.get("hindsight") is True and "2020-02-03" in stored.get("note", "")
              and as_of not in stored.get("note", ""), f"{universe}: the date is the one stored with the dataset")

        undated = qs._stock_list(dataset(universe, label, None), 12, "2099-01-01", "2099-12-31") or {}
        check(undated.get("hindsight") is True and undated.get("as_of") is None
              and "an unknown date" in undated.get("note", ""), f"{universe}: a list without a date is hindsight")

    check(qs._stock_list(dataset("custom", "Custom", None), 12, *PAST) is None, "one's own tickers get no note")
    check(qs._stock_list({"id": "us_data", "source": "public"}, 12, *PAST) is None, "a public dataset gets no note")


def equal_parts() -> None:
    nan = float("nan")
    values, held = qs._equal_weight_curve({"a": [10, 20, 40], "b": [10, 5, nan], "c": [nan, 7, 14]}, 0)
    check(values == [1.0, 1.25, 2.25] and held == 2,
          "equal parts: a name without a first price is left out, one without a later price keeps its worth")
    values, held = qs._equal_weight_curve({"a": [10, 20]}, 0.01)
    check([round(v, 9) for v in values] == [0.99, 1.98] and held == 1, "the buying cost is taken once")
    check(qs._equal_weight_curve({"c": [nan, 7]}, 0) == ([], 0) == qs._equal_weight_curve({}, 0),
          "without a first price there is no curve")


def tooltip() -> None:
    record = {"period": {"start": PAST[0], "end": PAST[1]}, "annualized_return": 0.1, "sharpe_ratio": 1.0,
              "max_drawdown": -0.05}
    plain = "backtest 2024-01-02 to 2024-12-31: annualised 10.0%, Sharpe 1.00, max drawdown -5.0%"

    def summary(**more) -> str:
        return qs.QlibService._metrics_summary(None, {**record, **more})

    check(summary() == plain and summary(stock_list=None) == plain, "a record without a note reads as before")
    check(summary(stock_list={"as_of": "2020-02-03", "hindsight": True})
          == plain + " (stock list of 2020-02-03 applied to the past: flattered by hindsight)",
          "a record with hindsight says so, with the date")
    check("stock list of an unknown date" in summary(stock_list={"as_of": None, "hindsight": True}),
          "a record without a date says so")
    check(summary(stock_list={"as_of": "2020-02-03", "hindsight": False}) == plain,
          "a record without hindsight reads as before")


def wiring() -> None:
    source = inspect.getsource(qs.QlibService.run_backtest)
    check("_stock_list(self.dataset, len(codes), start_date, end_date)" in source
          and 'result["stock_list"] = stock_list' in source, "run_backtest adds the note to its result")
    check('"stock_list": stock_list' in source, "run_backtest adds the note to the model's record")

    text = DISPLAY.read_text(encoding="utf-8")
    block = re.search(r'\n    if \(command == "run_backtest"\) \{\n(.*?)\n    \}\n', text, re.S)
    block = block.group(1) if block else ""
    places = [block.find(part) for part in ('tr("TOTAL RETURN")', "gs_card_row(row1", 'value("stock_list")',
                                            "addWidget(note)",
                                            "equal_weight_return", "benchmark_return", 'tr("VOLATILITY")')]
    check(-1 not in places and places == sorted(places), "the panel shows the note, then the comparison, under the total return")
    check("model_minus_equal_weight" in block, "the panel shows what the model added")


def main() -> int:
    if not hasattr(qs, "_stock_list"):
        check(False, "qlib_service has _stock_list")
        return 1
    notes()
    equal_parts()
    tooltip()
    wiring()
    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
