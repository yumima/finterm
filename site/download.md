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

## Portfolio

<a href="{{ '/assets/sample-portfolio.json' | relative_url }}" download>sample-portfolio.json</a> — replace the transactions with your own, then Portfolio › **IMPORT**.

- `type`: `BUY`, `SELL`, `DIVIDEND` (quantity = shares held, price = cash per share), `SPLIT` (quantity = new shares per old share).

## Troubleshooting

If no data appears, close finterm and run the self-test. It reports `"ok": true` or the stage that failed:

```
Windows   "%LOCALAPPDATA%\Programs\finterm\finterm.exe" --selftest "%TEMP%\finterm-selftest.json"
macOS     /Applications/finterm.app/Contents/MacOS/finterm --selftest /tmp/finterm-selftest.json
Linux     ~/Applications/finterm.AppImage --selftest /tmp/finterm-selftest.json
```

## Update and uninstall

- **Update** — automatic, on by default; installs on restart or quit. Turn it off in About. Manual: Help › Check for Updates.
- **Uninstall** — Windows: Settings › Apps. macOS, Linux: About › **Uninstall finterm…** or `finterm --uninstall`. Asks before deleting data.
- **Move to another computer** — Settings › Storage & Data › **Export…** / **Import…**. Keep the export private; API keys are not in it.

<script src="{{ '/assets/copy.js' | relative_url }}?v={{ site.time | date: '%s' }}" defer></script>
