"""The catalogue: every endpoint, its group, what it computes and its parameters.

The screen builds its tree and its input forms from this list (`cli.py catalog`), and the
test runs every endpoint on its own defaults, so an endpoint exists in exactly one place.
"""
from __future__ import annotations

from typing import Callable

ENDPOINTS: dict[str, dict] = {}

# Group order on the screen.
GROUPS = ["Options", "Volatility", "Bonds & Rates", "Curves", "Calendars"]


def P(name: str, label: str, kind: str, default=None, help: str = "", choices: list | None = None) -> dict:
    """One input. kind: number | int | choice | date | numbers | texts | text.
    `default` fills the form; a date default of "" means today."""
    out = {"name": name, "label": label, "type": kind, "default": default, "help": help}
    if choices is not None:
        out["choices"] = list(choices)
    return out


def endpoint(id: str, group: str, name: str, summary: str, params: list[dict]) -> Callable:
    if group not in GROUPS:
        raise ValueError(f"unknown group {group}")

    def wrap(fn: Callable) -> Callable:
        if id in ENDPOINTS:
            raise ValueError(f"duplicate endpoint {id}")
        ENDPOINTS[id] = {"id": id, "group": group, "name": name, "summary": summary,
                         "params": params, "fn": fn}
        return fn
    return wrap


def defaults(entry: dict) -> dict:
    return {p["name"]: p["default"] for p in entry["params"] if p["default"] is not None}
