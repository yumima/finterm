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

Version {{ r.version }}{% if r.released %} · released <time datetime="{{ r.released }}">{{ r.released | date: "%-d %B %Y, %H:%M" }} UTC</time>{% endif %}{% if r.build %} · build {{ r.build }}{% endif %} · [release notes]({{ r.page }}) \| [install guide]({{ site.install_url }}) \| [all releases]({{ site.repo_url }}/releases)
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

- Per user, in `%LOCALAPPDATA%\Programs\finterm`. No administrator rights.

### macOS 13+ (Apple Silicon or Intel)

1. Open the `.dmg`; start **finterm** from it.
2. First start is blocked: **Done**, then System Settings → Privacy & Security → **Open Anyway**.
3. Click **Install**.

### Update, move, remove

- **Update** — install the new version over the old one. Data is kept.
- **Move** — Settings › Storage & Data › **Export…** / **Import…**. Keep the export private; API keys are not in it.
- **Remove** — Windows: Settings › Apps. macOS, Linux: About › **Uninstall finterm…** or `finterm --uninstall`.

## First start

1. **Setup** — finterm downloads its own Python and libraries: about 8 GB (10 GB free to start), 10–20 minutes, internet required, once. It uses nothing installed on the computer and changes nothing outside its own folder.
2. **Local account** — username and a 4–6 digit PIN, then a **recovery key**, shown once: it sets a new PIN if you forget yours. Both stay on this computer.
3. **Dashboard** — the data process starts in the background. Later starts go to the PIN.

## Troubleshooting

If no data appears, close finterm and run the self-test. It repeats setup, starts the data process, fetches one quote and reports `"ok": true` or the stage that failed:

```
Windows   "%LOCALAPPDATA%\Programs\finterm\finterm.exe" --selftest "%TEMP%\finterm-selftest.json"
macOS     /Applications/finterm.app/Contents/MacOS/finterm --selftest /tmp/finterm-selftest.json
Linux     ~/Applications/finterm.AppImage --selftest /tmp/finterm-selftest.json
```

Every release passes the self-test on all three systems before publication.

## Signing and updates

- **Signing** — installers are free and unsigned (signing is a paid service), hence the one-time Windows and macOS prompts. Built from [source]({{ site.repo_url }}) by public CI.
- **Updates** — off by default. Enable the daily check at the status-bar prompt or in About, or run Help › Check for Updates. Updates download in the background and install on restart or quit; workspace and data are kept, and a version that fails to start is rolled back, with its data as that version left it.

<script src="{{ '/assets/copy.js' | relative_url }}?v={{ site.time | date: '%s' }}" defer></script>
