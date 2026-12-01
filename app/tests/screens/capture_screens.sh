#!/usr/bin/env bash
# tests/screens/capture_screens.sh — pictures of what a user sees while
# installing finterm, taken from the real program: for a person to look at
# (how it reads, what is cut off, what it says when it fails), which no check
# can judge. Each state is staged with the stand-in tools (tests/lib): nothing
# is downloaded, the lot takes about a minute.
#
#   01-install-offer      started from a download: the offer to install
#   02-setup-working      first start: the Python tools being installed
#   03-setup-failed       the packages cannot be installed (no network)
#   04-setup-some-missing a few packages would not install: what it says before opening
#   05-setup-done         all installed: what it says before opening
#   06-sign-in            what opens after the setup
#
# Usage: capture_screens.sh <path to finterm's binary> <folder for the pictures>
# Needs a display of its own (xvfb-run -a …) and python-xlib + Pillow
# (PYTHONPATH may point at them). Not a check: it fails only when it could
# take no picture at all.
set -uo pipefail
BIN="$(readlink -f "${1:?usage: capture_screens.sh <finterm binary> <output folder>}")"
OUT="$(mkdir -p "${2:?output folder}" && cd "$2" && pwd)"
PROFILE="screenscheck"
T="$(mktemp -d)"
HERE="$(cd "$(dirname "$0")" && pwd)"
. "${HERE}/../lib/standin_home.sh"
trap 'stop_finterm; sleep 1; rm -rf "${T}"' EXIT
TAKEN=0
shot() { python3 "${HERE}/../lib/screenshot.py" "${OUT}/$1.png" && TAKEN=$((TAKEN + 1)); }
# Start finterm; when the command $1 becomes true (30 s at most) and $2 more
# seconds have passed, take picture $3; stop it. The moment is read from what
# finterm puts on disk where there is something (its log is written in
# batches, seconds late: two of these screens are gone by then).
picture() {
    rm -f "${LOG}"
    start_finterm
    for _ in $(seq 1 300); do eval "$1" 2>/dev/null && break; sleep 0.1; done
    sleep "$2"
    shot "$3"
    stop_finterm
}

# 01 — the downloaded file, started where it was saved: not installed yet.
# (Only a release build offers to install itself; a development build has no
# such screen.)
if "${BIN}" --version | grep -q -- '-dev$'; then
    echo "01-install-offer: skipped (a development build does not offer to install)"
else
    make_home offer 'exit 0'; installed
    mkdir -p "${H}/Downloads"; echo "the downloaded file" > "${H}/Downloads/finterm-setup.AppImage"
    FINTERM_ENV=(APPIMAGE="${H}/Downloads/finterm-setup.AppImage" APPDIR="$(dirname "${BIN}")")
    start_finterm; sleep 8; shot 01-install-offer; stop_finterm
    FINTERM_ENV=()
fi

# 02 — the long step, at work.
make_home working 'sleep 60; exit 0'
picture 'grep -q "^pip install" "${H}/uv-calls.txt"' 3 02-setup-working

# 03 — nothing can be installed.
make_home failed 'echo "error: Failed to fetch https://pypi.org/simple/numpy/: Network is unreachable (os error 101)" >&2; exit 2'
picture 'grep -q "run_setup FAILED" "${LOG}"' 1 03-setup-failed

# 04 — a few packages will not install (the message stays six seconds before finterm opens).
make_home some 'case " $* " in *" -r "*|*vectorbt*|*zipline*) echo "error: No solution found" >&2; exit 1 ;; *) exit 0 ;; esac'
picture '[ "$(cat "${ROOT}/venv-numpy1/.packages_installed")" = incomplete ]' 0.3 04-setup-some-missing

# 05 — all of it installed (the message stays a second and a half).
make_home done 'exit 0'
picture '[ -e "${ROOT}/.setup_complete" ]' 0.2 05-setup-done

# 06 — and what opens then.
make_home signin 'exit 0'; installed
picture 'grep -q "Application ready" "${LOG}"' 3 06-sign-in

echo "${TAKEN} picture(s) in ${OUT}"
[ "${TAKEN}" -gt 0 ]
