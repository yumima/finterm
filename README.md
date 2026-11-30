# finterm

A financial terminal for markets, stocks and the economy, with quant experiments, strategy building and backtesting. Connects to local or external AI engines for chat, agents and MCP tools. Free to use, 100% local, no signup. Built on open data (Yahoo Finance, SEC EDGAR, FRED). Linux, Windows and macOS.

## Today's commits (2026-11-29)

Latest first.

- [`098a1e355`](https://github.com/yumima/finterm/commit/098a1e355) Review fixes: the Start-menu path only when known, a close wait by the clock, one --quit
- [`baeb0c3cb`](https://github.com/yumima/finterm/commit/baeb0c3cb) Windows installer: the Start-menu shortcut where Windows looks; uninstall removes what it says
- [`c39fc0e85`](https://github.com/yumima/finterm/commit/c39fc0e85) Windows uninstall: in the control script, which the maintenance tool loads — finterm closed, data asked
- [`01be01901`](https://github.com/yumima/finterm/commit/01be01901) Weekly brief progress: a step's state is never dropped on Windows; its test waits for what it checks
- [`03a853421`](https://github.com/yumima/finterm/commit/03a853421) Uninstall closes a running finterm again: no reserved word, a --quit that lands
- [`65c606311`](https://github.com/yumima/finterm/commit/65c606311) Windows CI: a copy that is not removed says why — what ran, what's left
- [`8a0fbe5fe`](https://github.com/yumima/finterm/commit/8a0fbe5fe) Windows CI: uninstall as Settings › Apps does, finterm open — all of it checked
- [`c1285a3c9`](https://github.com/yumima/finterm/commit/c1285a3c9) Review fixes: nothing reaches the chat panel once its host has destroyed it
- [`a5af07c3f`](https://github.com/yumima/finterm/commit/a5af07c3f) Crash on close: the AI chat's filter never reads its dying scroll area
- [`1469ca607`](https://github.com/yumima/finterm/commit/1469ca607) Review fixes: YouTube's embedded player kept, nothing pulled on top, one-line status
- [`0cfd63607`](https://github.com/yumima/finterm/commit/0cfd63607) Review fixes: hook paths byte-exact, README endings kept, nothing unchecked
- [`67b5ed2e5`](https://github.com/yumima/finterm/commit/67b5ed2e5) Windows N: video and sound without Media Foundation — Qt's FFmpeg plugin relinked
- [`091e0b3b3`](https://github.com/yumima/finterm/commit/091e0b3b3) Hooks on Windows: UTF-8 throughout — README never emptied, the guard runs
- [`8bdb8e6b3`](https://github.com/yumima/finterm/commit/8bdb8e6b3) Review fixes: --quit while starting, data kept safe, video test bounded
- [`2db528262`](https://github.com/yumima/finterm/commit/2db528262) Video self-test on the installed Windows app; the relay resolves relative names; uninstall quits finterm whole
- [`f6639d533`](https://github.com/yumima/finterm/commit/f6639d533) Windows uninstall: finterm closed first, so its folder goes in full
- [`3ae7822fa`](https://github.com/yumima/finterm/commit/3ae7822fa) XWayland scale: a factor from the checked Xft.dpi — follows monitor changes
- [`5df9a4690`](https://github.com/yumima/finterm/commit/5df9a4690) XWayland scale: the DPI Qt uses, from a checked Xft.dpi — never smaller
- [`1062f084a`](https://github.com/yumima/finterm/commit/1062f084a) XWayland scale: GNOME's text scaling out as a factor — nothing read from X
- [`87d8b2453`](https://github.com/yumima/finterm/commit/87d8b2453) XWayland scale: only monitor scales GNOME offers; the no-xrdb path only without xrdb
- [`affd8c4b8`](https://github.com/yumima/finterm/commit/affd8c4b8) XWayland scale review fixes: no xrdb, 133% monitors, the session as said
- [`df3828bd4`](https://github.com/yumima/finterm/commit/df3828bd4) Linux AppImage on GNOME Wayland: the scale from the DPI Qt reads
- [`66ceb07f9`](https://github.com/yumima/finterm/commit/66ceb07f9) Linux AppImage on GNOME Wayland: the size the desktop's other Qt apps have
- [`eb3fbbb07`](https://github.com/yumima/finterm/commit/eb3fbbb07) Revert "Linux AppImage: on Wayland, natively — fonts the size of the desktop's own apps"
- [`82008824f`](https://github.com/yumima/finterm/commit/82008824f) Linux AppImage: on Wayland, natively — fonts the size of the desktop's own apps
- [`899b6746a`](https://github.com/yumima/finterm/commit/899b6746a) finterm 4.2.5
- [`8e5f9d50a`](https://github.com/yumima/finterm/commit/8e5f9d50a) macOS uninstall: the Dock tile stays removed
- [`171175bed`](https://github.com/yumima/finterm/commit/171175bed) Review nits: the removal question by how much went; hidden venv-* folders
- [`89ccca4b3`](https://github.com/yumima/finterm/commit/89ccca4b3) Review fixes: one "@" is fine, the uninstall paths share one list, cmd /v:off
- [`a14ad849c`](https://github.com/yumima/finterm/commit/a14ad849c) Review fixes: an "@" path reaches cmd quoted; no path IFW can cut is used
- [`d75dfb6db`](https://github.com/yumima/finterm/commit/d75dfb6db) Review fixes: xgboost repairs itself; no junction or "@" path followed or cut
- [`f5fdb9d8a`](https://github.com/yumima/finterm/commit/f5fdb9d8a) Windows: the Apps-list lookup runs at last (IFW cut its @(...) out)
- [`22542b2b0`](https://github.com/yumima/finterm/commit/22542b2b0) Review fixes: a failed xgboost swap isn't marked ready; junctions; both path spellings
- [`653c2604e`](https://github.com/yumima/finterm/commit/653c2604e) Review fixes: xgboost swapped only after a good install; markers never through a link
- [`bcc1acab3`](https://github.com/yumima/finterm/commit/bcc1acab3) CI, Intel Mac: run the installed app on Cocoa, as a user's Mac does
- [`103f5e5f7`](https://github.com/yumima/finterm/commit/103f5e5f7) Whole-branch review fixes: no torch left broken, 10 GB said as asked, nothing half-removed
- [`58706887b`](https://github.com/yumima/finterm/commit/58706887b) Uninstall and OpenMP review fixes: the right venv's library, nothing half-removed
- [`62f29d454`](https://github.com/yumima/finterm/commit/62f29d454) Docs: every Mac, the short Windows wizard, Open Anyway first, fuse3, 8 GB, uninstall in the app
- [`e7be77930`](https://github.com/yumima/finterm/commit/e7be77930) Uninstall: in the app on Linux and macOS; the Python tools always go, the data when asked
- [`42a458212`](https://github.com/yumima/finterm/commit/42a458212) macOS: xgboost and lightgbm load without Homebrew; locks checked on Windows
- [`b38711d2c`](https://github.com/yumima/finterm/commit/b38711d2c) Linux/macOS install review fixes: the splash painted, the Trash after the hand-over
- [`0faa1e8a3`](https://github.com/yumima/finterm/commit/0faa1e8a3) Linux/macOS install: three buttons, "Starting finterm…", the download tidied, .AppImage
- [`99258fc2c`](https://github.com/yumima/finterm/commit/99258fc2c) SelfTest: loop by reference (-Werror=range-loop-construct on CI)
- [`ccaa2e25d`](https://github.com/yumima/finterm/commit/ccaa2e25d) Windows installer review fixes: IFW's checks kept, the licence everywhere
- [`12ba4cdcf`](https://github.com/yumima/finterm/commit/12ba4cdcf) Python setup: the measured size and time
- [`cc8a76ffe`](https://github.com/yumima/finterm/commit/cc8a76ffe) Windows installer: Welcome, Installing, Finished — and an update stays where it was
- [`a4812569a`](https://github.com/yumima/finterm/commit/a4812569a) Python setup review fixes: no stale "no Python", old CUDA removed, exact versions
- [`01e3f2cfa`](https://github.com/yumima/finterm/commit/01e3f2cfa) macOS CI: read a universal binary's dependencies right; the gate's own check
- [`69ca97990`](https://github.com/yumima/finterm/commit/69ca97990) Python setup: the packages each release was tested with, and less of them
- [`86ba3c5ba`](https://github.com/yumima/finterm/commit/86ba3c5ba) macOS: one universal app for every Mac (Apple Silicon and Intel)
- [`77b03ea8e`](https://github.com/yumima/finterm/commit/77b03ea8e) brief: 2026-W48

[See all commits →](https://github.com/yumima/finterm/commits/main)

## Install

<!-- DOWNLOAD-TABLE-START -->
| System | Download | First launch |
|---|---|---|
| **Linux** x86-64 | [AppImage (.run)](https://github.com/yumima/finterm/releases/download/v4.2.4/finterm-4.2.4-linux-x64-setup.run) | `chmod +x finterm-*.run && ./finterm-*.run`, then **Install** |
| **Windows** 10/11 x64 | [Installer (.exe)](https://github.com/yumima/finterm/releases/download/v4.2.4/finterm-4.2.4-windows-x64-setup.exe) | Run it. At SmartScreen: **More info → Run anyway** |
| **macOS** 13+ Apple Silicon | [Disk image (.dmg)](https://github.com/yumima/finterm/releases/download/v4.2.4/finterm-4.2.4-macos-arm64-setup.dmg) | Open it, **right-click finterm → Open → Open**, then **Install** |

Current release: [v4.2.4](https://github.com/yumima/finterm/releases/tag/v4.2.4) · [all releases](https://github.com/yumima/finterm/releases)
<!-- DOWNLOAD-TABLE-END -->

### What happens, step by step

The installers are free and not code-signed (signing is a paid service), so Windows and macOS ask once before the first start. They are built from this source by the public CI.

**Windows 10/11 (x64)**

1. Run the downloaded `.exe`. At "Windows protected your PC": **More info → Run anyway**.
2. **Next** installs finterm for your user in `%LOCALAPPDATA%\Programs\finterm` (no administrator rights), with Start Menu and Desktop shortcuts; **Finish** starts it.

Already have finterm? Run the new installer: it offers to **update** the installed one in its place, keeping your data (a copy in `C:\Program Files\finterm`, from before 4.1.0, moves to your own programs folder after Windows asks for permission). Unattended: `setup.exe install UpdateExisting=true --accept-licenses --default-answer --confirm-command`; for another folder add `TargetDir=<folder>`.

**macOS 13+ (Apple Silicon or Intel — one download for every Mac)**

1. Open the `.dmg` and start **finterm** from it. The first time, macOS stops it (it isn't notarized): click **Done**, then System Settings → Privacy & Security → **Open Anyway**. (On macOS 13–14, right-click finterm → **Open** → **Open** works too.)
2. It offers to **Install**: it copies itself to Applications (`~/Applications` if you can't write to the shared one), keeps it in the Dock, starts from there and ejects the disk image. Dragging it to Applications yourself works too.

A newer `.dmg` started the same way offers to **update** the installed finterm.

**Linux (x86-64)**

1. `chmod +x finterm-*.AppImage && ./finterm-*.AppImage` (named `-setup.run` up to 4.2.4).
2. It offers to **Install**: to `~/Applications/finterm.AppImage`, with a menu entry, a dock favourite on GNOME, and a `finterm` command — no root. The downloaded file then goes to the Trash. **Run Without Installing** runs it where it is.

A newer download started the same way offers to **update** the installed one. The AppImage mounts itself with FUSE (`fusermount3`, part of Ubuntu 22.04+, Debian 12 and Fedora); without it finterm still starts, unpacking itself each time, which is slower (Ubuntu: `sudo apt install fuse3`).

**Then, on every system**

1. **First start only: setup.** finterm downloads its own Python and libraries — about 8 GB of disk (10 GB free to start) and 10–20 minutes, with internet. It starts by itself and shows its progress. It uses nothing installed on the computer and changes nothing outside its own folder.
2. **Create a local account:** a username and a 4–6 digit PIN, which signs you in and unlocks the terminal. finterm then shows a **recovery key** once — keep it: it sets a new PIN if you forget yours. Both stay on your machine.
3. **The dashboard opens with live data.** finterm starts its own data process in the background and restarts it if it stops; there is nothing else to launch.

Later starts skip setup and go straight to the PIN.

| | Windows | macOS | Linux |
|---|---|---|---|
| Your data | `%LOCALAPPDATA%\finterm` | `~/Library/Application Support/finterm` | `~/.local/share/finterm` |
| Uninstall | Settings → Apps → **finterm** (installs before 4.2.2: `io.github.yumima.finterm`) | About → **Uninstall finterm…** | About → **Uninstall finterm…** |
| Move to another computer | Settings → Storage & Data → **Export…** there, **Import…** here (or tick *Start with my data* when installing) | same | same |

Uninstalling removes finterm, its launcher and the Python tools it downloaded, and asks whether to delete your data too — by default it stays. From a terminal: `finterm --uninstall` (Linux; macOS: `/Applications/finterm.app/Contents/MacOS/finterm --uninstall`), with `--remove-data` to delete the data as well. Dragging the macOS app to the Bin leaves its Python tools in the data folder. An export holds your accounts and everything in them, sign-in details included: keep it as private as the data folder. API keys and service passwords stay in the system keyring and are not part of it: enter them again on the new computer.

**Updating keeps your data and brings it up to date.** When a new version changes how data is stored, it first copies your databases to a private backup folder (`finterm-backups/pre-upgrade-…`, beside the data folder; the last three are kept), then upgrades and checks each one; one that fails is put back as it was. A version older than your data does not open it. If an update fails to start, finterm goes back to the previous version and puts the data back as that version left it.

**If no data appears,** run the built-in check. Close finterm first. It runs the same setup, starts the data process and fetches one quote, then writes what it found:

```
Windows   "%LOCALAPPDATA%\Programs\finterm\finterm.exe" --selftest "%TEMP%\finterm-selftest.json"
macOS     /Applications/finterm.app/Contents/MacOS/finterm --selftest /tmp/finterm-selftest.json
Linux     ~/Applications/finterm.AppImage --selftest /tmp/finterm-selftest.json
```

The report says `"ok": true`, or names the stage that failed (setup or data) and why. Every release is installed and put through this check on all three systems before it is published.

- **Updates** — off until you turn them on: finterm asks once, in the status bar, whether to check daily (later: About; or Help › Check for Updates, any time). A new version downloads in the background and installs when you restart or quit finterm, keeping your workspace and data; a version that fails to start is rolled back.

## What's inside

- **Markets** — one header row of pages, each a canvas of widgets with a chart that follows that page's clicks: your OVERVIEW screens (market conditions per asset class, volatility, the Treasury curve and 10Y–2Y, credit stress, fed funds / CPI / debt-to-GDP / CAPE, cross-asset correlation, sovereign spreads, SPDR sectors, Strategy's premium to its bitcoin), a FUTURES page per group (index, rates, energy, metals, grains, softs, livestock, FX, crypto — the forward curve of every listed month against a week and a month ago, calendar spreads and roll yield, CFTC positioning, contract terms, a paper ticket sized in dollars; [guide](docs/how-to/futures.md)), and WORLD.
- **Watchlist, Dashboard** — live global quotes, charts, sector heatmap, extended-hours moves; every Markets widget can sit on the dashboard too.
- **News** — a deduplicated feed with region and portfolio filters, reader-mode articles, an AI TL;DR, read-aloud, and the **weekly brief**: the week just ended and the one ahead, reviewed and published to the site, posted to X, Bluesky and Mastodon.
- **Equity Research** — financials, earnings (each print's release and call, playable in the app), analyst targets, technicals, peers, ownership and sentiment per ticker, and a **Report** tab that assembles them into a quarterly investor report (charts, segment and geography revenue and the company's own words from its SEC filings, an AI-written summary) exportable as PDF or HTML ([guide](docs/how-to/company-report.md)).
- **Portfolio** — multi-account holdings, performance, heatmap, blotter, CSV/JSON import and export.
- **Screener, Ownership** — screens, and insider (Form 4), institutional (13F) and 5% (13D/13G) views built on public SEC EDGAR filings.
- **Private Market** — private-company marketplace prices, funding rounds and the C50 index on a dashboard of movable widgets, plus the IPO calendar from filing to pricing with the SEC stage each projected date rests on.
- **Quant Lab, strategy building** — experiments with factors, machine-learning models, forecasting and portfolio optimization; strategies built from entry and exit conditions with stops and targets, then backtested, optimized and walk-forward tested ([guide](docs/how-to/quant-features.md)).
- **AI chat** — text or live voice conversation with the provider you choose, cloud or local.
- **Knowledge** — a markets and quant curriculum with calculators and a 47-strategy catalogue.
- **Workspaces** — multi-window docking with saved layouts, and local multi-user profiles behind a PIN.

## AI

Agents, skills and MCP tools work on the same watchlist, portfolio and paper-trade book you do, on Anthropic or on a local OpenAI-compatible server (Ollama, vLLM, llama.cpp, LM Studio). Every run is traced with its prompts, tool calls and cost; per-tool kill-switches and per-agent daily spend caps apply before tokens are spent. No provider is configured by default.

- [AI features](docs/how-to/ai-features.md) — set up a runtime, slash commands, scheduled agents, spend limits
- [Quant features](docs/how-to/quant-features.md) — AI Quant Lab, backtests, paper trading
- [Capability matrix](docs/how-to/capabilities.md) — what works on which runtime

## Privacy

- **Goes out** — only requests to the public data sources you use (Yahoo Finance, SEC EDGAR and the like) and to an LLM provider, if you configure one.
- **Never goes out** — analytics, crash reports, account data. There is no finterm server.
- **Stays local** — accounts, portfolios, keys and settings, under `~/.local/share/finterm/` and `~/.config/finterm/`.

## Build from source

Needs Qt 6.8+, CMake 3.27+, Python 3.11+ and GCC 12 / Clang 15 / MSVC 2022. `setup` installs what is missing, then configures and builds.

```bash
git clone https://github.com/yumima/finterm.git && cd finterm
./finterm.sh setup      # Windows: .\finterm.ps1 setup
./finterm.sh            # launch
```

| Command | What it does |
|---|---|
| `finterm` / `finterm start` | Launch the app |
| `finterm build` | Incremental build (`--clean` rebuilds, `--tests` adds the tests) |
| `finterm repair` | Fix a misbehaving app and keep your data: clears caches and window layout, rebuilds a broken Python environment |
| `finterm reset` | Wipe to a clean install, after a confirmation and a backup |
| `finterm install` / `uninstall` | Add or remove the desktop launcher |
| `finterm status` / `stop` | Show or stop the running app |

`finterm` here is `./finterm.sh` (symlink it onto your `PATH`) or `.\finterm.ps1` on Windows. `repair` and `reset` both snapshot your data to `~/.local/share/finterm-backups/` first. Linux is the regularly tested platform; macOS and Windows build in CI and are less exercised.

Contributing? `git config core.hooksPath .githooks` turns on the commit hooks (changelog above, personal-data guard).

More: [development guide](docs/DEVELOPMENT.md) · [architecture](docs/ARCHITECTURE.md) · [AI stack](plans/ai-stack.md)

## Troubleshooting

| Symptom | Fix |
|---|---|
| Odd windows, stale layout, general flakiness | `finterm repair` |
| Data scripts or Python environment broken | `finterm repair` |
| Quotes stuck or timing out | `pkill -f "yfinance_data.py --daemon"` — the app restarts it |
| Forgot your PIN | **Forgot PIN?** on the lock or sign-in screen: your recovery key sets a new PIN (keeps everything); or sign in as / create another user; or reset that user (their data goes to `finterm-backups/`); or **Start fresh** — finterm sets itself up again, moves your old data to `finterm-backups/` and keeps your saved keys under a backup name in the system keyring |

## License

Free and open source under [AGPL-3.0](LICENSE). A community project, not a company product.
