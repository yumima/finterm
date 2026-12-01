# finterm

A financial terminal for markets, stocks and the economy, with quant experiments, strategy building and backtesting. Connects to local or external AI engines for chat, agents and MCP tools. Free to use, 100% local, no signup. Built on open data (Yahoo Finance, SEC EDGAR, FRED). Linux, Windows and macOS.

## Today's commits (2026-12-01)

Latest first.

- [`f9d447aec`](https://github.com/yumima/finterm/commit/f9d447aec) Site moves to its own private repository (yumima/site)
- [`e10a548d1`](https://github.com/yumima/finterm/commit/e10a548d1) Site: no finterm box under the weekly brief's issues
- [`81ce089d7`](https://github.com/yumima/finterm/commit/81ce089d7) Site: Windows steps without the administrator-rights note
- [`03475ecff`](https://github.com/yumima/finterm/commit/03475ecff) Site: download page as steps — import a portfolio (steps and a field table), self-test commands in bars, shorter update notes
- [`503f83625`](https://github.com/yumima/finterm/commit/503f83625) Site: a sample portfolio file to import replaces the first-start notes
- [`2d7d84a90`](https://github.com/yumima/finterm/commit/2d7d84a90) Site: download page trimmed further (build and time of day, the dashboard step, update internals)
- [`69349b635`](https://github.com/yumima/finterm/commit/69349b635) Site: the download page without what a user does not act on
- [`29a55c3dd`](https://github.com/yumima/finterm/commit/29a55c3dd) Site: an Update and uninstall section closes the download page
- [`955ee3b0a`](https://github.com/yumima/finterm/commit/955ee3b0a) Site: the download page without its signing-and-updates section
- [`7e4d54023`](https://github.com/yumima/finterm/commit/7e4d54023) Site: updates are on by default; first start in plain steps
- [`17da9c5b8`](https://github.com/yumima/finterm/commit/17da9c5b8) Site: the updates note as a terse list; the automatic check is the setup screen's choice, not off by default
- [`b89210183`](https://github.com/yumima/finterm/commit/b89210183) Docs: the signing note says what the user sees, not why
- [`9301be02c`](https://github.com/yumima/finterm/commit/9301be02c) Site: the command bar as wide as hearth's (688px)
- [`1280afd30`](https://github.com/yumima/finterm/commit/1280afd30) Site: the home page without its weekly-brief section; the version line's bars are text, not a table
- [`b30eec788`](https://github.com/yumima/finterm/commit/b30eec788) Site: no page links to itself; the download page's version line reads release notes | install guide | all releases
- [`2758988d6`](https://github.com/yumima/finterm/commit/2758988d6) Site: no finterm box under the home page, the brief index and the download page; install guide linked from the version line
- [`d9c321365`](https://github.com/yumima/finterm/commit/d9c321365) Site: drop the checksum note from the Linux install line
- [`90eca5a3f`](https://github.com/yumima/finterm/commit/90eca5a3f) Site: shorter install notes on the download page
- [`8e952fab4`](https://github.com/yumima/finterm/commit/8e952fab4) Site: Linux install as Option 1 (script) and Option 2 (AppImage); instructions as terse technical lists
- [`8670f7b13`](https://github.com/yumima/finterm/commit/8670f7b13) Site: the command bar's frame is plainly visible, and a new deploy's stylesheet is always fetched
- [`b51a57c5b`](https://github.com/yumima/finterm/commit/b51a57c5b) Site: the Linux install command in a bar with a copy button; install steps cut to actions
- [`50e65ae48`](https://github.com/yumima/finterm/commit/50e65ae48) Linux: a one-line install from a terminal (site/install.sh)
- [`e392ad53c`](https://github.com/yumima/finterm/commit/e392ad53c) Release: the Linux download link is the AppImage, not its .zsync file
- [`f7510913d`](https://github.com/yumima/finterm/commit/f7510913d) **chore(release):** download counts of the releases before v4.2.5
- [`847960b05`](https://github.com/yumima/finterm/commit/847960b05) **chore(release):** update README download links and updates.json for v4.2.5
- [`45de239f6`](https://github.com/yumima/finterm/commit/45de239f6) Release: the checked-build lookup ignores what is not built (README.md, plans/, site/)
- [`d6824941b`](https://github.com/yumima/finterm/commit/d6824941b) Release: a tag publishes the installers of the run that checked that source — no second build

[See all commits →](https://github.com/yumima/finterm/commits/main)

## Install

<!-- DOWNLOAD-TABLE-START -->
| System | Download | First launch |
|---|---|---|
| **Linux** x86-64 | [AppImage](https://github.com/yumima/finterm/releases/download/v4.2.5/finterm-4.2.5-linux-x64.AppImage) | `chmod +x finterm-*.AppImage && ./finterm-*.AppImage`, then **Install** |
| **Windows** 10/11 x64 | [Installer (.exe)](https://github.com/yumima/finterm/releases/download/v4.2.5/finterm-4.2.5-windows-x64-setup.exe) | Run it (at SmartScreen: **More info → Run anyway**): **Next**, **Finish** |
| **macOS** 13+ Apple Silicon or Intel | [Disk image (.dmg)](https://github.com/yumima/finterm/releases/download/v4.2.5/finterm-4.2.5-macos-universal-setup.dmg) | Open it and start finterm (the first time: **Open Anyway** in Privacy & Security), then **Install** |

Current release: [v4.2.5](https://github.com/yumima/finterm/releases/tag/v4.2.5) · [all releases](https://github.com/yumima/finterm/releases)
<!-- DOWNLOAD-TABLE-END -->

### What happens, step by step

The installers are not code-signed: Windows and macOS warn once, at the first start. They are built from this source by the public CI.

**Windows 10/11 (x64)**

1. Run the downloaded `.exe`. At "Windows protected your PC": **More info → Run anyway**.
2. **Next** installs finterm for your user in `%LOCALAPPDATA%\Programs\finterm` (no administrator rights), with Start Menu and Desktop shortcuts; **Finish** starts it.

Already have finterm? Run the new installer: it offers to **update** the installed one in its place, keeping your data (a copy in `C:\Program Files\finterm`, from before 4.1.0, moves to your own programs folder after Windows asks for permission). Unattended: `setup.exe install UpdateExisting=true --accept-licenses --default-answer --confirm-command`; for another folder add `TargetDir=<folder>`.

**macOS 13+ (Apple Silicon or Intel — one download for every Mac)**

1. Open the `.dmg` and start **finterm** from it. The first time, macOS stops it (it isn't notarized): click **Done**, then System Settings → Privacy & Security → **Open Anyway**. (On macOS 13–14, right-click finterm → **Open** → **Open** works too.)
2. It offers to **Install**: it copies itself to Applications (`~/Applications` if you can't write to the shared one), keeps it in the Dock, starts from there and ejects the disk image. Dragging it to Applications yourself works too.

A newer `.dmg` started the same way offers to **update** the installed finterm.

**Linux (x86-64)**

From a terminal, in one step:

```sh
curl -fsSL https://yumima.github.io/finterm/install.sh | sh
```

It downloads the current AppImage, checks it against the release's SHA-256 and installs it: to `~/Applications/finterm.AppImage`, with a menu entry, a dock favourite on GNOME, and a `finterm` command — no root (and not with `sudo`). Run again, it updates the installed one.

Or from the downloaded file:

1. `chmod +x finterm-*.AppImage && ./finterm-*.AppImage` (named `-setup.run` up to 4.2.4).
2. It offers to **Install**, to the same places. The downloaded file then goes to the Trash. **Run Without Installing** runs it where it is.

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

- **Updates** — on a new install the first-time setup screen has a ticked box, "Check for updates automatically (once a day)": leave it ticked and finterm checks GitHub daily; untick it and finterm contacts nobody for updates. An install that was set up before 4.2.5 is asked once, in the status bar. Either way it can be changed in About, and Help › Check for Updates checks at any time. A new version downloads in the background and installs when you restart or quit finterm, keeping your workspace and data; a version that fails to start is rolled back.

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
