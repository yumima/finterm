#!/usr/bin/env bash
# Install (or update) the one systemd user timer the weekly brief uses: a
# 10-minute tick (brief_drafts.py tick) that
#   - starts the weekly run (tools/weekly_publish.sh) when its time has come —
#     ONLY when the owner turned it on, at the day and time set in finterm ›
#     NEWS › What's On › WEEKLY BRIEF (off by default: then the tick never
#     builds, publishes or posts a brief on its own);
#   - publishes the drafts the owner scheduled, and posts the published ones
#     that asked for it once their page is live.
# A run missed while the computer was off is caught up for three days
# (ISSUE_LAG_DAYS in app/scripts/weekly_brief_core.py), so it stays in the
# week just ended. Sunday is the day that works best: the week-ahead macro
# list comes from the calendar feed's Sunday–Saturday file, and its "next
# week" file is a 404 on Saturdays.
# Remove with:
#   systemctl --user disable --now finterm-briefs-tick.timer
set -euo pipefail
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
UNIT="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"
mkdir -p "$UNIT"
# The fixed Sunday timer of earlier installs: gone (the tick starts the run).
systemctl --user disable --now finterm-weekly.timer >/dev/null 2>&1 || true
rm -f "$UNIT/finterm-weekly.service" "$UNIT/finterm-weekly.timer"
# Every 10 minutes (brief_drafts.py tick — a no-op when nothing is due).
cat > "$UNIT/finterm-briefs-tick.service" <<UNIT
[Unit]
Description=finterm briefs: publish what is scheduled, post what is live
Wants=network-online.target
After=network-online.target

[Service]
Type=oneshot
ExecStart=/usr/bin/python3 $REPO/app/scripts/brief_drafts.py tick
TimeoutStartSec=30min
UNIT
cat > "$UNIT/finterm-briefs-tick.timer" <<UNIT
[Unit]
Description=finterm briefs: scheduled publishing

[Timer]
OnCalendar=*:0/10
Persistent=true

[Install]
WantedBy=timers.target
UNIT
systemctl --user daemon-reload
systemctl --user enable --now finterm-briefs-tick.timer
systemctl --user list-timers finterm-briefs-tick.timer --no-pager
