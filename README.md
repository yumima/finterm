# finterm

A financial terminal for markets, stocks and the economy, with quant experiments, strategy building and backtesting. Connects to local or external AI engines for chat, agents and MCP tools. Free to use, 100% local, no signup. Built on open data (Yahoo Finance, SEC EDGAR, FRED). Linux, Windows and macOS.

## Today's commits (2026-11-30)

Latest first.

- [`3e7f2465f`](https://github.com/yumima/finterm/commit/3e7f2465f) The update box: an answer only when it could be read; tests never open on the desktop
- [`7e74f2cd4`](https://github.com/yumima/finterm/commit/7e74f2cd4) Updates: one ticked box on the first-time setup screen — automatic checks unless unticked
- [`550492a5b`](https://github.com/yumima/finterm/commit/550492a5b) The install and uninstall windows in finterm's own look: black and amber, a ticked box green
- [`480fd7d0f`](https://github.com/yumima/finterm/commit/480fd7d0f) Linux install: the download goes to the Trash by a tick box, and the terminal says what was done
- [`13e0dbee9`](https://github.com/yumima/finterm/commit/13e0dbee9) CI: the in-place check closes what the published installer left running before its helper is run
- [`9549106cc`](https://github.com/yumima/finterm/commit/9549106cc) Weekly brief: the weekly run is opt-in (off by default) and at a day and time the owner sets
- [`09e8ee326`](https://github.com/yumima/finterm/commit/09e8ee326) Revert "Weekly brief: nothing runs by itself": it removed more than was asked
- [`8e7da6315`](https://github.com/yumima/finterm/commit/8e7da6315) Weekly brief: nothing runs by itself — built, published and posted when asked; auto-post is an opt-in box
- [`7fbb53572`](https://github.com/yumima/finterm/commit/7fbb53572) Windows: the uninstall is finterm's own, so an update brings its uninstaller with it
- [`5fbdac06f`](https://github.com/yumima/finterm/commit/5fbdac06f) Windows pictures: the update over an installed copy and the uninstaller's window, after the first install
- [`802f09e1e`](https://github.com/yumima/finterm/commit/802f09e1e) Pictures of the Windows installer, started as a user starts it (written; first tried by the next run)
- [`d086d4b01`](https://github.com/yumima/finterm/commit/d086d4b01) Pictures of the install screens, taken from the real program by each run (Linux)
- [`ff5cda6d5`](https://github.com/yumima/finterm/commit/ff5cda6d5) A check for the rule that puts the previous version back when an update cannot start
- [`bf02d1f52`](https://github.com/yumima/finterm/commit/bf02d1f52) A check for the first-run setup when things go wrong, run by CI and by hand
- [`603ab7048`](https://github.com/yumima/finterm/commit/603ab7048) First-run setup: the bars show what is true, and "taking longer than expected" comes after the time the screen states
- [`846a48fcd`](https://github.com/yumima/finterm/commit/846a48fcd) First-run setup: a few packages that will not install no longer bring the whole setup screen back at every start
- [`ea3b427df`](https://github.com/yumima/finterm/commit/ea3b427df) Setup screen: its texts are no longer cut off
- [`c9b9cbed2`](https://github.com/yumima/finterm/commit/c9b9cbed2) First-run setup: when the packages cannot be installed, setup has failed — it no longer says "done" and opens finterm empty
- [`5967976e8`](https://github.com/yumima/finterm/commit/5967976e8) First-run setup: "ALREADY COMPLETE" was a dead end — it opens finterm now
- [`f5a994485`](https://github.com/yumima/finterm/commit/f5a994485) CI runs only when asked for: by hand, or by a release tag — never by a push
- [`4a0fb56dd`](https://github.com/yumima/finterm/commit/4a0fb56dd) Linux: the AppImage carries the offscreen display plugin, and its checks run it as a user has it
- [`35d24a79b`](https://github.com/yumima/finterm/commit/35d24a79b) The install journey: what a user goes through today, what proves each step, and the decisions to take
- [`5df1db091`](https://github.com/yumima/finterm/commit/5df1db091) One finterm per profile, whatever folder it was started from
- [`0c92ade83`](https://github.com/yumima/finterm/commit/0c92ade83) Release: a pre-release tag no longer empties the update manifest and deletes the stable release
- [`777980837`](https://github.com/yumima/finterm/commit/777980837) One finterm per profile, whatever name it was started under: an AppImage's finterm could not be found by its own helpers
- [`189d6d2b4`](https://github.com/yumima/finterm/commit/189d6d2b4) Installer plan: reviewed for 4C — promises and their checks, open questions, done-when per step, the person's checklist
- [`415357858`](https://github.com/yumima/finterm/commit/415357858) Uninstall says what its --quit came back with; Linux and macOS installers upload when packaged
- [`984860b37`](https://github.com/yumima/finterm/commit/984860b37) Installer and release: a design assessment, and one results command for a CI run
- [`32b695d75`](https://github.com/yumima/finterm/commit/32b695d75) CI (Linux): the open finterm shares everyone's TMPDIR — with its own, --quit could not reach it
- [`4fe7493de`](https://github.com/yumima/finterm/commit/4fe7493de) Release: after publishing, every other finished run goes with what it stored — one release's run is kept
- [`11a37f05e`](https://github.com/yumima/finterm/commit/11a37f05e) CI (Linux): the uninstall-with-finterm-open check prints the uninstall's report before it fails
- [`0414f0198`](https://github.com/yumima/finterm/commit/0414f0198) CI (Linux): the open finterm is found by what it is, not by a name the image may not start it under
- [`cd6c48e7a`](https://github.com/yumima/finterm/commit/cd6c48e7a) Handoff: the wizard's flicker explained, and what is still to check by hand on Windows
- [`6fee699bb`](https://github.com/yumima/finterm/commit/6fee699bb) Installer plans: as built after the 2026-11-30 review (wizard from the Installing page, uninstall closes finterm and deletes data only on Yes)
- [`639692461`](https://github.com/yumima/finterm/commit/639692461) Release workflow: a script typo fails in a minute, a newer push replaces the run, a late failure keeps its installer
- [`baf5fd141`](https://github.com/yumima/finterm/commit/baf5fd141) Windows installer: the wizard is on screen from the start, says what it does, and uninstall is finterm's own work
- [`c932be1f8`](https://github.com/yumima/finterm/commit/c932be1f8) Install, update, uninstall (Linux, macOS): uninstall closes every finterm and sweeps what was left; the macOS update can't nest or leave a partial app
- [`e34a396eb`](https://github.com/yumima/finterm/commit/e34a396eb) News: the TL;DR is made on request, not by opening the screen
- [`1ec122557`](https://github.com/yumima/finterm/commit/1ec122557) Quit during Python setup: finterm exits (the setup stops) instead of staying open, windowless, until the installs end
- [`11087eaf4`](https://github.com/yumima/finterm/commit/11087eaf4) Handoff from the Windows session: what changed, what is open
- [`24438f492`](https://github.com/yumima/finterm/commit/24438f492) Uninstall: --quit to every profile's finterm (needed, not yet enough)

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
