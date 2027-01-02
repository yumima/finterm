#!/bin/sh
# tests/installer/test_install_sh.sh — the terminal installer (app/packaging/linux/install.sh, served as hanlexon.github.io/finterm/install.sh)
# on throwaway files: a stand-in "AppImage" (a script that records how it was
# started) behind a manifest of its own, in a home of its own. Nothing is
# downloaded from the network and nothing is installed.
#   - the manifest's Linux entry is the one read, its file is checked against
#     its SHA-256 and started with --install, with no display needed;
#   - a wrong checksum, a page that is not the manifest, and an install that
#     fails each end with an error — and the download is gone every time;
#   - under sudo it refuses before anything is fetched.
# Usage: test_install_sh.sh <path to install.sh>

set -u
SCRIPT="${1:?usage: test_install_sh.sh install.sh}"
[ "$(uname -s)" = Linux ] && [ "$(uname -m)" = x86_64 ] || { echo "skip - not Linux x86-64"; exit 0; }
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
FAILS=0
check() { # description, command...
    desc="$1"; shift
    if "$@"; then echo "ok   - $desc"; else echo "FAIL - $desc"; FAILS=$((FAILS + 1)); fi
}

# The stand-in: records its arguments and what it was told about a display.
image() { # exit code
    cat > "$T/image" <<IMG
#!/bin/sh
echo "args=\$* qpa=\${QT_QPA_PLATFORM:-} unpacked=\${APPIMAGE_EXTRACT_AND_RUN:-}" > "$T/started"
cat "$T/answer"
exit $1
IMG
}
manifest() { # sha256 of the Linux entry
    cat > "$T/updates.json" <<JSON
{
  "schema-version": 2,
  "updates": {
    "windows-x64": {
      "latest-version": "9.9.9",
      "download-url": "file://$T/not-this-one",
      "sha256": "0000000000000000000000000000000000000000000000000000000000000000"
    },
    "linux-x64": {
      "latest-version": "1.2.3",
      "download-url": "file://$T/image",
      "sha256": "$1",
      "changelog": "x"
    },
    "macos-universal": {
      "latest-version": "9.9.9",
      "download-url": "file://$T/not-this-one",
      "sha256": "1111111111111111111111111111111111111111111111111111111111111111"
    }
  }
}
JSON
}
run() { # → $T/out, $T/code
    rm -rf "$T/home" "$T/started"; mkdir -p "$T/home"
    # (SUDO_USER: the test itself may be run under sudo.)
    env -u SUDO_USER HOME="$T/home" XDG_CACHE_HOME="$T/home/.cache" \
        FINTERM_INSTALL_MANIFEST="file://$T/updates.json" FINTERM_INSTALL_RELEASES="file://$T/image" "$@" \
        sh "$SCRIPT" $ARGS > "$T/out" 2>&1
    echo $? > "$T/code"
}
ARGS=""
answer() { printf '%s\n' "$1" > "$T/answer"; }
OK='{"action":"install","done":["installed"],"error":"","ok":true,"warning":""}'
code() { [ "$(cat "$T/code")" -eq "$1" ]; }
no_leftover() { [ -z "$(find "$T/home/.cache" -mindepth 1 2>/dev/null)" ]; }
sum() { sha256sum "$T/image" | cut -d' ' -f1; }

command -v curl >/dev/null 2>&1 || { echo "skip - file:// manifests need curl"; exit 0; }

# ── The good path ───────────────────────────────────────────────────────────
image 0; answer "$OK"; manifest "$(sum)"; run
check "install: exits 0" code 0
check "install: the Linux entry's file is started with --install, unpacked, no display needed" \
    grep -qsx 'args=--install qpa=offscreen unpacked=1' "$T/started"
check "install: reports the Linux version" grep -q 'finterm 1.2.3 is installed' "$T/out"
check "install: says how to start it" grep -q 'or run: finterm' "$T/out"
check "install: the download is removed" no_leftover

