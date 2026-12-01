"""Can this machine reach FRED, the source of the MACRO INDICATORS rows?

Run it with finterm's own Python:

  Windows:  "%LOCALAPPDATA%\\finterm\\venv-numpy2\\Scripts\\python.exe" check_fred.py
  Linux:    ~/.local/share/finterm/venv-numpy2/bin/python check_fred.py
  macOS:    ~/Library/Application\\ Support/finterm/venv-numpy2/bin/python check_fred.py

finterm reads FRED with Python `requests` (fred.stlouisfed.org/graph/fredgraph.csv).
Each line below is one way of making that request; which ones pass tells us
whether the fault is the route (direct vs the system proxy), the host, or the
client (requests vs curl_cffi, which presents a browser's TLS handshake).
Google is the control: it is unreachable from mainland China except through
the VPN, so it shows which route each line really took.
Send the whole output.
"""
import ssl
import sys
import time
import urllib.request

FRED = "https://fred.stlouisfed.org/graph/fredgraph.csv?id=DFF&cosd=2026-01-01"
ALFRED = "https://alfred.stlouisfed.org/graph/alfredgraph.csv?id=DFF&cosd=2026-01-01"
API = "https://api.stlouisfed.org/fred/series?series_id=DFF"  # no key: a 400 answer still proves the host is reachable
GOOGLE = "https://www.google.com/generate_204"  # blocked from mainland China: passes only through the VPN


def show(name, ok, detail):
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}: {detail}", flush=True)


def system_proxy():
    """(proxy for FRED as an http:// URL or None, what was found as text) —
    the environment's *_PROXY first, else the Windows registry / macOS
    settings, as requests itself decides. A SOCKS proxy is reported, not used."""
    try:
        found = urllib.request.getproxies_environment()
        if not any(k in found for k in ("http", "https", "all")):
            if sys.platform == "win32":
                found = urllib.request.getproxies_registry()
            elif sys.platform == "darwin":
                found = urllib.request.getproxies_macosx_sysconf()
    except Exception as e:
        return None, f"could not read ({e})"
    url = found.get("https") or found.get("all") or found.get("http")
    if not url:
        return None, "none"
    if url.lower().startswith("socks"):
        return None, f"{url} (SOCKS — not tested here)"
    url = url if "://" in url else "http://" + url
    return url, url


def answer(status, text, expect):
    head = (text or "").lstrip()[:60].replace("\n", " | ")
    if expect == 204:
        return status == 204, f"HTTP {status}"
    if expect == "<?xml":  # the keyless API answers 400 with its own XML error: the host is reachable
        return status == 400 and head.startswith(expect), f"HTTP {status} {head!r}"
    return status == 200 and head.startswith(expect), f"HTTP {status} {head!r}"


DIRECT = "direct"


def with_requests(name, url, expect, proxies):
    """A Session like fred_data.py's: three retries, 15 s timeout."""
    import requests
    s = requests.Session()
    s.mount("https://", requests.adapters.HTTPAdapter(max_retries=3))
    if proxies == DIRECT:  # only the proxy is off; CA bundle settings still apply
        proxies = {"http": None, "https": None, "all": None}
    t0 = time.time()
    try:
        r = s.get(url, timeout=15, proxies=proxies)
        ok, detail = answer(r.status_code, r.text, expect)
        show(name, ok, f"{detail} ({time.time() - t0:.1f}s)")
    except Exception as e:
        show(name, False, f"{type(e).__name__}: {str(e)[:300]} ({time.time() - t0:.1f}s)")


def with_curl_cffi(name, url, expect, proxy):
    from curl_cffi import requests as creq
    t0 = time.time()
    try:
        # libcurl reads *_PROXY itself; an empty "all" is what turns that off
        kw = {"proxy": proxy} if proxy else {"proxies": {"all": ""}}
        r = creq.get(url, timeout=15, impersonate="chrome", **kw)
        ok, detail = answer(r.status_code, r.text, expect)
        show(name, ok, f"{detail} ({time.time() - t0:.1f}s)")
    except Exception as e:
        show(name, False, f"{type(e).__name__}: {str(e)[:300]} ({time.time() - t0:.1f}s)")


def main():
    import requests
    print("python", sys.version.split()[0], "on", sys.platform, "|", ssl.OPENSSL_VERSION,
          "| requests", requests.__version__)
    proxy, found = system_proxy()
    print("system proxy:", found)
    print("requests would use:", requests.utils.get_environ_proxies(FRED) or DIRECT)

    print("\nA — requests, as finterm does (its own proxy choice)")
    with_requests("FRED  fredgraph", FRED, "observation_date", None)
    with_requests("FRED  alfredgraph", ALFRED, "observation_date", None)
    with_requests("FRED  api host", API, "<?xml", None)
    with_requests("Google (control)", GOOGLE, 204, None)

    print("\nB — requests, direct (no proxy)")
    with_requests("FRED  fredgraph", FRED, "observation_date", DIRECT)
    with_requests("Google (control)", GOOGLE, 204, DIRECT)

    if proxy:
        print(f"\nC — requests, through the system proxy {proxy}")
        with_requests("FRED  fredgraph", FRED, "observation_date", {"http": proxy, "https": proxy})
        with_requests("Google (control)", GOOGLE, 204, {"http": proxy, "https": proxy})

    try:
        import curl_cffi  # noqa: F401
    except Exception as e:
        print("\ncurl_cffi not available:", e)
        return
    print("\nD — curl_cffi (browser TLS handshake), direct")
    with_curl_cffi("FRED  fredgraph", FRED, "observation_date", None)
    if proxy:
        print(f"\nE — curl_cffi, through the system proxy {proxy}")
        with_curl_cffi("FRED  fredgraph", FRED, "observation_date", proxy)


if __name__ == "__main__":
    main()
