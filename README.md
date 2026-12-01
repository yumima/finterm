# finterm

Desktop financial terminal for markets, stocks and the economy: quant research, strategy building, backtesting, and AI agents with MCP tools. Built on open data (Yahoo Finance, SEC EDGAR, FRED). Linux, Windows and macOS.

- **Runs on your machine.** A native app, not a web service. There is no finterm server and no account to sign up for.
- **Your data stays local.** Accounts, watchlists, portfolios and cached data live in local SQLite files; API keys sit in the OS keyring. No analytics or crash reports leave the machine.
- **Network only for what you use.** Requests go to the data sources you open and the services you connect (an LLM provider, a broker). AI can run fully local on hearth, Ollama or any OpenAI-compatible server. See [Privacy](#privacy).
- **Free and open source** (AGPL).

```mermaid
flowchart LR
  shot@{ img: "https://raw.githubusercontent.com/yumima/finterm/main/docs/images/portfolio.png", label: " ", pos: "b", w: 864, h: 486, constraint: "on" }
```

## Architecture

```mermaid
%%{init: {"theme": "base", "themeVariables": {"background": "#080808", "primaryColor": "#111111", "primaryTextColor": "#e5e5e5", "primaryBorderColor": "#d97706", "lineColor": "#d97706", "secondaryColor": "#111111", "tertiaryColor": "#0a0a0a", "clusterBkg": "#0a0a0a", "clusterBorder": "#333333", "titleColor": "#d97706", "edgeLabelBackground": "#080808", "fontFamily": "ui-monospace, SFMono-Regular, Menlo, Consolas, monospace", "fontSize": "14px"}}}%%
flowchart LR
  subgraph frame[" "]
    direction LR
    subgraph app["FINTERM"]
      direction LR
      ui["Screens · widgets"]
      ai["AI · LLM client<br/>chat · agents · summaries"]
      hub["DataHub<br/>topic cache · TTL"]
      svc["Services<br/>markets · research · news<br/>economics · ownership<br/>portfolio · trading"]
      py["Python runtime<br/>market-data daemon<br/>data · analytics · agent scripts"]
      store[("SQLite<br/>accounts · data")]
      keys[("Key store<br/>OS credentials")]
      ui -- subscribe --> hub -- refresh --> svc
      ai <-- "tools · LLM calls" --> svc
      svc --> py
      svc --> store
      svc --> keys
    end

    data[("Public data<br/>Yahoo · SEC EDGAR · FRED<br/>Nasdaq · RSS")]
    brokers["Brokers · exchanges"]
    llm["LLM<br/>hearth (local) · cloud API"]
    gh["GitHub<br/>update manifest · installers"]

    ai --> llm
    svc -- HTTPS --> data
    py --> data
    svc --> brokers
    app -. updates .-> gh
  end

  classDef opt stroke-dasharray: 4 3,stroke:#78350f,color:#808080
  class llm,brokers opt
  style frame fill:#080808,stroke:#080808
  style app fill:#0a0a0a,stroke:#333333,color:#d97706
```

Dashed: optional. Accounts, data, settings and keys stay on your machine.

## Install

<!-- DOWNLOAD-TABLE-START -->
| System | Download | First launch |
|---|---|---|
| **Linux** x86-64 | [AppImage](https://github.com/yumima/finterm/releases/download/v4.2.5/finterm-4.2.5-linux-x64.AppImage) | `chmod +x finterm-*.AppImage && ./finterm-*.AppImage`, then **Install** |
| **Windows** 10/11 x64 | [Installer (.exe)](https://github.com/yumima/finterm/releases/download/v4.2.5/finterm-4.2.5-windows-x64-setup.exe) | Run it (at SmartScreen: **More info → Run anyway**): **Next**, **Finish** |
| **macOS** 13+ Apple Silicon or Intel | [Disk image (.dmg)](https://github.com/yumima/finterm/releases/download/v4.2.5/finterm-4.2.5-macos-universal-setup.dmg) | Open it and start finterm (the first time: **Open Anyway** in Privacy & Security), then **Install** |

Current release: [v4.2.5](https://github.com/yumima/finterm/releases/tag/v4.2.5) · [all releases](https://github.com/yumima/finterm/releases)
<!-- DOWNLOAD-TABLE-END -->

Linux, from a terminal (installs to `~/Applications`, adds a menu entry and a `finterm` command, no root):

```sh
curl -fsSL https://yumima.github.io/finterm/install.sh | sh
```

First start:

- The installers are unsigned: Windows and macOS warn once.
- Setup downloads finterm's own Python and libraries: about 8 GB (10 GB free), 10–20 minutes.
- Create a local account: a username and a 4–6 digit PIN. Keep the recovery key it shows.
- Linux, slow start: install FUSE (`fuse3`); without it the AppImage unpacks itself at every start.

| | Windows | macOS | Linux |
|---|---|---|---|
| Data | `%LOCALAPPDATA%\finterm` | `~/Library/Application Support/finterm` | `~/.local/share/finterm` |
| Uninstall | Settings → Apps → **finterm** (installed before 4.2.2: `io.github.yumima.finterm`) | About → **Uninstall finterm…** | About → **Uninstall finterm…** |
| Settings | registry, `HKCU\Software\finterm\finterm` | `~/Library/Preferences` | `~/.config/finterm` |
| Move to another computer | Settings → Storage & Data → **Export…** / **Import…** | same | same |

Uninstalling asks before deleting your data. An export holds your accounts and sign-in details: keep it private. API keys are not exported: enter them again on the new computer.

Updates are checked daily from GitHub when enabled (at setup; older installs are asked once in the status bar; change in About). They install on restart or quit (or the downloaded installer opens), keep your data, and roll back if the new version fails to start. An older version does not open newer data.

Command line:

- Uninstall: `finterm --uninstall`; add `--remove-data` to delete the data too. On macOS, dragging the app to the Bin leaves its Python tools in the data folder.
- Windows unattended update:

  ```bat
  setup.exe install UpdateExisting=true --accept-licenses --default-answer --confirm-command
  ```

### No data?

Close finterm and run the self-test. The report says `"ok": true` or names the failed stage.

Windows (PowerShell):

```powershell
Start-Process -Wait "$env:LOCALAPPDATA\Programs\finterm\finterm.exe" -ArgumentList '--selftest', "$env:TEMP\finterm-selftest.json"
```

macOS (or `~/Applications/finterm.app` if installed there):

```sh
/Applications/finterm.app/Contents/MacOS/finterm --selftest /tmp/finterm-selftest.json
```

Linux:

```sh
~/Applications/finterm.AppImage --selftest /tmp/finterm-selftest.json
```

## Features

- **Markets** — market conditions, rates, credit, volatility, sectors, and futures curves per group ([guide](docs/how-to/futures.md)).
- **Dashboard, Watchlist** — live quotes, charts, sector heatmap, extended-hours moves.
- **News** — deduplicated feed, region and portfolio filters, AI summary, read-aloud, weekly brief.
- **Equity Research** — financials, earnings and calls, targets, technicals, peers, ownership; PDF/HTML report ([guide](docs/how-to/company-report.md)).
- **Portfolio** — multi-account holdings, performance, CSV/JSON import and export.
- **Screener, Ownership** — screens; insider (Form 4), institutional (13F) and 5% (13D/G) holders from SEC EDGAR.
- **Private Market** — private-company prices, funding rounds, IPO calendar with SEC filing stage.
- **Quant Lab** — factors, ML models, forecasting, optimization; strategies backtested and walk-forward tested ([guide](docs/how-to/quant-features.md)).
- **AI chat** — text or voice, local or cloud model.
- **Knowledge** — markets and quant curriculum, calculators, strategy catalogue.
- **Workspaces** — docking windows, saved layouts, local users behind a PIN.

## AI

- Chat: OpenAI, Anthropic, Gemini, Groq, DeepSeek, OpenRouter, xAI, MiniMax, Kimi, or a local OpenAI-compatible server (hearth, Ollama, vLLM, llama.cpp, LM Studio). None is configured by default.
- Agents run on Anthropic or a local server, and use your watchlist, portfolio and paper-trade book through MCP tools.
- Every run is traced (prompts, tool calls, cost); per-tool kill switches; per-agent daily spend caps (partial on local servers).
- Guides: [AI features](docs/how-to/ai-features.md) · [capability matrix](docs/how-to/capabilities.md)

## Privacy

- **Goes out:** requests to the data sources you use, and to services you connect: an LLM provider, brokers, MCP servers, posts you publish. Your contact e-mail, if set, goes to SEC, FINRA and OpenStreetMap only. The daily update check (if enabled) and the one-time Python setup download go to GitHub and PyPI.
- **Never goes out:** analytics, crash reports, account data. There is no finterm server.

## Build from source

Requires Qt 6.8+, CMake 3.27+, Python 3.11+, and GCC 12.3, Clang 15 or MSVC 2022 17.8. `setup` installs what is missing (on Linux, libsecret too, so keys go to the OS keyring), then builds.

```sh
git clone https://github.com/yumima/finterm.git && cd finterm
./finterm.sh setup
./finterm.sh
```

On Windows, use `.\finterm.ps1` in place of `./finterm.sh`.

Run as `./finterm.sh <command>` (Windows: `.\finterm.ps1 <command>`):

| Command | Does |
|---|---|
| `start` | Launch (the default) |
| `build` | Incremental build; `--clean` rebuilds, `--tests` adds tests (Linux, macOS) |
| `repair` | Clear caches and layout, rebuild a broken Python environment; keeps data |
| `reset` | Wipe to a clean install, after confirming and a backup |
| `install` / `uninstall` | Add or remove the desktop launcher |
| `status` / `stop` | Show or stop the running app |

Contributing: turn on the commit hooks, which refuse personal data and secrets.

```sh
git config core.hooksPath .githooks
```

More: [development guide](docs/DEVELOPMENT.md) · [architecture](docs/ARCHITECTURE.md)

## Troubleshooting

- **No data:** run the self-test (above).
- **Quotes stuck:** restart finterm; it restarts its data process. On Linux or macOS, without restarting:

  ```sh
  pkill -f "yfinance_data.py --daemon"
  ```

- **Odd layout or broken Python (source checkout):** `./finterm.sh repair` keeps your data.
- **Forgot PIN:** **Forgot PIN?** on the lock or sign-in screen: the recovery key sets a new PIN. Without one: reset that user, or **Start fresh**; the old data moves to `finterm-backups/`.

## License

[AGPL-3.0](LICENSE). A community project, not a company product.
