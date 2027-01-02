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

H — the wire: a relay inside this script sits between Python and the proxy
and records every byte, so the passing handshake (P6) and the failing one
(requests) can be compared exactly — CONNECT text, the TLS hello decoded
field by field, what came back, and who closed the connection when.

L — a ladder from P6 (passes) to requests (fails), swapping ONE piece per
step; the first step that fails names the piece. L10/L11 are requests with
the fix finterm makes (one at a time, four at once); T times building a TLS
context on this computer.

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
            wire(proxy)
            ladder(proxy)
        return
    print("\nD — curl_cffi (browser TLS handshake), direct")
    with_curl_cffi("FRED  fredgraph", FRED, "observation_date", None)
    if proxy:
        print(f"\nE — curl_cffi, through the system proxy {shown(proxy)}")
        with_curl_cffi("FRED  fredgraph", FRED, "observation_date", proxy)
        handshakes(proxy)
    if proxy:
        steps(proxy)
        wire(proxy)
        ladder(proxy)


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


# ---------------------------------------------------------------- H: the wire
TLS_EXT = {0: "sni", 5: "status_request", 10: "groups", 11: "ec_point_formats", 13: "sig_algs",
           16: "alpn", 18: "sct", 21: "padding", 22: "encrypt_then_mac", 23: "ems", 27: "compress_cert",
           35: "session_ticket", 41: "psk", 42: "early_data", 43: "versions", 44: "cookie",
           45: "psk_modes", 49: "post_handshake_auth", 50: "sig_algs_cert", 51: "key_share",
           17513: "alps", 65281: "renegotiation", 65037: "ech"}


def hello_summary(data):
    """A TLS ClientHello (one or more records) → its fields, in order."""
    try:
        body = b""
        i = 0
        while i + 5 <= len(data) and data[i] == 0x16:
            n = int.from_bytes(data[i + 3:i + 5], "big")
            body += data[i + 5:i + 5 + n]
            i += 5 + n
        if not body or body[0] != 1:
            return f"not a ClientHello ({data[:8].hex()})"
        p = 4 + 2 + 32
        sid = body[p]
        p += 1 + sid
        ncs = int.from_bytes(body[p:p + 2], "big")
        cs = body[p + 2:p + 2 + ncs]
        p += 2 + ncs
        p += 1 + body[p]
        end = p + 2 + int.from_bytes(body[p:p + 2], "big")
        p += 2
        exts = []
        while p + 4 <= end:
            t = int.from_bytes(body[p:p + 2], "big")
            n = int.from_bytes(body[p + 2:p + 4], "big")
            d = body[p + 4:p + 4 + n]
            name = TLS_EXT.get(t, str(t))
            if t == 0:
                name += "=" + d[5:].decode("latin-1")
            elif t == 16:
                q, alpn = 2, []
                while q < len(d):
                    alpn.append(d[q + 1:q + 1 + d[q]].decode("latin-1"))
                    q += 1 + d[q]
                name += "=" + "/".join(alpn)
            elif t == 51:
                q, groups = 2, []
                while q + 4 <= len(d):
                    groups.append(int.from_bytes(d[q:q + 2], "big"))
                    q += 4 + int.from_bytes(d[q + 2:q + 4], "big")
                name += "=" + "/".join(hex(g) for g in groups)
            else:
                name += f"({n})"
            exts.append(name)
            p += 4 + n
        return (f"{i} B, session id {sid} B, "
                f"{ncs // 2} ciphers [{cs[:6].hex()}…], ext: " + ", ".join(exts))
    except Exception as e:
        return f"undecodable ({type(e).__name__}: {e}); first bytes {data[:16].hex()}"


class Relay:
    """127.0.0.1:<port> → the proxy, logging both directions with times."""

    def __init__(self, proxy):
        import threading
        self.proxy, self.conns, self.lock = proxy, [], threading.Lock()
        self.srv = socket.socket()
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(8)
        self.port = self.srv.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        import threading
        while True:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            log = {"t0": time.monotonic(), "up": b"", "down": b"", "events": []}
            with self.lock:
                self.conns.append(log)
            try:
                u = socket.create_connection(self.proxy[:2], timeout=TIMEOUT)
            except OSError as e:
                log["events"].append((0, "relay could not reach the proxy: " + str(e)))
                c.close()
                continue
            threading.Thread(target=self._pump, args=(c, u, log, "up"), daemon=True).start()
            threading.Thread(target=self._pump, args=(u, c, log, "down"), daemon=True).start()

    def _pump(self, a, b, log, way):
        who = "python" if way == "up" else "proxy"
        while True:
            try:
                d = a.recv(65536)
            except OSError as e:
                log["events"].append((time.monotonic() - log["t0"], f"{who} side error: {e}"))
                d = b""
            if not d:
                log["events"].append((time.monotonic() - log["t0"], f"{who} closed"))
                try:
                    b.shutdown(socket.SHUT_WR)
                except OSError:
                    pass
                return
            log[way] += d
            log["events"].append((time.monotonic() - log["t0"], f"{who} sent {len(d)} B"))
            try:
                b.sendall(d)
            except OSError:
                return

    def take(self):
        time.sleep(0.5)
        with self.lock:
            conns, self.conns = self.conns, []
        return conns

    def close(self):
        self.srv.close()