# ── Options are passed on; others are refused ───────────────────────────────
ARGS="--replace --no-favourite"; run; ARGS=""
check "options: passed on to --install" grep -qs '^args=--install --replace --no-favourite ' "$T/started"
ARGS="--purge"; run; ARGS=""
check "options: an unknown one is an error" code 1
check "options: an unknown one starts nothing" [ ! -e "$T/started" ]

# ── Installed, but the app could not make its command ───────────────────────
answer '{"action":"install","error":"","ok":true,"warning":"could not make the command: \"finterm\" is your own file"}'; run
check "warning: still a success" code 0
check "warning: the app's words are shown, quotes and all" grep -q 'could not make the command: "finterm" is your own file' "$T/out"
check "warning: does not claim the command works" sh -c "! grep -q 'or run: finterm' '$T/out'"

# ── Over an installed finterm: an update ────────────────────────────────────
answer "$OK"
run_update() {
    rm -rf "$T/home" "$T/started"; mkdir -p "$T/home/Applications"; : > "$T/home/Applications/finterm.AppImage"
    env -u SUDO_USER HOME="$T/home" XDG_CACHE_HOME="$T/home/.cache" \
        FINTERM_INSTALL_MANIFEST="file://$T/updates.json" FINTERM_INSTALL_RELEASES="file://$T/image" \
        sh "$SCRIPT" > "$T/out" 2>&1
    echo $? > "$T/code"
}
run_update
check "update: says updated, and to restart" grep -q 'quit and start it again' "$T/out"
check "update: no first-start note" sh -c "! grep -q 'first start' '$T/out'"

# ── A manifest naming a download that is not a finterm release ──────────────
manifest "$(sum)"; sed -i "s|file://$T/image|file://$T/elsewhere|" "$T/updates.json"; run
check "foreign download: an error" code 1
check "foreign download: says so" grep -q "outside finterm's releases" "$T/out"
check "foreign download: nothing is started" [ ! -e "$T/started" ]

# ── A download that is not what the manifest lists ──────────────────────────
image 0; answer "$OK"; manifest "$(printf x | sha256sum | cut -d' ' -f1)"; run
check "checksum: a mismatch is an error" code 1
check "checksum: says so" grep -q 'does not match its checksum' "$T/out"
check "checksum: the file is never started" [ ! -e "$T/started" ]
check "checksum: the download is removed" no_leftover

# ── A page that is not the manifest (a proxy's sign-in page, an error page) ─
image 0; printf '<html><body>Sign in</body></html>\n' > "$T/updates.json"; run
check "not a manifest: an error" code 1
check "not a manifest: says so" grep -q 'unexpected content' "$T/out"
check "not a manifest: nothing is started" [ ! -e "$T/started" ]

# ── The install itself fails ────────────────────────────────────────────────
image 1; answer '{"action":"install","ok":false,"error":"no room in \"the folder\" here"}'; manifest "$(sum)"; run
check "install fails: an error" code 1
check "install fails: the app's reason is shown whole" grep -q 'no room in "the folder" here' "$T/out"
answer '{"action":"install","ok":false,"error":"a finterm of unknown version is installed in /x (it may be newer); replace it with --install --replace"}'; run
check "unknown version: the way to replace it through this script is given" grep -q 'sh -s -- --replace' "$T/out"
check "install fails: the download is removed" no_leftover

# ── Under sudo ──────────────────────────────────────────────────────────────
# (id is stood in for: the test is not run as root.)
mkdir -p "$T/bin"; printf '#!/bin/sh\necho 0\n' > "$T/bin/id"; chmod +x "$T/bin/id"
image 0; answer "$OK"; manifest "$(sum)"; run PATH="$T/bin:$PATH" SUDO_USER=someone
check "sudo: refused" code 1
check "sudo: says so" grep -q 'without sudo' "$T/out"
check "sudo: nothing is started" [ ! -e "$T/started" ]

[ "$FAILS" -eq 0 ] || { echo "$FAILS check(s) failed"; exit 1; }
echo "all passed"
