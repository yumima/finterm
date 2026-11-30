#!/usr/bin/env bash
# tests/setup/test_first_run.sh — what finterm's first-run Python setup does
# when things go wrong, on the real program, with stand-in tools: a `uv` and a
# `python` that are shell scripts, in a home of their own. Nothing is
# downloaded; each case takes a few seconds.
#
#   1. The packages cannot be installed at all (the network gone): setup
#      FAILS and says why — it is not "done", and finterm is not opened empty.
#   2. A few packages will not install: finterm opens; the NEXT start opens it
#      at once and retries behind it — not the whole setup screen again.
#   3. The check at start is slow once (a cold disk) while everything is in
#      place: finterm opens — not a screen saying "already complete" for good.
#
# Each was seen to go the wrong way before its fix (2026-11-30).
#
# Usage: test_first_run.sh <path to finterm's binary>      (needs a display: xvfb-run -a …)
# Safe beside a finterm in use: its own HOME, and a profile of its own — one
# finterm per profile, so it cannot be taken for, or reach, anyone's session.
set -uo pipefail
BIN="$(readlink -f "${1:?usage: test_first_run.sh <finterm binary>}")"
LOCKS="$(dirname "${BIN}")/resources/locks"
[ -x "${BIN}" ] && [ -d "${LOCKS}" ] || { echo "no finterm binary with resources/locks beside it at ${BIN}"; exit 2; }
PROFILE="firstruncheck"
T="$(mktemp -d)"
RUNNING=""
trap '[ -n "${RUNNING}" ] && kill "${RUNNING}" 2>/dev/null; sleep 1; rm -rf "${T}"' EXIT
FAILS=0
check() { # description, command…
    local desc="$1"; shift
    if "$@"; then echo "ok   - ${desc}"; else echo "FAIL - ${desc}"; FAILS=$((FAILS + 1)); fi
}

# A home with the stand-in tools. $1: what `uv pip install` does (shell, with "$*" its arguments).
make_home() {
    H="${T}/$1"; ROOT="${H}/.local/share/finterm"; LOG="${ROOT}/profiles/${PROFILE}/logs/finterm.log"
    mkdir -p "${ROOT}/uv" "${ROOT}/python/bin"
    printf '#!/bin/sh\n%s\n[ "$1" = "--version" ] && echo "Python 3.12.7"\nexit 0\n' "${3:-}" > "${ROOT}/python/bin/python3.12"
    cat > "${ROOT}/uv/uv" <<UV
#!/bin/sh
echo "\$*" >> "${H}/uv-calls.txt"
case "\$1 \$2" in
  "--version "*) echo "uv 0.7.12" ;;
  "python find") echo "${ROOT}/python/bin/python3.12" ;;
  "python install") exit 0 ;;
  "venv "*) mkdir -p "\$2/bin"; echo "home = x" > "\$2/pyvenv.cfg"; printf '#!/bin/sh\nexit 0\n' > "\$2/bin/python3"; chmod +x "\$2/bin/python3" ;;
  "pip install") $2 ;;
  "pip list"|"pip uninstall"|"cache prune") exit 0 ;;
  *) exit 1 ;;
esac
UV
    chmod +x "${ROOT}/uv/uv" "${ROOT}/python/bin/python3.12"
}
# Both environments in place and marked ready, as after a setup that worked.
installed() {
    for n in numpy1 numpy2; do
        mkdir -p "${ROOT}/venv-${n}/bin"; echo "home = x" > "${ROOT}/venv-${n}/pyvenv.cfg"
        printf '#!/bin/sh\nexit 0\n' > "${ROOT}/venv-${n}/bin/python3"; chmod +x "${ROOT}/venv-${n}/bin/python3"
        sha256sum "${LOCKS}/requirements-${n}-linux-x64.lock" | cut -d' ' -f1 > "${ROOT}/venv-${n}/.packages_installed"
    done
}
# Start finterm; back when its log has a line matching $1 (40 s at most), then stop it.
run_until() {
    rm -f "${LOG}"
    env -u XDG_DATA_HOME -u XDG_CONFIG_HOME HOME="${H}" "${BIN}" --profile "${PROFILE}" > "${H}/out.txt" 2>&1 &
    RUNNING=$!
    for _ in $(seq 1 80); do grep -Eq "$1" "${LOG}" 2>/dev/null && break; sleep 0.5; done
    sleep 2 # (the log is written in batches; and what follows the line has its moment)
    kill "${RUNNING}" 2>/dev/null; wait "${RUNNING}" 2>/dev/null; RUNNING=""
}
logged() { grep -Eq "$1" "${LOG}" 2>/dev/null; }

# ── 1. Nothing can be installed ─────────────────────────────────────────────
make_home none 'echo "error: Failed to fetch: Network is unreachable (os error 101)" >&2; exit 2'
run_until 'run_setup FAILED|Application ready'
check "nothing installs: setup fails, and says it failed" logged 'run_setup FAILED: Package installation failed'
check "… with the tool's own reason" logged 'Package installation failed \(.*Network is unreachable'
check "… finterm is not opened" bash -c "! grep -q 'Application ready' '${LOG}'"
check "… and setup is not recorded as done" [ ! -e "${ROOT}/.setup_complete" ]
check "… without trying every package one by one" [ "$(grep -c '^pip install' "${H}/uv-calls.txt")" -lt 60 ]

# ── 2. A few packages will not install ──────────────────────────────────────
make_home few 'case " $* " in *" -r "*|*vectorbt*|*zipline*) echo "error: No solution found" >&2; exit 1 ;; *) exit 0 ;; esac'
run_until 'Application ready|run_setup FAILED'
check "a few fail: finterm opens, saying which" logged 'Setup done without .*vectorbt'
check "… that environment is marked incomplete (not ready, not new)" [ "$(cat "${ROOT}/venv-numpy1/.packages_installed" 2>/dev/null)" = "incomplete" ]
run_until 'Application ready'
check "the next start opens finterm at once" logged 'Application ready'
check "… without the setup screen" bash -c "! grep -q 'showing setup screen' '${LOG}'"
check "… and tries the packages again behind it" logged 'syncing packages in background'

# ── 3. Everything in place, the check at start slow once ────────────────────
make_home slow 'exit 0' "[ \"\$1\" = \"--version\" ] && [ ! -e \"${T}/slow/asked\" ] && { : > \"${T}/slow/asked\"; sleep 7; }"
installed
run_until 'Application ready|check_status RESULT.*needs_setup=NO'
check "a slow first check sends it to the setup screen (the case is the one meant)" logged 'showing setup screen'
check "… which opens finterm" logged 'Application ready'
check "… and records the setup as done" [ -e "${ROOT}/.setup_complete" ]

echo "${FAILS} failure(s)"
[ "${FAILS}" -eq 0 ]
