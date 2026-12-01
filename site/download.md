---
title: Download
description: finterm installers for Linux (x86-64), Windows 10/11 (x64) and macOS 13+ (Apple Silicon or Intel).
permalink: /download/
---
{% assign r = site.data.release %}
{% if r %}
<div class="tiles">
  <div><a class="button" href="{{ r.linux }}">Linux · AppImage</a><span class="tile-count" id="count-linux"></span></div>
  <div><a class="button" href="{{ r.windows }}">Windows · installer</a><span class="tile-count" id="count-windows"></span></div>
  <div><a class="button" href="{{ r.macos }}">macOS · disk image</a><span class="tile-count" id="count-macos"></span></div>
</div>

{% include counter.html short=true %}

Version {{ r.version }}{% if r.released %} · released <time datetime="{{ r.released }}">{{ r.released | date: "%-d %B %Y" }}</time>{% endif %} · [release notes]({{ r.page }}) \| [install guide]({{ site.install_url }}) \| [all releases]({{ site.repo_url }}/releases)
{% else %}
<p><a class="button" href="{{ site.repo_url }}/releases/latest">Get the latest release</a></p>
{% endif %}

## Install

### Linux (x86-64)

<p class="opt"><b>Option 1</b> Install script</p>

{% capture one_line %}curl -fsSL {{ site.url }}{{ site.baseurl }}/install.sh | sh{% endcapture %}
{% include cmd.html cmd=one_line %}

- Installs to `~/Applications`. No `sudo`.
- Re-run to update.

<p class="opt"><b>Option 2</b> AppImage from the <b>Linux</b> button above</p>

{% include cmd.html cmd="chmod +x finterm-*.AppImage && ./finterm-*.AppImage" %}

- Then click **Install**.

### Windows 10/11 (x64)

1. Run `finterm-{{ r.version | default: "<version>" }}-windows-x64-setup.exe`.
2. SmartScreen: **More info → Run anyway**.
3. **Next**, then **Finish**.

- No administrator rights needed.

### macOS 13+ (Apple Silicon or Intel)

1. Open the `.dmg`; start **finterm** from it.
2. First start is blocked: **Done**, then System Settings → Privacy & Security → **Open Anyway**.
3. Click **Install**.

## Import a portfolio

1. Download <a href="{{ '/assets/sample-portfolio.json' | relative_url }}" download>sample-portfolio.json</a>.
2. Replace its transactions with your own.
3. In finterm: **Portfolio** › **IMPORT**, then choose the file.

| Field | Value |
|---|---|
| `date` | `YYYY-MM-DD` |
| `symbol` | Ticker, e.g. `AAPL` |
| `type` | `BUY`, `SELL`, `DIVIDEND` or `SPLIT` |
| `quantity` | Shares. For `SPLIT`: new shares per old share. |
| `price` | Price per share. For `DIVIDEND`: cash per share. |

## Troubleshooting

No data? Close finterm and run the self-test. It writes `"ok": true`, or the step that failed, to the file named in the command.

**Linux**

{% include cmd.html cmd="~/Applications/finterm.AppImage --selftest /tmp/finterm-selftest.json" %}

**Windows**

{% capture win_test %}"%LOCALAPPDATA%\Programs\finterm\finterm.exe" --selftest "%TEMP%\finterm-selftest.json"{% endcapture %}
{% include cmd.html cmd=win_test prompt="&gt;" %}

**macOS**

{% include cmd.html cmd="/Applications/finterm.app/Contents/MacOS/finterm --selftest /tmp/finterm-selftest.json" %}

## Update and uninstall

- **Update** — automatic. Turn it off in About. Check now: Help › **Check for Updates**.
- **Uninstall** — Windows: Settings › Apps. macOS, Linux: About › **Uninstall finterm…**
- **Move to another computer** — Settings › Storage & Data › **Export…**, then **Import…** on the other computer.

<script src="{{ '/assets/copy.js' | relative_url }}?v={{ site.time | date: '%s' }}" defer></script>
