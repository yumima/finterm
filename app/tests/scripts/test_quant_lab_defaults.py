#!/usr/bin/env python3
"""AI Quant Lab: the LightGBM and CatBoost settings list_models shows are those train_model uses.

Runs train_model up to the point where it builds the model. Stand-ins replace qlib, LightGBM and
the model class; the last one records the settings it is given and stops the run there.
It also reads the C++ sources: the number of models the lab names, and the models it marks as ones to
train, are those of list_models and of the Train Model combo box.
stdlib only; the stand-ins are used even where the real packages are installed.
"""
import re
import sys
import types
from pathlib import Path

APP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(APP / "scripts/ai_quant_lab"))
import qlib_service as qs  # noqa: E402

# Not shown in the list: the thread caps, and CatBoost's switch for its log files.
NOT_SHOWN = ("num_threads", "thread_count", "allow_writing_files")

failures = []


def check(ok: bool, what: str) -> None:
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


class Rows(list):
    def dropna(self):
        return self


class Dataset:
    rows = 5000     # a long window: min_data_in_leaf is not lowered

    def prepare(self, *_args, **_kwargs):
        return Rows(range(self.rows))


def stand_in_modules() -> None:
    """The two imports train_model makes before it builds a tree model."""
    for name in ("qlib", "qlib.data", "qlib.data.dataset", "qlib.data.dataset.handler",
                 "lightgbm", "lightgbm.basic"):
        sys.modules[name] = types.ModuleType(name)
    sys.modules["qlib.data.dataset.handler"].DataHandlerLP = types.SimpleNamespace(DK_L="learn")
    sys.modules["lightgbm.basic"]._ConfigAliases = types.SimpleNamespace(get_by_alias=lambda name: {name})


def make_service():
    service = object.__new__(qs.QlibService)
    service.dataset = {"id": "t", "name": "t", "calendar_start": "2020-01-01", "calendar_end": "2025-12-31"}
    service._data_error = lambda: None
    service._window = lambda start, end: (start, end, None)
    service._instrument_arg = lambda instruments: instruments
    service._pool_members = lambda *_args: ["a", "b"]
    return service


def trained_with(service, model: str, model_config=None):
    """The settings train_model hands to the model, or None when it never got that far."""
    seen = []

    def model_class(**kwargs):
        seen.append(kwargs)
        raise RuntimeError("stopped by the test")

    qs._model_class = lambda _model_type: model_class
    reply = service.train_model(model, ["a", "b"], "2024-01-01", "2024-12-31", "2025-01-01", "2025-06-30",
                                model_config=model_config)
    if not seen:
        print(f"      {model}: {reply}")
        return None
    return seen[0]


def shown(service, model: str) -> dict:
    return dict(next(m["hyperparameters"] for m in service.list_models()["models"] if m["id"] == model))


def short_windows(service) -> None:
    """Under 1000 training rows LightGBM gets a smaller min_data_in_leaf, by the rule the list states."""
    entry = next(m for m in service.list_models()["models"] if m["id"] == "lightgbm")
    check("min_data_in_leaf to a tenth of the training rows (at least 1)" in entry["description"],
          "lightgbm: the list says when min_data_in_leaf is lowered")
    listed = entry["hyperparameters"]
    long_window = Dataset.rows
    for rows, leaf in ((1000, 100), (999, 99), (300, 30), (5, 1)):
        Dataset.rows = rows
        used = trained_with(service, "lightgbm") or {}
        compared = {k: v for k, v in used.items() if k not in NOT_SHOWN}
        check(compared == {**listed, "min_data_in_leaf": leaf},
              f"lightgbm: {rows} training rows use the list with min_data_in_leaf {leaf}")
    Dataset.rows = long_window


def model_counts(service) -> None:
    """The numbers and names of models in the C++ sources are those of list_models and Train Model."""
    def source(path: str) -> str:
        return (APP / "src" / path).read_text(encoding="utf-8")

    def names(pattern: str, text: str) -> list:
        found = re.search(pattern, text, re.S)
        return re.findall(r'"([^"]+)"', found.group(1)) if found else []

    lab_types = source("services/ai_quant_lab/AIQuantLabTypes.h")
    displays = source("screens/ai_quant_lab/QuantModulePanel_CoreDisplays.cpp")
    listed = [m["id"] for m in service.list_models()["models"]]

    number = re.search(r"\bkListedModels = (\d+);", lab_types)
    check(number is not None and int(number.group(1)) == len(listed),
          f"kListedModels is the number of models in list_models ({len(listed)})")
    trainable = names(r"trainable_models\(\) \{(.*?)\n\}", lab_types)
    offered = names(r"ml_type->addItems\(\{(.*?)\}\)", source("screens/ai_quant_lab/QuantModulePanel_Misc.cpp"))
    check(bool(trainable) and trainable == offered,
          f"trainable_models() is what Train Model offers\n      list:  {trainable}\n      combo: {offered}")
    check(bool(trainable) and set(trainable) <= set(listed), "every model to train is in list_models")

    library = re.search(r'\{"model_library".*?\)\},', lab_types, re.S)
    check(library is not None and "kListedModels" in library.group(0) and "trainable_models()" in library.group(0),
          "Model Library's description gives both numbers")
    block = re.search(r'if \(command == "list_models"\) \{(.*?)\n    \}\n', displays, re.S)
    check(block is not None and "trainable_models()" in block.group(1),
          "LIST ALL MODELS marks the models of trainable_models()")
    for claim in ("30+ ML", "Real-time", "Few-shot", "AutoML", "latency optimization"):
        check(claim not in lab_types, f"no module description says {claim!r}")


def main() -> int:
    qs._handler_config = lambda *_args, **_kwargs: {}
    qs.init_instance_by_config = lambda _config: Dataset()
    service = make_service()
    qs._models_available = lambda: {}   # what is installed does not matter here
    stand_in_modules()

    for model in ("lightgbm", "catboost"):
        listed, used = shown(service, model), trained_with(service, model)
        check(used is not None, f"{model}: training reaches the model")
        if used is None:
            continue
        compared = {k: v for k, v in used.items() if k not in NOT_SHOWN}
        check(listed == compared, f"{model}: the list shows what training uses\n"
                                  f"      list:     {listed}\n      training: {compared}")

        own = trained_with(service, model, {"learning_rate": 0.5})
        check(own is not None and own["learning_rate"] == 0.5, f"{model}: a setting of one's own reaches the model")
        check(shown(service, model) == listed, f"{model}: it does not change the list")
        check(trained_with(service, model) == used, f"{model}: it does not change the next training")

    short_windows(service)
    model_counts(service)

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
