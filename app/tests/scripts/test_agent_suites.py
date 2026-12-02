#!/usr/bin/env python3
"""The agent runtime's own pytest suites, run from ctest.

scripts/agents carries unit tests beside the code they cover: the agent
facade, persona isolation, agentic memory, the MCP bridge, skills loading,
stream handling and the eval harness (finagent_core/tests, evals/tests,
evals/conformance). They import the agent code the app runs, so they need the
app's Python environment; without it this reports skipped (77) rather than a
failure that says nothing about the code.
"""

import os
import sys

SCRIPTS = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "scripts"))
AGENTS = os.path.join(SCRIPTS, "agents")
SUITES = ["finagent_core/tests", "evals/tests", "evals/conformance"]


def main():
    sys.path[:0] = [SCRIPTS, AGENTS]  # the folders the app runs agent code from
    try:
        import pytest
        import finagent_core.core_agent  # noqa: F401 — the agent environment
    except ImportError as e:
        print(f"skipped: the app's agent Python environment is not present ({e})")
        return 77
    os.chdir(AGENTS)
    return int(pytest.main(["-q", "-p", "no:cacheprovider", *SUITES]))


if __name__ == "__main__":
    sys.exit(main())
