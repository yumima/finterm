"""requests_tls: requests reuses one TLS context, built before the proxy tunnel.

A customer's Clash (the VPN app, set as the system proxy) closed a CONNECT
tunnel that carried nothing for ~0.7 s, and requests built a new SSL context
— ~0.9 s on that Windows PC — after the tunnel opened and before its TLS
hello: every HTTPS request through the VPN died with SSL UNEXPECTED_EOF
(2026-12-02, tools/check_fred.py wire log). Here, offline: a local HTTPS
server, a proxy that closes a tunnel idle for 0.4 s, and a context build
slowed to 0.6 s. Without the fix requests fails exactly so; with it (wired in
through sitecustomize, as finterm starts Python) it passes, builds the
context once, and certificate checks are as strict as before.
"""
import datetime
import os
import select
import socket
import ssl
import subprocess
import sys
import tempfile
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "..", "scripts"))
IDLE = 0.4
SLOW = 0.6


def child(server_port, proxy_port, bundle, other_port, slow_port):
    """Runs in a fresh interpreter: as finterm's Python when SCRIPTS is on PYTHONPATH."""
    import time
    import urllib3.connection
    import urllib3.util.ssl_
    built = []
    original = urllib3.util.ssl_.create_urllib3_context

    def slow(*a, **k):
        built.append(1)
        time.sleep(SLOW)  # the customer's PC: ~0.9 s
        return original(*a, **k)
    urllib3.util.ssl_.create_urllib3_context = slow
    urllib3.connection.create_urllib3_context = slow
    import requests
    import requests.adapters
    import requests.utils
    requests.adapters.DEFAULT_CA_BUNDLE_PATH = bundle  # the test CA is "the default bundle"
    requests.utils.DEFAULT_CA_BUNDLE_PATH = bundle
    s = requests.Session()
    s.trust_env = False
    proxies = {"https": f"http://127.0.0.1:{proxy_port}"}

    def get(url, session=None, **kw):
        try:
            return f"HTTP {(session or s).get(url, proxies=proxies, timeout=10, **kw).status_code}"
        except Exception as e:
            text = str(e)
            if "CERTIFICATE_VERIFY" in text:
                return "VERIFY"
            # the proxy's close reaches the client as an SSL EOF, or (Windows) a reset
            return "CLOSED" if any(w in text for w in ("EOF", "reset", "aborted", "10054", "10053")) \
                else type(e).__name__
    url = f"https://localhost:{server_port}/"
    out = [get(url) for _ in range(3)]
    s.close()  # new connections from here on
    out.append(get(f"https://localhost:{other_port}/"))  # a server the bundle does not vouch for
    shared_builds = len(built)
    out.append(get(url, verify=bundle))  # a CA path of the caller's own: requests' own way

    class OwnTLS(requests.adapters.HTTPAdapter):  # an adapter with a TLS method of its own
        def init_poolmanager(self, *a, **k):
            super().init_poolmanager(*a, **k)
    own = requests.Session()
    own.trust_env = False
    own.mount("https://", OwnTLS())
    out.append(get(url, session=own))

    # four threads at once, to a server that takes 0.3 s over each hello: with one
    # context shared by all, truststore's lock would queue the handshakes and the
    # waiting tunnels would sit idle past the proxy's limit
    import concurrent.futures
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        results = list(pool.map(lambda _: get(f"https://localhost:{slow_port}/", session=requests.Session()),
                                range(4)))
    out.append(",".join(sorted(set(results))))
    print("|".join(out) + f"|built={shared_builds}")


def make_ca_and_cert(tmp, name):
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID
    now = datetime.datetime.now(datetime.timezone.utc)
    ca_key = ec.generate_private_key(ec.SECP256R1())
    ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, f"finterm test CA {name}")])
    ca = (x509.CertificateBuilder().subject_name(ca_name).issuer_name(ca_name)
          .public_key(ca_key.public_key()).serial_number(x509.random_serial_number())
          .not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(now + datetime.timedelta(days=2))
          .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
          .add_extension(x509.KeyUsage(digital_signature=True, key_cert_sign=True, crl_sign=True,
                                       content_commitment=False, key_encipherment=False, data_encipherment=False,
                                       key_agreement=False, encipher_only=False, decipher_only=False), critical=True)
          .add_extension(x509.SubjectKeyIdentifier.from_public_key(ca_key.public_key()), critical=False)
          .sign(ca_key, hashes.SHA256()))
    key = ec.generate_private_key(ec.SECP256R1())
    cert = (x509.CertificateBuilder().subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "localhost")]))
            .issuer_name(ca_name).public_key(key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(now + datetime.timedelta(days=2))
            .add_extension(x509.SubjectAlternativeName([x509.DNSName("localhost")]), critical=False)
            .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
            .add_extension(x509.ExtendedKeyUsage([x509.oid.ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
            .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(ca_key.public_key()), critical=False)
            .sign(ca_key, hashes.SHA256()))
    pem = lambda c: c.public_bytes(serialization.Encoding.PEM)  # noqa: E731
    paths = {k: os.path.join(tmp, f"{name}-{k}.pem") for k in ("ca", "cert", "key")}
    open(paths["ca"], "wb").write(pem(ca))
    open(paths["cert"], "wb").write(pem(cert) + pem(ca))
    open(paths["key"], "wb").write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                                     serialization.NoEncryption()))
    return paths


