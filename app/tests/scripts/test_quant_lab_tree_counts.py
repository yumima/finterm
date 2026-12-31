#!/usr/bin/env python3
"""AI Quant Lab: a training says which number of trees did best on the validation days, or that it
was not recorded: LightGBM does not with dart boosting, nor with early stopping switched off.

Offline, on the frozen prices of test_quant_lab_real_prices.py, with the real libraries (skipped
with 77 when one is missing).
"""
import sys
from types import SimpleNamespace

import test_quant_lab_real_prices as prices
from test_quant_lab_real_prices import TICKERS, check

NOTICE = "did not record which number of trees did best"


def stand_ins(qs) -> None:
    """The counts of models that recorded no best number of trees."""
    for recorded in (0, -1):
        booster = SimpleNamespace(best_iteration=recorded, current_iteration=lambda: 250)
        counts = qs._tree_counts("lightgbm", SimpleNamespace(model=booster))
        check(f"lightgbm with best_iteration {recorded}: the best is not known and every tree is kept",
              counts == (None, 250) and booster.best_iteration == 250, (counts, booster.best_iteration))
    catboost = SimpleNamespace(best_iteration_=None, tree_count_=250)
    try:
        counts = qs._tree_counts("catboost", SimpleNamespace(model=catboost))
    except TypeError as e:
        counts = repr(e)
    check("catboost without a best iteration: the best is not known", counts == (None, 250), counts)


def trainings(qds, qs) -> None:
    """Real LightGBM trainings, three that record no best number of trees and the default one."""
    qds._refresh_cache = prices.frozen_refresh(qds)
    built = prices.build(qds)
    if not built.get("success"):
        check("the dataset is built", False, built)
        return
    dataset, err = qds.resolve(built["dataset_id"])
    service = qs.QlibService(dataset)
    if not service.initialized:
        check("qlib opens the dataset", False, err or service.init_error)
        return

    def train(settings):
        return service.train_model("lightgbm", TICKERS, "2023-01-03", "2024-03-28", "2024-04-01", "2024-09-30",
                                   model_config=settings)

    for settings in ({"boosting": "dart", "num_boost_round": 120},
                     {"boosting_type": "dart", "num_boost_round": 30},
                     {"boost": "dart", "num_boost_round": 30},
                     {"early_stopping_rounds": 0, "num_boost_round": 120}):
        trained = train(settings)
        kept, warning = settings["num_boost_round"], trained.get("warning", "")
        check(f"lightgbm with {settings} says that the best number of trees is not known",
              trained.get("success") and trained["trees"] == {"kept": kept, "best_on_validation": None}
              and NOTICE in warning and "so it is not known" in warning
              and "with DART boosting LightGBM does not stop early" in warning
              and f"all {kept} were kept" in warning and "lowest after" not in warning,
              (trained.get("error"), trained.get("trees"), warning))

    trained = train(None)
    check("lightgbm with the default settings knows the best number of trees",
          trained.get("success") and isinstance(trained["trees"]["best_on_validation"], int)
          and NOTICE not in trained.get("warning", ""),
          (trained.get("error"), trained.get("trees"), trained.get("warning")))


def run() -> None:
    import qlib_datasets as qds
    import qlib_service as qs

    stand_ins(qs)
    trainings(qds, qs)


# qlib loads data in worker processes, which may import this file again.
if __name__ == "__main__":
    prices.run = lambda *_args: run()      # main() gives it the temporary folders and the skip code
    sys.exit(prices.main())
