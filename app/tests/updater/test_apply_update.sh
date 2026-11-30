#!/bin/sh
# tests/updater/test_apply_update.sh — the in-place update helper
# (src/services/updater/scripts/apply-update.sh) on throwaway files:
#   - an AppImage is replaced in one rename, the old one kept as PREVIOUS,
#     and a rollback puts it back;
#   - the helper waits for the app's pid, and changes nothing when it never exits;
#   - a macOS bundle (an unpacked .app stands in for the DMG) is swapped, the
#     old one kept, and rolled back;
#   - every outcome is written to the status file.
# Usage: test_apply_update.sh <path to apply-update.sh>

set -u
HELPER="${1:?usage: test_apply_update.sh apply-update.sh}"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
FAILS=0
check() { # description, command...
    desc="$1"; shift
    if "$@"; then echo "ok   - $desc"; else echo "FAIL - $desc"; FAILS=$((FAILS + 1)); fi
}
status_ok() { grep -q "\"ok\":$1" "$T/status.json"; }

# ── AppImage ────────────────────────────────────────────────────────────────
mkdir -p "$T/apps"
printf 'old' > "$T/apps/finterm.AppImage"; chmod +x "$T/apps/finterm.AppImage"
printf 'new' > "$T/apps/.finterm-update.AppImage"
ino_old=$(ls -i "$T/apps/finterm.AppImage" | awk '{print $1}')
sh "$HELPER" --kind appimage --staged "$T/apps/.finterm-update.AppImage" --target "$T/apps/finterm.AppImage" \
    --previous "$T/apps/.finterm-previous.AppImage" --status "$T/status.json" --from 1.0.0 --to 1.0.1
check "appimage: target is the new version" [ "$(cat "$T/apps/finterm.AppImage")" = new ]
check "appimage: target is executable" [ -x "$T/apps/finterm.AppImage" ]
check "appimage: staged file is gone (renamed, not copied)" [ ! -e "$T/apps/.finterm-update.AppImage" ]
check "appimage: previous version kept" [ "$(cat "$T/apps/.finterm-previous.AppImage")" = old ]
check "appimage: previous is the old file itself (hard link)" \
    [ "$(ls -i "$T/apps/.finterm-previous.AppImage" | awk '{print $1}')" = "$ino_old" ]
check "appimage: status ok" status_ok true
check "appimage: status names the versions" grep -q '"from":"1.0.0","to":"1.0.1"' "$T/status.json"

sh "$HELPER" --kind appimage-rollback --target "$T/apps/finterm.AppImage" \
    --previous "$T/apps/.finterm-previous.AppImage" --status "$T/status.json"
check "appimage rollback: old version back" [ "$(cat "$T/apps/finterm.AppImage")" = old ]
check "appimage rollback: status ok" status_ok true
check "appimage rollback: says restored" grep -q '"message":"restored"' "$T/status.json"

# Missing staged file: nothing changes, status says why.
sh "$HELPER" --kind appimage --staged "$T/apps/.nope" --target "$T/apps/finterm.AppImage" \
    --previous "$T/apps/.finterm-previous.AppImage" --status "$T/status.json"
check "appimage, no staged file: target untouched" [ "$(cat "$T/apps/finterm.AppImage")" = old ]
check "appimage, no staged file: status not ok" status_ok false

# The kept previous version, run by hand, is never its own target.
printf 'kept' > "$T/apps/.finterm-previous.AppImage"
printf 'newest' > "$T/apps/.finterm-update.AppImage"
sh "$HELPER" --kind appimage --staged "$T/apps/.finterm-update.AppImage" --target "$T/apps/.finterm-previous.AppImage" \
    --previous "$T/apps/.finterm-previous.AppImage" --status "$T/status.json"
check "appimage, target is the previous: kept" [ "$(cat "$T/apps/.finterm-previous.AppImage")" = kept ]
check "appimage, target is the previous: status not ok" status_ok false

# A second update replaces the kept previous version.
printf 'mid' > "$T/apps/.finterm-update.AppImage"
sh "$HELPER" --kind appimage --staged "$T/apps/.finterm-update.AppImage" --target "$T/apps/finterm.AppImage" \
    --previous "$T/apps/.finterm-previous.AppImage" --status "$T/status.json"
check "appimage again: previous is the version replaced" [ "$(cat "$T/apps/.finterm-previous.AppImage")" = old ]
check "appimage again: nothing left over" [ ! -e "$T/apps/.finterm-previous.AppImage.tmp" ]

# ── Waits for the app to exit ───────────────────────────────────────────────
printf 'newer' > "$T/apps/.finterm-update.AppImage"
sleep 1 &
APP=$!
sh "$HELPER" --pid "$APP" --kind appimage --staged "$T/apps/.finterm-update.AppImage" \
    --target "$T/apps/finterm.AppImage" --previous "$T/apps/.finterm-previous.AppImage" --status "$T/status.json"
check "waits for the pid, then applies" [ "$(cat "$T/apps/finterm.AppImage")" = newer ]
check "the app had exited first" sh -c "! kill -0 $APP 2>/dev/null"