def serve_https(paths, delay=0.0):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(paths["cert"], paths["key"])
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(16)

    def one(c):
        try:
            if delay:
                import time
                time.sleep(delay)  # a far server: the hello waits for its answer
            with ctx.wrap_socket(c, server_side=True) as t:
                t.settimeout(5)
                data = b""
                while b"\r\n\r\n" not in data:
                    chunk = t.recv(4096)
                    if not chunk:
                        return
                    data += chunk
                t.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok")
        except (OSError, ssl.SSLError):
            pass

    def loop():
        while True:
            c, _ = srv.accept()
            threading.Thread(target=one, args=(c,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()
    return srv.getsockname()[1]


def serve_proxy():
    """CONNECT proxy that closes a tunnel which carries no client byte for IDLE s (as Clash did)."""
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(16)

    def pipe(a, b):
        try:
            while True:
                d = a.recv(65536)
                if not d:
                    break
                b.sendall(d)
        except OSError:
            pass
        for x in (a, b):
            try:
                x.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def one(c):
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = c.recv(4096)
            if not chunk:
                return c.close()
            head += chunk
        host, port = head.split()[1].decode().rsplit(":", 1)
        u = socket.create_connection(("127.0.0.1" if host == "localhost" else host, int(port)))
        c.sendall(b"HTTP/1.1 200 Connection established\r\n\r\n")
        if not select.select([c], [], [], IDLE)[0]:
            c.close()
            u.close()
            return
        threading.Thread(target=pipe, args=(c, u), daemon=True).start()
        pipe(u, c)

    def loop():
        while True:
            c, _ = srv.accept()
            threading.Thread(target=one, args=(c,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()
    return srv.getsockname()[1]


def main():
    try:
        import cryptography  # noqa: F401
        import requests  # noqa: F401
    except ImportError as e:
        print(f"SKIP : {e}")
        return 77
    fails = []

    def check(name, ok, detail=""):
        print(("PASS : " if ok else "FAIL : ") + name + (f" — {detail}" if not ok else ""))
        if not ok:
            fails.append(name)

    with tempfile.TemporaryDirectory() as tmp:
        good, other = make_ca_and_cert(tmp, "good"), make_ca_and_cert(tmp, "other")
        server, stranger, proxy = serve_https(good), serve_https(other), serve_proxy()
        far = serve_https(good, delay=0.3)
        args = [sys.executable, os.path.abspath(__file__), "child", str(server), str(proxy), good["ca"], str(stranger),
                str(far)]

        def run(with_fix):
            env = {k: v for k, v in os.environ.items() if k not in ("PYTHONPATH", "REQUESTS_CA_BUNDLE", "CURL_CA_BUNDLE")}
            if with_fix:
                env["PYTHONPATH"] = SCRIPTS  # as finterm starts Python: sitecustomize installs the fix
            r = subprocess.run(args, env=env, capture_output=True, text=True, timeout=120)
            line = (r.stdout.strip().splitlines() or [r.stderr.strip()[-300:]])[-1]
            return line.split("|")

        before = run(False)
        check("without the fix: the idle-closing proxy kills requests (SSL EOF, as the customer saw)",
              before[0] == "CLOSED", "|".join(before))
        after = run(True)
        check("with the fix: requests through the same proxy passes", after[:3] == ["HTTP 200"] * 3, "|".join(after))
        check("with the fix: one context for 4 connections to 2 servers, not one each", after[-1] == "built=1", after[-1])
        check("with the fix: a certificate the bundle does not vouch for is still refused",
              after[3] == "VERIFY", after[3])
        check("with the fix: verify=<CA path> is left to requests (still built per connection)", after[4] == "CLOSED",
              after[4])
        check("with the fix: an adapter with its own TLS method is left to requests", after[5] == "CLOSED", after[5])
        check("with the fix: four threads at once all pass (no shared lock queueing them)",
              after[6] == "HTTP 200", after[6])
    print(f"\n{'ALL PASS' if not fails else f'{len(fails)} FAILED'}")
    return 1 if fails else 0


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "child":
        child(int(sys.argv[2]), int(sys.argv[3]), sys.argv[4], int(sys.argv[5]), int(sys.argv[6]))
    else:
        sys.exit(main())