def wire_report(log):
    up, down = log["up"], log["down"]
    lines = []
    head, _, tls_up = up.partition(b"\r\n\r\n")
    lines.append("CONNECT sent: " + repr(head.decode("latin-1")))
    rhead, _, tls_down = down.partition(b"\r\n\r\n")
    lines.append("proxy reply:  " + repr(rhead.decode("latin-1")))
    lines.append("hello:        " + (hello_summary(tls_up) if tls_up else "NONE SENT"))
    lines.append("came back:    " + (describe(tls_down) if tls_down else "nothing after the CONNECT reply"))
    lines.append("timeline:     " + "; ".join(f"{t * 1000:.0f} ms {e}" for t, e in log["events"][:14]))
    return lines


def wire(proxy_url):
    p = urllib.parse.urlsplit(proxy_url)
    print(f"\nH — the wire, through a relay to {p.scheme}://{p.hostname}:{p.port}")
    if p.scheme.lower() != "http" or p.username:
        print("  skipped: H speaks only to a plain http:// proxy without a login")
        return
    relay = Relay((p.hostname, p.port or 80))
    via = f"http://127.0.0.1:{relay.port}"
    try:
        print("  H1 P6 (passes before):", py_tls_socket(("127.0.0.1", relay.port), "fred.stlouisfed.org", requests_context()))
        for log in relay.take():
            for line in wire_report(log):
                print("      " + line)
        import requests
        s = requests.Session()
        s.mount("https://", requests.adapters.HTTPAdapter(max_retries=0))
        try:
            r = s.get(FRED, proxies={"http": via, "https": via}, timeout=TIMEOUT)
            res = f"PASS — HTTP {r.status_code}"
        except Exception as e:
            res = f"FAIL — {type(e).__name__}: {str(e)[:150]}"
        print("  H2 requests (fails before):", res)
        for log in relay.take():
            for line in wire_report(log):
                print("      " + line)
    finally:
        relay.close()


FIX_URL = "https://raw.githubusercontent.com/hanlexon/finterm/main/app/scripts/requests_tls.py"


def fetch_fix():
    """requests_tls as a module: from beside this file, else from the repository."""
    import os
    import types
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "app", "scripts", "requests_tls.py")
    try:
        if os.path.exists(here):
            source = open(here, encoding="utf-8").read()
        else:
            with urllib.request.urlopen(FIX_URL, timeout=TIMEOUT) as r:  # follows the system proxy
                source = r.read().decode("utf-8")
        module = types.ModuleType("requests_tls")
        exec(compile(source, "requests_tls.py", "exec"), module.__dict__)
        return module
    except Exception as e:
        return f"{type(e).__name__}: {e}"


