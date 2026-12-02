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

F — only with a system proxy — opens the proxy tunnel by hand and runs the
TLS handshake byte by byte, changing ONE thing per line, to find where a
secure connection through the proxy dies and on what:
  P0  plain HTTP through the tunnel (no TLS): does the tunnel carry data at all?
  P1  Python's TLS exactly as requests does it (the failing case)
  P2  same, TLS 1.2 only            — the TLS version?
  P3  same, no server name (SNI)    — the site name?
  P4  same hello, sent in 2 pieces  — the first packet's shape?
  P5  same, hello padded to a browser's size (extra ALPN names) — its size?
  P6  same as P1 on a normal socket (wrap_socket, as urllib3 does) instead
      of in memory (wrap_bio)
  CF  curl_cffi handshake only: no disguise / Chrome / Firefox / Safari
Each line says what came back first and after how long: a close in ~0 ms is
the proxy program on this computer; a close after a round trip is further on.

G — requests itself through the system proxy, ONE attempt (finterm makes
four), with each step of its real code path timed: the proxy tunnel (CONNECT), the TLS handshake,
sending the request, reading the answer — so the line says which step fails.

Send the whole output. If F shows failures, run it again after picking a
different node in the VPN app, and once more in Rule mode; send those too.
"""
import re
import socket
import ssl
import sys
import time
import urllib.parse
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
TIMEOUT = 15
TLS_HOSTS = ["fred.stlouisfed.org", "www.google.com", "query1.finance.yahoo.com"]


def shown(x):
    """A proxy URL (or a dict of them) with any password masked: the output gets sent."""
    return re.sub(r"://([^:/@\s]+):[^@/\s]+@", r"://\1:***@", str(x))


def ms(t0):
    return f"{(time.monotonic() - t0) * 1000:.0f} ms"


def tunnel(proxy, host, port):
    """CONNECT through the proxy. Returns (socket, reply text, time) or raises."""
    t0 = time.monotonic()
    s = socket.create_connection(proxy[:2], timeout=TIMEOUT)
    try:
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.sendall(f"CONNECT {host}:{port} HTTP/1.1\r\nHost: {host}:{port}\r\n\r\n".encode())
        reply = b""
        while b"\r\n\r\n" not in reply:
            chunk = s.recv(4096)
            if not chunk:
                raise ConnectionError(f"proxy closed during CONNECT after {ms(t0)}: {reply!r}")
            reply += chunk
        head = reply.split(b"\r\n\r\n", 1)[0].decode("latin-1")
        status = head.split(" ", 2)[1] if head.count(" ") >= 1 else ""
        if not status.startswith("2"):  # refused: say so, don't test TLS over a dead tunnel
            raise ConnectionError(f"proxy REFUSED the tunnel after {ms(t0)}: {head.splitlines()[0] if head else '(empty reply)'!r}")
    except BaseException:
        s.close()
        raise
    return s, head, ms(t0)


def requests_context():
    """The SSL context requests 2.32 builds (urllib3 defaults + certifi), ALPN
    as urllib3 2 sets it."""
    try:
        from urllib3.util.ssl_ import create_urllib3_context
        import certifi
        ctx = create_urllib3_context()
        ctx.load_verify_locations(certifi.where())
    except Exception as e:
        print(f"  (urllib3/certifi not usable — P lines use Python's default TLS settings: {e})")
        ctx = ssl.create_default_context()
    ctx.set_alpn_protocols(["http/1.1"])
    return ctx


def describe(data):
    if not data:
        return "nothing"
    kind = {0x16: "TLS handshake", 0x15: "TLS ALERT", 0x14: "change-cipher-spec", 0x17: "TLS data"}.get(
        data[0], f"NOT TLS (first bytes {data[:24]!r})")
    if data[0] == 0x15 and len(data) >= 7:
        kind += f" level={data[5]} code={data[6]}"
    return f"{kind}, {len(data)} bytes"


def py_tls(proxy, host, ctx, sni=True, split=False):
    """One handshake through a fresh tunnel, by hand. Reports the ClientHello
    size, the first answer, and when the far side closed."""
    try:
        s, head, t_connect = tunnel(proxy, host, 443)
    except Exception as e:
        return f"CONNECT failed: {type(e).__name__}: {e}"
    first = head.splitlines()[0] if head else "?"
    inc, out = ssl.MemoryBIO(), ssl.MemoryBIO()
    obj = ctx.wrap_bio(inc, out, server_hostname=host if sni else None)
    t0 = time.monotonic()
    got_first, hello_len, sent = None, None, 0
    try:
        while True:
            try:
                obj.do_handshake()
                return (f"PASS — {first!r} in {t_connect}; hello {hello_len} B; first answer {got_first}; "
                        f"handshake done in {ms(t0)} ({obj.version()}, {obj.cipher()[0]})")
            except ssl.SSLWantReadError:
                pass
            data = out.read()
            if data:
                if hello_len is None:
                    hello_len = len(data)
                    if split:
                        s.sendall(data[:len(data) // 2])
                        time.sleep(0.2)
                        s.sendall(data[len(data) // 2:])
                    else:
                        s.sendall(data)
                else:
                    s.sendall(data)
                sent += len(data)
            chunk = s.recv(16384)
            if not chunk:
                return (f"FAIL — {first!r} in {t_connect}; hello {hello_len} B sent; "
                        f"far side CLOSED after {ms(t0)} having answered {got_first or 'NOTHING'}")
            if got_first is None:
                got_first = f"{describe(chunk)} after {ms(t0)}"
            inc.write(chunk)
    except ssl.SSLError as e:
        return (f"FAIL — {first!r} in {t_connect}; hello {hello_len} B; first answer {got_first}; "
                f"TLS error after {ms(t0)}: {e}")
    except OSError as e:
        return (f"FAIL — {first!r} in {t_connect}; hello {hello_len} B; first answer {got_first}; "
                f"{type(e).__name__} after {ms(t0)}: {e}")
    finally:
        s.close()


def py_tls_socket(proxy, host, ctx):
    """P1 on a blocking socket with a timeout — the way urllib3 wraps — not
    through memory BIOs."""
    try:
        s, head, t_connect = tunnel(proxy, host, 443)
    except Exception as e:
        return f"CONNECT failed: {type(e).__name__}: {e}"
    t0 = time.monotonic()
    try:
        t = ctx.wrap_socket(s, server_hostname=host)
        out = f"PASS — handshake done in {ms(t0)} ({t.version()}, {t.cipher()[0]})"
        t.close()
        return out
    except Exception as e:
        s.close()
        return f"FAIL — {type(e).__name__} after {ms(t0)}: {e}"


def plain_http(proxy, host):
    try:
        s, head, t_connect = tunnel(proxy, host, 80)
    except Exception as e:
        return f"CONNECT failed: {type(e).__name__}: {e}"
    t0 = time.monotonic()
    try:
        s.sendall(f"GET / HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n".encode())
        data = s.recv(4096)
        line = data.split(b"\r\n", 1)[0].decode("latin-1") if data else ""
        return (f"{'PASS' if line.startswith('HTTP/') else 'FAIL'} — {head.splitlines()[0]!r} in {t_connect}; "
                f"answer {line or 'NOTHING (closed)'!r} after {ms(t0)}")
    except OSError as e:
        return f"FAIL — {type(e).__name__} after {ms(t0)}: {e}"
    finally:
        s.close()


def curl_handshake(proxy_url, host, impersonate):
    """curl's CONNECT_ONLY: the proxy tunnel and the TLS handshake, then stop —
    no HTTP request, so what a site does with the request cannot mix in."""
    try:
        from curl_cffi import requests as creq, CurlOpt
    except Exception as e:
        return f"curl_cffi not available: {e}"
    t0 = time.monotonic()
    try:
        creq.get(f"https://{host}/", proxy=proxy_url, impersonate=impersonate, timeout=TIMEOUT,
                 curl_options={CurlOpt.CONNECT_ONLY: 1})
        return f"PASS — handshake done in {ms(t0)}"
    except Exception as e:
        return f"FAIL — {type(e).__name__} after {ms(t0)}: {str(e)[:160]}"


def requests_steps(proxy_url, url):
    """One real requests.get through the given proxy, one attempt, with
    urllib3's four steps timed: CONNECT (_tunnel), TLS
    (_ssl_wrap_socket_and_match_hostname), sending (request), reading
    (getresponse). The TLS context urllib3 finally hands to ssl is recorded
    at ssl_wrap_socket, after urllib3 has set it up."""
    import requests
    import urllib3.connection as uconn
    from urllib3.connection import HTTPConnection
    steps, settings, patched = [], [], []

    def timed(owner, name, label):
        original = getattr(owner, name)

        def run(*a, **kw):
            t = time.monotonic()
            try:
                out = original(*a, **kw)
                steps.append(f"{label} ok {ms(t)}")
                return out
            except BaseException as e:
                steps.append(f"{label} FAILED after {ms(t)}: {type(e).__name__}: {str(e)[:120]}")
                raise
        setattr(owner, name, run)
        patched.append((owner, name, original))

    def record_context(owner, name):
        original = getattr(owner, name)

        def run(*a, **kw):
            c = kw.get("ssl_context")
            if c is not None and not settings:
                sni = kw.get("server_hostname")
                settings.append(f"{type(c).__module__}.{type(c).__name__}, min={c.minimum_version.name} "
                                f"max={c.maximum_version.name} verify={c.verify_mode.name} "
                                f"check_hostname={c.check_hostname} options={int(c.options):#x} sni={sni}")
            return original(*a, **kw)
        setattr(owner, name, run)
        patched.append((owner, name, original))

    t0 = time.monotonic()
    try:
        timed(HTTPConnection, "_tunnel", "tunnel")
        timed(uconn, "_ssl_wrap_socket_and_match_hostname", "TLS")
        timed(HTTPConnection, "request", "send")
        timed(HTTPConnection, "getresponse", "read")
        record_context(uconn, "ssl_wrap_socket")
        s = requests.Session()
        s.mount("https://", requests.adapters.HTTPAdapter(max_retries=0))
        r = s.get(url, proxies={"http": proxy_url, "https": proxy_url}, timeout=TIMEOUT)
        result = f"PASS — HTTP {r.status_code} in {ms(t0)}"
    except Exception as e:
        result = f"FAIL — {type(e).__name__} after {ms(t0)}"
        if not steps:
            result += f": {str(e)[:200]}"
    finally:
        for owner, name, original in reversed(patched):
            setattr(owner, name, original)
    return (result + " | " + "; ".join(steps or ["no step reached"])
            + ("\n        TLS context: " + ", ".join(settings) if settings else ""))


def with_requests(name, url, expect, proxies):
    """A Session like fred_data.py's: three retries, 15 s timeout."""
    import requests
    s = requests.Session()
    s.mount("https://", requests.adapters.HTTPAdapter(max_retries=3))
    if proxies == DIRECT:  # only the proxy is off; CA bundle settings still apply
        proxies = {"http": None, "https": None, "all": None}
    t0 = time.time()
    try:
        r = s.get(url, timeout=TIMEOUT, proxies=proxies)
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
        r = creq.get(url, timeout=TIMEOUT, impersonate="chrome", **kw)
        ok, detail = answer(r.status_code, r.text, expect)
        show(name, ok, f"{detail} ({time.time() - t0:.1f}s)")
    except Exception as e:
        show(name, False, f"{type(e).__name__}: {str(e)[:300]} ({time.time() - t0:.1f}s)")


