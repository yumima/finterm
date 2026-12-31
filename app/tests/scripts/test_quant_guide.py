#!/usr/bin/env python3
"""docs/how-to/quant-features.md describes the app as it is.

The guide once sent the reader to a button, settings and tools the app does not have. This reads
the names the guide relies on (top-bar buttons, the pages of STRATEGY and QUANT LAB, Quant Lab modules, models,
tools, the paper account's money, the strategy book) from the sources and looks for them in the
guide. stdlib only.

Usage: test_quant_guide.py [guide.md]   (another guide than the repository's, to see it fail)
"""
import json
import re
import sys
from pathlib import Path

APP = Path(__file__).resolve().parents[2]
SRC = APP / "src"
GUIDE = APP.parent / "docs/how-to/quant-features.md"
ALGO = SRC / "screens/algo_trading"
TOOLS = SRC / "mcp/tools"

# Claims of the old guide about things the app does not have.
WRONG = ("Open **Paper Trading**", "OCO", "Stooq", "Settings → AI System", "run id 42")
TOOL_WORD = re.compile(r"\b(?:int__)?((?:narrate|propose|run|list|get|place|cancel|pt|quant|fd)_\w*)")


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def need(pattern: str, path: Path) -> re.Match:
    """The match, or stop: a source that changed its form must not pass on nothing."""
    m = re.search(pattern, read(path), flags=re.S)
    if not m:
        raise SystemExit(f"FAIL: {path.relative_to(APP)} has no match for {pattern}")
    return m


def tool_names() -> set:
    names = set()
    for f in TOOLS.glob("*.cpp"):
        names |= set(re.findall(r'\bt\.name = "(\w+)"', read(f)))
    names |= set(re.findall(r'\{\s*"\w+"\s*,\s*"\w+"\s*,\s*"(quant_\w+)"', read(TOOLS / "QuantLabTools.cpp")))
    return names


def problems(raw: str) -> list:
    text = " ".join(raw.split())  # a name may be wrapped over two lines
    bad = []

    def check(ok, what: str) -> None:
        if not ok:
            bad.append(what)

    # Top bar: both buttons, then the pages of each in their order ("A › B, then C, D").
    lab_types = read(SRC / "services/ai_quant_lab/AIQuantLabTypes.h")
    strategy = [(label, step == "true") for label, step in re.findall(
        r'bar_->add_page\("\w+", tr\("([^"]+)"\), tr\("[^"]*"\)(?:, (true))?\);', read(ALGO / "AlgoTradingScreen.cpp"))]
    strategy = [(label, step or i == 0) for i, (label, step) in enumerate(strategy)]
    lab = [(label, step == "true") for label, step in re.findall(
        r'\{"([A-Z]+)", "[^"]*", (true|false)\}', lab_types)]
    for screen, pages in (("algo_trading", strategy), ("ai_quant_lab", lab)):
        button = need(r'\{"%s",\s*"([^"]+)"\}' % screen, SRC / "ui/navigation/FKeyBar.cpp").group(1)
        check(len(pages) >= 6, f"only {len(pages)} pages found for {button}")
        line = " › ".join(p for p, step in pages if step) + ", then " + ", ".join(p for p, step in pages if not step)
        check(f"**{button}**: {line}" in text, f"the pages are not listed as **{button}**: {line}")
    for page, _ in strategy:
        check(f"| **{page}** |" in text, f"no table row for STRATEGY › {page}")

    # Quant Lab: every module under its stage.
    for module, stage in re.findall(r'\{"\w+", "([^"]+)", "\w+", "([A-Z]+)"', lab_types):
        part = re.search(rf"- \*\*{stage}\*\*: (.*?)(?= - \*\*| Your first model)", text)
        check(part and module in part.group(1), f"{module} is not listed under {stage}")

    # The paper account.
    for button, panel in (("PAPER TRADE", "LearnPanel.cpp"), ("REPLAY LAST YEAR", "PaperPanel.cpp")):
        check(f'tr("{button}")' in read(ALGO / panel), f"{panel} has no button {button}")
        check(f"**{button}**" in text, f"the button {button} is not named")
    capital = need(r"kPaperStartCapital = ([\d.]+);", ALGO / "PaperRules.h").group(1)
    check(capital == "10000.0", f"a paper trade starts with {capital}, not 10000.0")
    check("$10,000" in text, "$10,000 is not named")

    # AI Quant Lab: how many modules, and each one's label.
    labels = [label for _, label, _ in re.findall(  # as in test_quant_lab_contract.py, with the label
        r'\{"(\w+)",\s*"([^"]*)",.*?"([\w/]+\.py)"', read(SRC / "services/ai_quant_lab/AIQuantLabTypes.h"),
        flags=re.S)]
    check(labels, "no module list found in AIQuantLabTypes.h")
    counts = re.findall(r"(\d+) modules", text)
    check(counts and set(counts) == {str(len(labels))}, f"modules: the guide says {counts}, the app has {len(labels)}")
    for label in labels:
        check(label in text, f"module {label} is not named")
    models = re.findall(r'"(\w+)"', need(r"ml_type->addItems\(\{(.*?)\}\)",
                                         SRC / "screens/ai_quant_lab/QuantModulePanel_Misc.cpp").group(1))
    for model in models:
        check(re.search(rf"\b{model}\b", text), f"model {model} is not named")

    # The first dataset: BUILD FROM YAHOO only opens a form, whose BUILD starts the download.
    panel = read(SRC / "screens/ai_quant_lab/QuantModulePanel.cpp")
    for label in ("BUILD FROM YAHOO", "Universe", "From", "BUILD", "UPDATE TO TODAY"):
        check(f'tr("{label}")' in panel, f"the dataset bar has no {label}")
        check(f"**{label}**" in text, f"the dataset bar's {label} is not named")
    for part in re.split(r"\n(?=\d+\. |\||\n)", raw):  # a step, a table row or a paragraph
        check("**BUILD FROM YAHOO**" not in part or "**BUILD**" in part,
              f"BUILD FROM YAHOO without the BUILD that downloads: {' '.join(part.split())[:60]}")

    # The strategy book.
    entries = len(json.loads(read(APP / "resources/knowledge/quant-strategies/_index.json"))["entries"])
    counts = re.findall(r"(\d+) entries", text)
    check(counts and set(counts) == {str(entries)}, f"strategy book: the guide says {counts}, it has {entries}")

    # Every tool named in backticks (or a code block) exists.
    tools = tool_names()
    agent = read(SRC / "storage/sqlite/migrations/v026_quant_critic_agent.cpp")
    named = {w for code in re.findall(r"`([^`]+)`", raw.replace("```", "`")) for w in TOOL_WORD.findall(code)}
    for word in sorted(named):
        if word == "fd_":  # the prefix of a family
            check(any(t.startswith(word) for t in tools), "no tool starts with fd_")
        elif word == "quant_critic":
            check('"quant_critic"' in agent, "the agent quant_critic is not seeded")
        else:
            check(word in tools, f"no tool is called {word}")

    for claim in WRONG:
        check(claim not in text, f"wrong claim: {claim}")
    return bad


def main() -> int:
    guide = Path(sys.argv[1]) if len(sys.argv) > 1 else GUIDE
    bad = problems(read(guide))
    for b in bad:
        print(f"FAIL {b}")
    print(f"{guide.name}: {len(bad)} problem(s)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