# ------------------------------------------------------- L: P6 → requests ladder
def ladder(proxy_url):
    p = urllib.parse.urlsplit(proxy_url)
    print(f"\nL — from P6 (passes) to requests (fails), one piece swapped per step")
    if p.scheme.lower() != "http" or p.username:
        print("  skipped: L speaks only to a plain http:// proxy without a login")
        return
    import certifi
    import requests
    import urllib3
    import urllib3.connection as uconn
    from urllib3.connection import HTTPSConnection
    proxy = (p.hostname, p.port or 80)
    host = "fred.stlouisfed.org"
    ctx = requests_context()

    def u3_tls(sock):
        return uconn._ssl_wrap_socket_and_match_hostname(
            sock, cert_reqs="CERT_REQUIRED", ssl_version=None, ssl_minimum_version=None,
            ssl_maximum_version=None, cert_file=None, key_file=None, key_password=None,
            ca_certs=certifi.where(), ca_cert_dir=None, ca_cert_data=None, assert_hostname=None,
            assert_fingerprint=None, server_hostname=host, ssl_context=None).socket

    def u3_socket_and_tunnel():
        c = HTTPSConnection(proxy[0], proxy[1], timeout=TIMEOUT)
        c.set_tunnel(host, 443)
        sock = c._new_conn()
        c.sock = sock
        c._tunnel()
        return sock

    def hand_socket_u3_connect():
        s = socket.create_connection(proxy, timeout=TIMEOUT)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        return s

    def u3_socket_hand_connect():
        c = HTTPSConnection(proxy[0], proxy[1], timeout=TIMEOUT)
        s = c._new_conn()
        s.sendall(f"CONNECT {host}:443 HTTP/1.1\r\nHost: {host}:443\r\n\r\n".encode())
        reply = b""
        while b"\r\n\r\n" not in reply:
            chunk = s.recv(4096)
            if not chunk:
                raise ConnectionError("proxy closed during CONNECT")
            reply += chunk
        return s

    def fresh_ctx():
        from urllib3.util.ssl_ import create_urllib3_context
        c = create_urllib3_context(cert_reqs=ssl.CERT_REQUIRED)
        c.load_verify_locations(certifi.where())
        c.set_alpn_protocols(["http/1.1"])
        return c

    def run(label, fn):
        t0 = time.monotonic()
        try:
            out = fn()
            print(f"  {label:58s} PASS in {ms(t0)}" + (f" ({out})" if isinstance(out, str) else ""), flush=True)
        except Exception as e:
            print(f"  {label:58s} FAIL after {ms(t0)}: {type(e).__name__}: {str(e)[:140]}", flush=True)

    def tls_done(sock):
        v = sock.version()
        sock.close()
        return v

    run("L1 hand socket+CONNECT, prebuilt context (= P6)",
        lambda: tls_done(ctx.wrap_socket(tunnel(proxy, host, 443)[0], server_hostname=host)))
    run("L2 urllib3 socket, hand CONNECT, prebuilt context",
        lambda: tls_done(ctx.wrap_socket(u3_socket_hand_connect(), server_hostname=host)))
    run("L3 urllib3 socket+CONNECT (http.client), prebuilt context",
        lambda: tls_done(ctx.wrap_socket(u3_socket_and_tunnel(), server_hostname=host)))
    run("L4 hand socket+CONNECT, context built fresh BEFORE the tunnel",
        lambda: tls_done(fresh_ctx().wrap_socket(tunnel(proxy, host, 443)[0], server_hostname=host)))

    def built_after_tunnel():
        sock = tunnel(proxy, host, 443)[0]
        return tls_done(fresh_ctx().wrap_socket(sock, server_hostname=host))
    run("L4b same, context built fresh AFTER the tunnel opens", built_after_tunnel)
    run("L5 hand socket+CONNECT, urllib3's TLS call",
        lambda: tls_done(u3_tls(tunnel(proxy, host, 443)[0])))
    run("L6 urllib3 socket+CONNECT, urllib3's TLS call",
        lambda: tls_done(u3_tls(u3_socket_and_tunnel())))

    def u3_connect():
        c = HTTPSConnection(host, 443, timeout=TIMEOUT, cert_reqs="CERT_REQUIRED", ca_certs=certifi.where())
        c.set_tunnel(host, 443)
        c.host, c.port = proxy[0], proxy[1]  # the TCP connection goes to the proxy, the tunnel to the host
        c.connect()
        v = c.sock.version()
        c.close()
        return v
    run("L7 urllib3 HTTPSConnection.connect()", u3_connect)

    def u3_pool():
        pm = urllib3.ProxyManager(proxy_url, cert_reqs="CERT_REQUIRED", ca_certs=certifi.where(), retries=False,
                                  timeout=TIMEOUT)
        r = pm.request("GET", FRED)
        return f"HTTP {r.status}"
    run("L8 urllib3 ProxyManager GET (no requests)", u3_pool)

    def req():
        s = requests.Session()
        s.mount("https://", requests.adapters.HTTPAdapter(max_retries=0))
        return f"HTTP {s.get(FRED, proxies={'http': proxy_url, 'https': proxy_url}, timeout=TIMEOUT).status_code}"
    run("L9 requests GET (= G)", req)

    # The fix finterm makes: app/scripts/requests_tls.py itself, taken from the
    # repository (or from beside this file), installed into this requests.
    fix = fetch_fix()
    if isinstance(fix, str):
        print(f"  L10 the fix: could not load requests_tls.py ({fix})")
    else:
        fix.install()

        def one():
            s = requests.Session()
            s.mount("https://", requests.adapters.HTTPAdapter(max_retries=0))
            return f"HTTP {s.get(FRED, proxies={'http': proxy_url, 'https': proxy_url}, timeout=TIMEOUT).status_code}"
        run("L10 requests GET with finterm's fix (requests_tls)", one)
        run("L10 again (a new connection)", one)

        def four():
            import concurrent.futures
            with concurrent.futures.ThreadPoolExecutor(4) as pool:
                futures = [pool.submit(one) for _ in range(4)]
            got = []
            for fu in futures:
                try:
                    got.append(fu.result())
                except Exception as e:
                    got.append(f"{type(e).__name__}: {str(e)[-60:]}")
            if not all(g.startswith("HTTP") for g in got):
                raise RuntimeError(" | ".join(got))
            return ", ".join(got)
        run("L11 four at once with the fix (as fred_data fetches)", four)

    # Where the time of building a context goes on this computer
    from urllib3.util.ssl_ import create_urllib3_context
    for _ in range(2):
        t0 = time.monotonic()
        c = create_urllib3_context(cert_reqs=ssl.CERT_REQUIRED)
        t1 = time.monotonic()
        c.load_verify_locations(certifi.where())
        t2 = time.monotonic()
        print(f"  T  build a context: create {(t1 - t0) * 1000:.0f} ms, load the CA bundle {(t2 - t1) * 1000:.0f} ms "
              f"({type(c).__module__}.{type(c).__name__})")

if __name__ == "__main__":
    main()
