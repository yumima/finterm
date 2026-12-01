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

Version {{ r.version }}{% if r.released %} · released <time datetime="{{ r.released }}">{{ r.released | date: "%-d %B %Y, %H:%M" }} UTC</time>{% endif %}{% if r.build %} · build {{ r.build }}{% endif %} · [release notes]({{ r.page }}) · [all releases]({{ site.repo_url }}/releases)
{% else %}
<p><a class="button" href="{{ site.repo_url }}/releases/latest">Get the latest release</a></p>
{% endif %}

## Install

**Linux (x86-64)** — paste in a terminal:

{% capture one_line %}curl -fsSL {{ site.url }}{{ site.baseurl }}/install.sh | sh{% endcapture %}
{% include cmd.html cmd=one_line %}

<p class="steps">Downloads finterm, checks it, installs it for you alone (no <code>sudo</code>). Then start <strong>finterm</strong> from the applications menu. Run the command again to update.</p>

<details class="alt">
<summary>Downloaded the AppImage with the button above instead?</summary>
<p>Run it from the folder it was saved in, then click <strong>Install</strong>:</p>
{% include cmd.html cmd="chmod +x finterm-*.AppImage && ./finterm-*.AppImage" %}
</details>

**Windows 10/11 (x64)**

1. Run the installer. At SmartScreen: **More info → Run anyway**.
2. Click **Next**, then **Finish**. No administrator rights needed.

**macOS 13+ (Apple Silicon or Intel)**

1. Open the disk image and start **finterm** from it.
2. macOS stops it the first time: click **Done**, then System Settings → Privacy & Security → **Open Anyway** (macOS 13–14: right-click → **Open** → **Open**).
3. Click **Install**.

**Updating, moving, removing** — the same download over an installed finterm offers **Update**, keeping your data; when a version changes how data is stored, the data is backed up first (`finterm-backups/`, beside the data folder). Settings › Storage & Data › **Export…** / **Import…** moves your data to another computer: keep the file private (it holds your accounts); API keys stay in the keyring. Uninstall: Windows Settings › Apps; macOS and Linux About › **Uninstall finterm…** (or `finterm --uninstall`). It removes the Python tools too, and asks whether to delete your data.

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