def main():
    import requests
    print("python", sys.version.split()[0], "on", sys.platform, "|", ssl.OPENSSL_VERSION,
          "| requests", requests.__version__)
    proxy, found = system_proxy()
    print("system proxy:", shown(found))
    print("requests would use:", shown(requests.utils.get_environ_proxies(FRED) or DIRECT))

    print("\nA — requests, as finterm does (its own proxy choice)")
    with_requests("FRED  fredgraph", FRED, "observation_date", None)
    with_requests("FRED  alfredgraph", ALFRED, "observation_date", None)
    with_requests("FRED  api host", API, "<?xml", None)
    with_requests("Google (control)", GOOGLE, 204, None)

    print("\nB — requests, direct (no proxy)")
    with_requests("FRED  fredgraph", FRED, "observation_date", DIRECT)
    with_requests("Google (control)", GOOGLE, 204, DIRECT)

    if proxy:
        print(f"\nC — requests, through the system proxy {shown(proxy)}")
        with_requests("FRED  fredgraph", FRED, "observation_date", {"http": proxy, "https": proxy})
        with_requests("Google (control)", GOOGLE, 204, {"http": proxy, "https": proxy})

    try:
        import curl_cffi  # noqa: F401
    except Exception as e:
        print("\ncurl_cffi not available:", e)
        if proxy:
            handshakes(proxy)
            steps(proxy)
        return
    print("\nD — curl_cffi (browser TLS handshake), direct")
    with_curl_cffi("FRED  fredgraph", FRED, "observation_date", None)
    if proxy:
        print(f"\nE — curl_cffi, through the system proxy {shown(proxy)}")
        with_curl_cffi("FRED  fredgraph", FRED, "observation_date", proxy)
        handshakes(proxy)
    if proxy:
        steps(proxy)


