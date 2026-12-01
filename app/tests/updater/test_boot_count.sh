#!/usr/bin/env bash
# tests/updater/test_boot_count.sh — the rule that puts the previous version
# back when a just-applied update cannot start (UpdateInstaller: boot_check /
# confirm_boot), on the real program: a home of its own, stand-in Python
# tools, and the record an update leaves ("pending") written by hand.
#
#   1. A version that never gets as far as its window: the third start puts
#      the previous version back — the kept file is in place again, it is
#      started, and the report says "restored".
#   2. A version that comes up: confirmed once its window has been up a
#      moment; the record is gone and nothing is put back.
#   3. A record of another profile's update is left alone.
#   4. The update never happened (this is still the version it came from):
#      the record is dropped.
# (Not here: "a clean quit before the window's moment confirms too" — it can
# only be told from the timer's own confirmation by racing it.)
#
# Usage: test_boot_count.sh <path to finterm's binary>   (needs a display: xvfb-run -a …)
# Linux: it stands in for an installed AppImage by APPIMAGE / APPDIR.
set -uo pipefail
BIN="$(readlink -f "${1:?usage: test_boot_count.sh <finterm binary>}")"
PROFILE="bootcountcheck"
T="$(mktemp -d)"
. "$(dirname "$0")/../lib/standin_home.sh"
trap 'stop_finterm -KILL; sleep 1; rm -rf "${T}"' EXIT
FAILS=0
check() { # description, command…
    local desc="$1"; shift
    if "$@"; then echo "ok   - ${desc}"; else echo "FAIL - ${desc}"; FAILS=$((FAILS + 1)); fi
}
VERSION="$("${BIN}" --version | sed 's/^finterm //')"

# A home where finterm is "installed" and set up, and an update to this very
# build has just been applied over an older one.
#   $1 name  $2 the record's profile  $3 the version it came from
updated_home() {
    make_home "$1" 'exit 0'; installed
    APPS="${H}/Applications"; TARGET="${APPS}/finterm.AppImage"; PREVIOUS="${APPS}/.finterm-previous.AppImage"
    PENDING="${ROOT}/updates/pending.json"; STATUS="${ROOT}/updates/status.json"
    mkdir -p "${APPS}" "${ROOT}/updates"
    echo "the new version" > "${TARGET}"
    printf '#!/bin/sh\necho "the previous version started: $*" >> "%s/previous-started.txt"\n' "${H}" > "${PREVIOUS}"
    chmod +x "${PREVIOUS}"
    printf '{"kind":"appimage","target":"%s","previous":"%s","from":"%s","to":"%s","profile":"%s","starts":0}\n' \
        "${TARGET}" "${PREVIOUS}" "$3" "${VERSION}" "$2" > "${PENDING}"
    # (As an AppImage's runtime sets them: the installed image, and where this program runs from.)
    FINTERM_ENV=(APPIMAGE="${TARGET}" APPDIR="$(dirname "${BIN}")")
}
starts() { python3 -I -c "import json,sys; print(json.load(open(sys.argv[1])).get('starts', 0))" "${PENDING}" 2>/dev/null || echo gone; }
wait_for() { # a command that becomes true, 30 s at most
    for _ in $(seq 1 60); do "$@" && return 0; sleep 0.5; done; return 1
}
counted() { [ "$(starts)" = "$1" ]; }

# ── 1. It never comes up: the third start puts the previous version back ────
updated_home crash "${PROFILE}" "0.0.1"
start_finterm; wait_for counted 1; stop_finterm -KILL
check "a first start that dies is counted" counted 1
start_finterm; wait_for counted 2; stop_finterm -KILL
check "a second one too" counted 2
check "… and nothing has been put back yet" grep -q "the new version" "${TARGET}"
start_finterm
wait_for test -s "${STATUS}"
exited() { ! kill -0 "${RUNNING}" 2>/dev/null; }
wait_for exited # (it hands over to the helper and leaves; a version that stays is stopped below)
check "the third start leaves, handing over to the helper" exited
stop_finterm -KILL
check "the third start puts the previous version back" grep -q "the previous version started" "${TARGET}"
check "… the kept copy is the installed one now, not a second file" [ ! -e "${PREVIOUS}" ]
check "… says so in its report" grep -q '"ok":true.*"message":"restored"' "${STATUS}"
wait_for test -s "${H}/previous-started.txt"
check "… and starts it, in the same profile" grep -q -- "--profile ${PROFILE}" "${H}/previous-started.txt"

# ── 2. It comes up: confirmed, nothing put back ─────────────────────────────
updated_home good "${PROFILE}" "0.0.1"
run_until 'Updated version confirmed'
check "a version whose window stays up is confirmed" logged 'Updated version confirmed'
check "… the record is gone" [ ! -e "${PENDING}" ]
check "… and the new version stays" grep -q "the new version" "${TARGET}"

# ── 3. Another profile's update is not this one's to judge ──────────────────
updated_home other "someoneelse" "0.0.1"
run_until 'Application ready'
check "another profile's record is left as it was" counted 0

# ── 4. The update never happened ────────────────────────────────────────────
updated_home same "${PROFILE}" "${VERSION}"
run_until 'Application ready'
check "still the version it came from: the record is dropped" [ ! -e "${PENDING}" ]
check "… and nothing is put back" grep -q "the new version" "${TARGET}"

echo "${FAILS} failure(s)"
[ "${FAILS}" -eq 0 ]
