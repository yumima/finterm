# tests/lib/standin_home.sh — sourced by the checks that run the real finterm
# against stand-in tools: a home of its own whose `uv` and `python` are shell
# scripts, so any state of the Python setup can be staged offline in seconds.
# Needs: T (a temp folder), BIN (finterm's binary), PROFILE (never "default":
# one finterm per profile — its own keeps it apart from anyone's session).
#
#   make_home NAME 'what `uv pip install` does' ['extra lines for python']
#       → H, ROOT (the data root), LOG (the profile's finterm.log)
#   installed         both environments in place and marked ready, setup recorded as done
#   run_until REGEX   start finterm; when its log has a matching line (40 s at
#                     most), stop it
#   logged REGEX      the log has a matching line

LOCKS="$(dirname "${BIN}")/resources/locks"
[ -x "${BIN}" ] && [ -d "${LOCKS}" ] || { echo "no finterm binary with resources/locks beside it at ${BIN}"; exit 2; }
[ "${PROFILE}" != "default" ] || { echo "these checks never run in the default profile"; exit 2; }
RUNNING=""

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

installed() {
    for n in numpy1 numpy2; do
        mkdir -p "${ROOT}/venv-${n}/bin"; echo "home = x" > "${ROOT}/venv-${n}/pyvenv.cfg"
        printf '#!/bin/sh\nexit 0\n' > "${ROOT}/venv-${n}/bin/python3"; chmod +x "${ROOT}/venv-${n}/bin/python3"
        sha256sum "${LOCKS}/requirements-${n}-linux-x64.lock" | cut -d' ' -f1 > "${ROOT}/venv-${n}/.packages_installed"
    done
    [ "${1:-}" = "not-recorded" ] || echo ok > "${ROOT}/.setup_complete"
}

# (Extra environment for finterm: FINTERM_ENV, an array.)
# Never on the desktop of whoever runs the test: these checks start finterm
# many times. The display must be a test's own (xvfb-run, or Xvfb on :99) —
# not the login session's, which systemd's user environment names.
desktop_display() { systemctl --user show-environment 2>/dev/null | sed -n 's/^DISPLAY=//p'; }
if [ -z "${DISPLAY:-}" ] || { [ "${DISPLAY}" = "$(desktop_display)" ] && [ -z "${FINTERM_TEST_ON_DESKTOP:-}" ]; }; then
    echo "these checks open finterm's windows: run them under xvfb-run (or DISPLAY=:99 with Xvfb there)," >&2
    echo "not on your desktop's display (${DISPLAY:-none})." >&2
    exit 2
fi
start_finterm() {
    # On the X display it is given (a test's own: xvfb-run, or Xvfb :99) and
    # nowhere else: with a Wayland session in the environment Qt would open
    # the window on the desktop of whoever runs the test (seen 2026-11-30).
    env -u XDG_DATA_HOME -u XDG_CONFIG_HOME -u WAYLAND_DISPLAY QT_QPA_PLATFORM=xcb HOME="${H}" "${FINTERM_ENV[@]}" \
        "${BIN}" --profile "${PROFILE}" >> "${H}/out.txt" 2>&1 &
    RUNNING=$!
}
stop_finterm() { # [signal]
    [ -n "${RUNNING}" ] || return 0
    kill "${1:--TERM}" "${RUNNING}" 2>/dev/null; wait "${RUNNING}" 2>/dev/null; RUNNING=""
}
run_until() {
    rm -f "${LOG}"
    start_finterm
    for _ in $(seq 1 80); do grep -Eq "$1" "${LOG}" 2>/dev/null && break; sleep 0.5; done
    sleep 2 # (the log is written in batches; and what follows the line has its moment)
    stop_finterm
}
logged() { grep -Eq "$1" "${LOG}" 2>/dev/null; }
FINTERM_ENV=()