def steps(proxy_url):
    p = urllib.parse.urlsplit(proxy_url)
    print(f"\nG — requests through {p.scheme}://{p.hostname}:{p.port}, one attempt, each step timed")
    if p.scheme.lower() != "http" or p.username:
        print("  skipped: G speaks only to a plain http:// proxy without a login")
        return
    for name, url in (("FRED", FRED), ("Google", GOOGLE)):
        print(f"  G  {name:6s}", requests_steps(proxy_url, url), flush=True)


def handshakes(proxy_url):
    p = urllib.parse.urlsplit(proxy_url)
    print(f"\nF — the TLS handshake through {p.scheme}://{p.hostname}:{p.port}, one change per line")
    if p.scheme.lower() != "http" or p.username:
        print("  skipped: F speaks only to a plain http:// proxy without a login")
        return
    proxy = (p.hostname, p.port or 80)
    try:
        s, head, t = tunnel(proxy, TLS_HOSTS[0], 443)
        s.close()
        print(f"  proxy's CONNECT reply ({t}): " + " | ".join(head.splitlines()))
    except Exception as e:
        print("  CONNECT through the proxy failed:", e)
        return
    try:
        import curl_cffi  # noqa: F401
        have_curl = True
    except Exception as e:
        print("  curl_cffi not available — CF lines skipped:", e)
        have_curl = False
    ctx = requests_context()
    ctx12 = requests_context()
    ctx12.maximum_version = ssl.TLSVersion.TLSv1_2
    ctx_nosni = requests_context()
    ctx_nosni.check_hostname = False
    ctx_nosni.verify_mode = ssl.CERT_NONE  # without SNI the certificate may not match: only the bytes matter here
    ctx_big = requests_context()
    ctx_big.set_alpn_protocols(["http/1.1"] + [f"x-pad-{i:02d}-" + "p" * 180 for i in range(7)])
    for host in TLS_HOSTS:
        print(f"\n  == {host}")
        if host != "fred.stlouisfed.org":  # FRED does not answer on port 80
            print("  P0 plain HTTP, port 80:     ", plain_http(proxy, host), flush=True)
        print("  P1 Python TLS (requests):   ", py_tls(proxy, host, ctx), flush=True)
        print("  P2 Python TLS 1.2 only:     ", py_tls(proxy, host, ctx12), flush=True)
        print("  P3 Python TLS, no SNI:      ", py_tls(proxy, host, ctx_nosni, sni=False), flush=True)
        print("  P4 Python TLS, hello split: ", py_tls(proxy, host, ctx, split=True), flush=True)
        print("  P5 Python TLS, hello padded:", py_tls(proxy, host, ctx_big), flush=True)
        print("  P6 Python TLS, real socket: ", py_tls_socket(proxy, host, ctx), flush=True)
        for imp in ((None, "chrome", "firefox", "safari") if have_curl else ()):
            print(f"  CF curl_cffi {imp or 'no disguise':12s}   ", curl_handshake(proxy_url, host, imp), flush=True)


if __name__ == "__main__":
    main()
