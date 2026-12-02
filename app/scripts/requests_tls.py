"""One TLS context for requests, built before any proxy tunnel opens.

requests 2.32.5 gives urllib3 no SSL context, so urllib3 builds a fresh one
and loads the CA bundle into it for EVERY connection — and through a proxy it
does that after the CONNECT tunnel is open, before sending its TLS hello.
On a customer's Windows PC that build took ~0.9 s, and Clash (the VPN app,
the system proxy) closes a tunnel that has carried no bytes for ~0.7 s, so
every HTTPS request through it died with SSL UNEXPECTED_EOF (2026-12-02,
tools/check_fred.py: the wire log shows the proxy's close at 703 ms and
Python's hello at 843 ms; the same handshake with a context built beforehand
passes).

install() (run from sitecustomize at start-up) patches requests' HTTPAdapter
when requests is first imported: a request that verifies against the default
CA bundle, through an adapter with no TLS settings or TLS methods of its own,
is given a context built beforehand with that same bundle — so nothing slow
happens between the tunnel and the hello. One context per thread: truststore
(pip_system_certs puts it into every start) holds a per-context lock for a
whole handshake, so a context shared across threads would make concurrent
fetches queue behind each other with their tunnels idle. Every other request
(a CA path, verify=False, a client certificate, an adapter's own TLS options)
keeps requests' own behaviour.
"""
import threading

_TARGET = "requests.adapters"
_local = threading.local()   # .contexts: {(ca_certs, ca_cert_dir): context}, this thread's
_failed = set()              # bundles a context could not be built for: requests' own way

# urllib3 pool options that configure or change a context (SSL_KEYWORDS):
# an adapter that sets any of them keeps requests' own per-connection contexts.
_TLS_OPTIONS = ("key_file", "cert_file", "cert_reqs", "ca_certs", "ssl_version", "ssl_minimum_version",
                "ssl_maximum_version", "ca_cert_dir", "ssl_context", "key_password", "server_hostname",
                "ca_cert_data", "assert_hostname", "assert_fingerprint")
_ADAPTER_TLS_METHODS = ("init_poolmanager", "proxy_manager_for", "cert_verify",
                        "build_connection_pool_key_attributes", "get_connection_with_tls_context")


def _bundle(adapter, original_cert_verify):
    """The (ca_certs, ca_cert_dir) requests would load for verify=True, found by
    requests' own code (its location differs between versions)."""
    import types
    probe = types.SimpleNamespace(ca_certs=None, ca_cert_dir=None)
    original_cert_verify(adapter, probe, "https://", True, None)
    return probe.ca_certs, probe.ca_cert_dir


def _context(bundle):
    """This thread's context for the bundle, or None (then requests carries on as it would)."""
    contexts = getattr(_local, "contexts", None)
    if contexts is None:
        contexts = _local.contexts = {}
    ctx = contexts.get(bundle)
    if ctx is None and bundle not in _failed:
        try:
            import ssl
            from urllib3.util.ssl_ import create_urllib3_context
            ctx = create_urllib3_context(cert_reqs=ssl.CERT_REQUIRED)
            ctx.load_verify_locations(cafile=bundle[0], capath=bundle[1])
            contexts[bundle] = ctx
        except Exception:
            _failed.add(bundle)
            return None
    return ctx


def _plain(adapter, base):
    """An adapter with no TLS settings or TLS methods of its own."""
    if any(getattr(type(adapter), m, None) is not getattr(base, m) for m in _ADAPTER_TLS_METHODS):
        return False
    managers = [getattr(adapter, "poolmanager", None)] + list(getattr(adapter, "proxy_manager", {}).values())
    return not any(k in getattr(m, "connection_pool_kw", {}) for m in managers if m is not None for k in _TLS_OPTIONS)


def _patch(module):
    Adapter = getattr(module, "HTTPAdapter", None)
    if Adapter is None or getattr(Adapter.cert_verify, "_finterm_tls", False):
        return
    key_attributes = Adapter.build_connection_pool_key_attributes
    original_cert_verify = Adapter.cert_verify

    def build_connection_pool_key_attributes(self, request, verify, cert=None):
        host_params, pool_kwargs = key_attributes(self, request, verify, cert)
        if verify is True and not cert and host_params.get("scheme") == "https" and _plain(self, Adapter):
            try:
                bundle = _bundle(self, original_cert_verify)
            except Exception:
                bundle = None  # requests' own cert_verify will report it
            ctx = _context(bundle) if bundle else None
            if ctx is not None:
                pool_kwargs["ssl_context"] = ctx
        return host_params, pool_kwargs

    def cert_verify(self, conn, url, verify, cert):
        original_cert_verify(self, conn, url, verify, cert)
        ctx = getattr(conn, "conn_kw", {}).get("ssl_context")
        bundle = (getattr(conn, "ca_certs", None), getattr(conn, "ca_cert_dir", None))
        if ctx is not None and ctx is getattr(_local, "contexts", {}).get(bundle):
            # That bundle is already in this context; urllib3 would load it
            # again on every connection, after the tunnel opens.
            conn.ca_certs = None
            conn.ca_cert_dir = None

    cert_verify._finterm_tls = True
    build_connection_pool_key_attributes._finterm_tls = True
    Adapter.build_connection_pool_key_attributes = build_connection_pool_key_attributes
    Adapter.cert_verify = cert_verify


class _Finder:
    """Patches requests.adapters right after it is imported — no import of
    requests here (most scripts' start-up should not pay for it)."""

    def find_spec(self, name, path=None, target=None):
        if name != _TARGET:
            return None
        import sys
        spec = None
        for finder in sys.meta_path:  # whoever would have found it without us
            if finder is self or not hasattr(finder, "find_spec"):
                continue
            spec = finder.find_spec(name, path, target)
            if spec is not None:
                break
        if spec is None or spec.loader is None or not hasattr(spec.loader, "exec_module"):
            return spec
        exec_module = spec.loader.exec_module

        def exec_and_patch(module):
            exec_module(module)
            try:
                _patch(module)
            except Exception:
                pass

        spec.loader.exec_module = exec_and_patch
        return spec


def install():
    import sys
    if _TARGET in sys.modules:
        _patch(sys.modules[_TARGET])
    elif not any(isinstance(f, _Finder) for f in sys.meta_path):
        sys.meta_path.insert(0, _Finder())
    return True
