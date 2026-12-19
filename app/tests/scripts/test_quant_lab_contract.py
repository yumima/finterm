#!/usr/bin/env python3
"""AI Quant Lab: every command the C++ sends is one its Python script dispatches.

The Quant Lab's panels and its Python CLIs are written separately; the commonest break between
them is a command one side renames and the other never hears of ("Unknown command" at run time).
This reads the C++ that starts the scripts and checks each (script, command) pair it can see
statically against the script's own source:

  * run_module("<module id>", "<command>"...)       the module id names the script
    (src/services/ai_quant_lab/AIQuantLabTypes.h)
  * run_python[_cached]("<script>", {"<command>"...), run_job("<script>", {"<command>"...)
  * the MCP tool table (src/mcp/tools/QuantLabTools.cpp): {"<module id>", "<command>", "quant_..."}

A command counts as dispatched when the script holds it as a string literal (the dispatch
tables and if-chains all name it that way). stdlib only; no Python package is imported.
"""
import re
import sys
from pathlib import Path

APP = Path(__file__).resolve().parents[2]
SRC = APP / "src"
SCRIPTS = APP / "scripts"

TYPES_H = SRC / "services/ai_quant_lab/AIQuantLabTypes.h"
SOURCES = sorted((SRC / "services/ai_quant_lab").glob("*.cpp")) + sorted(
    (SRC / "screens/ai_quant_lab").glob("*.cpp")) + [SRC / "mcp/tools/QuantLabTools.cpp"]

# Our own agent runners (agents/*), not part of the imported Quant Lab, have their own tests.
OWN_SCRIPTS = ("agents/",)


def module_scripts() -> dict:
    text = TYPES_H.read_text(encoding="utf-8")
    pairs = re.findall(r'\{"(\w+)",\s*"[^"]*",.*?"([\w/]+\.py)"', text, flags=re.S)
    if not pairs:
        raise SystemExit(f"no module list found in {TYPES_H}")
    return dict(pairs)


def literal_in(script: str, command: str) -> bool:
    path = SCRIPTS / script
    if not path.is_file():
        return False
    src = path.read_text(encoding="utf-8", errors="replace")
    return f'"{command}"' in src or f"'{command}'" in src


def calls() -> list:
    """(source file:line, script, command) for every statically visible start."""
    mods = module_scripts()
    found = []
    for f in SOURCES:
        text = f.read_text(encoding="utf-8")
        line_of = lambda pos: text.count("\n", 0, pos) + 1  # noqa: E731
        where = lambda pos: f"{f.relative_to(APP)}:{line_of(pos)}"  # noqa: E731
        starts = list(re.finditer(r'run_module\(\s*"(\w+)"\s*,\s*"(\w+)"', text))
        starts += list(re.finditer(r'\{\s*"(\w+)"\s*,\s*"(\w+)"\s*,\s*"quant_\w+"', text))  # MCP tools
        for m in starts:
            mod, cmd = m.groups()
            if mod not in mods:
                found.append((where(m.start()), f"<unknown module {mod}>", cmd))
            else:
                found.append((where(m.start()), mods[mod], cmd))
        for m in re.finditer(r'(?:run_python(?:_cached)?|run_job)\(\s*"([\w/]+\.py)"\s*,\s*\{\s*"(\w+)"', text):
            script, cmd = m.groups()
            found.append((where(m.start()), script, cmd))
    return [c for c in found if not c[1].startswith(OWN_SCRIPTS)]


def main() -> int:
    found = calls()
    if len(found) < 40:  # the parse broke, not the contract: say so rather than pass on nothing
        print(f"FAIL: only {len(found)} starts found; the call forms changed")
        return 1
    bad = [(w, s, c) for (w, s, c) in found if not literal_in(s, c)]
    for w, s, c in bad:
        print(f"FAIL {w}: {s} has no command '{c}'")
    print(f"{len(found) - len(bad)}/{len(found)} (script, command) starts dispatched")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