# ── macOS bundle (an unpacked .app stands in for the DMG) ───────────────────
mkdir -p "$T/Applications/finterm.app/Contents/MacOS" "$T/stage/finterm.app/Contents/MacOS"
printf 'old' > "$T/Applications/finterm.app/Contents/MacOS/finterm"
printf 'new' > "$T/stage/finterm.app/Contents/MacOS/finterm"
sh "$HELPER" --kind macapp --staged "$T/stage/finterm.app" --target "$T/Applications/finterm.app" \
    --previous "$T/Applications/.finterm-previous.app" --status "$T/status.json"
check "macapp: bundle is the new version" [ "$(cat "$T/Applications/finterm.app/Contents/MacOS/finterm")" = new ]
check "macapp: previous bundle kept" [ "$(cat "$T/Applications/.finterm-previous.app/Contents/MacOS/finterm")" = old ]
check "macapp: nothing left over" [ "$(ls -A "$T/Applications" | LC_ALL=C sort | tr '\n' ' ')" = ".finterm-previous.app finterm.app " ]
check "macapp: status ok" status_ok true
sh "$HELPER" --kind macapp-rollback --target "$T/Applications/finterm.app" \
    --previous "$T/Applications/.finterm-previous.app" --status "$T/status.json"
check "macapp rollback: old bundle back" [ "$(cat "$T/Applications/finterm.app/Contents/MacOS/finterm")" = old ]
check "macapp rollback: status ok" status_ok true
check "macapp rollback: nothing left over" [ "$(ls -A "$T/Applications" | tr '\n' ' ')" = "finterm.app " ]

# ── macOS bundle: what can go wrong leaves a whole finterm.app ──────────────
A="$T/Applications"
mac() { sh "$HELPER" --target "$A/finterm.app" --previous "$A/.finterm-previous.app" --status "$T/status.json" "$@"; }
installed() { cat "$A/finterm.app/Contents/MacOS/finterm" 2>/dev/null; }
if [ "$(id -u)" -ne 0 ]; then # (root reads and removes anything: these can't be set up)
    # The copy fails part-way (a file it cannot read): no partial bundle stays.
    printf 'secret' > "$T/stage/finterm.app/Contents/unreadable"; chmod 000 "$T/stage/finterm.app/Contents/unreadable"
    mac --kind macapp --staged "$T/stage/finterm.app"
    check "macapp, copy fails: installed bundle untouched" [ "$(installed)" = old ]
    check "macapp, copy fails: no partial bundle left" [ "$(ls -A "$A" | tr '\n' ' ')" = "finterm.app " ]
    check "macapp, copy fails: status says so" status_ok false
    rm -f "$T/stage/finterm.app/Contents/unreadable"

    # An older kept version that cannot be removed: nothing is moved into it.
    mkdir -p "$A/.finterm-previous.app/held"; printf 'x' > "$A/.finterm-previous.app/held/f"; chmod 500 "$A/.finterm-previous.app/held"
    mac --kind macapp --staged "$T/stage/finterm.app"
    check "macapp, previous can't go: installed bundle untouched" [ "$(installed)" = old ]
    check "macapp, previous can't go: not moved inside it" [ ! -e "$A/.finterm-previous.app/finterm.app" ]
    check "macapp, previous can't go: status says so" status_ok false
    chmod 700 "$A/.finterm-previous.app/held"; rm -rf "$A/.finterm-previous.app"
fi
# The target is missing: nothing to replace, said.
mv "$A/finterm.app" "$A/elsewhere.app"
mac --kind macapp --staged "$T/stage/finterm.app"
check "macapp, target missing: refused" status_ok false
check "macapp, target missing: nothing made" [ "$(ls -A "$A" | tr '\n' ' ')" = "elsewhere.app " ]
# A rollback with the bundle gone (the update died between its renames) restores it.
mv "$A/elsewhere.app" "$A/.finterm-previous.app"
mac --kind macapp-rollback
check "macapp rollback, bundle gone: restored" [ "$(installed)" = old ]
check "macapp rollback, bundle gone: status ok" status_ok true
# The kept version is never its own target.
sh "$HELPER" --kind macapp --staged "$T/stage/finterm.app" --target "$A/finterm.app" --previous "$A/finterm.app" \
    --status "$T/status.json"
check "macapp, target is the previous: kept" [ "$(installed)" = old ]
check "macapp, target is the previous: refused" status_ok false

# ── An app that never exits: nothing changes (short wait for the test) ──────
# (The helper waits 120 s; here a pid that stays alive is killed after the
# helper has been given 2 s, and the helper is expected to still be waiting.)
printf 'x' > "$T/apps/.finterm-update.AppImage"
sleep 30 &
STUCK=$!
sh "$HELPER" --pid "$STUCK" --kind appimage --staged "$T/apps/.finterm-update.AppImage" \
    --target "$T/apps/finterm.AppImage" --previous "$T/apps/.finterm-previous.AppImage" --status "$T/status.json" &
H=$!
sleep 2
check "while the app runs, the target is untouched" [ "$(cat "$T/apps/finterm.AppImage")" = newer ]
kill "$H" "$STUCK" 2>/dev/null
wait 2>/dev/null

echo "$FAILS failure(s)"
[ "$FAILS" -eq 0 ]
