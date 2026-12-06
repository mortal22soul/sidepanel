#!/usr/bin/env python3
"""Serve the Sidepanel web app while the USB display is stopped or running."""

import argparse
import hashlib
import hmac
import http.client
from http.cookies import CookieError, SimpleCookie
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import socket
import ssl
import subprocess
import tempfile
import threading

ROOT = Path(__file__).resolve().parent.parent
ASSETS = {
    "/": ("web/index.html", "text/html"),
    "/viewer.css": ("src/viewer.css", "text/css"),
    "/viewer.js": ("src/viewer.js", "text/javascript"),
    "/manifest.webmanifest": ("web/manifest.webmanifest", "application/manifest+json"),
    "/worker.js": ("web/worker.js", "text/javascript"),
    "/icon-192.png": ("web/icon-192.png", "image/png"),
    "/icon-512.png": ("web/icon-512.png", "image/png"),
}
SESSION = re.compile(rb"http://([0-9.]+):48080/#([a-f0-9]{64})")
SETUP = re.compile(rb"Setup code: ((?:[0-9A-F]{4}-){4}[0-9]{6})")
COOKIE = "__Host-sidepanel"
MAX_BODY = 65536


def certificates(directory, address):
    ca = directory / "Sidepanel-Web-CA.crt"
    key = directory / "ca.key"
    cert = directory / "server.crt"
    server_key = directory / "server.key"

    def openssl(*args):
        subprocess.run(["openssl", *args], check=True, stdout=subprocess.DEVNULL)

    if not ca.exists() and not key.exists():
        openssl("req", "-new", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
                "-nodes", "-days", "3650", "-subj", "/CN=Sidepanel Local Web CA",
                "-addext", "basicConstraints=critical,CA:TRUE,pathlen:0",
                "-addext", "keyUsage=critical,keyCertSign,cRLSign", "-keyout", key, "-out", ca)

    checks = (["x509", "-in", cert, "-noout", "-checkend", "86400"],
              ["verify", "-CAfile", ca, "-verify_ip", address, cert])
    if not server_key.is_file() or not all(subprocess.run(["openssl", *args], stdout=subprocess.DEVNULL,
                                                          stderr=subprocess.DEVNULL).returncode == 0 for args in checks):
        with tempfile.TemporaryDirectory(dir=directory) as temporary:
            temp = Path(temporary)
            extensions = temp / "extensions"
            extensions.write_text(f"subjectAltName=IP:{address}\nextendedKeyUsage=serverAuth\n"
                                  "keyUsage=critical,digitalSignature\nbasicConstraints=critical,CA:FALSE\n")
            openssl("req", "-new", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
                    "-subj", "/CN=Sidepanel Web", "-keyout", temp / "key", "-out", temp / "request")
            openssl("x509", "-req", "-in", temp / "request", "-CA", ca, "-CAkey", key,
                    "-set_serial", "0x" + secrets.token_hex(16), "-days", "365", "-sha256",
                    "-extfile", extensions, "-out", temp / "certificate")
            (temp / "certificate").replace(cert)
            (temp / "key").replace(server_key)

    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(cert, server_key)
    return context


class WebServer(ThreadingHTTPServer):
    def __init__(self, address, port, directory, runtime, tls):
        self.host = f"{address}:{port}"
        self.origin = f"https://{self.host}"
        self.address = address
        self.runtime = runtime
        self.credential = directory / "browser"
        self.pair_lock = threading.Lock()
        self.attempts = (None, 0)
        super().__init__((address, port), Handler, bind_and_activate=False)
        # Bind only to the USB address, including while the cable is unplugged.
        self.socket.setsockopt(socket.SOL_IP, getattr(socket, "IP_FREEBIND", 15), 1)
        self.server_bind()
        self.server_activate()
        self.tls = tls

    def process_request_thread(self, request, client_address):
        try:
            request.settimeout(8)
            with self.tls.wrap_socket(request, server_side=True) as secure:
                super().process_request_thread(secure, client_address)
        except OSError:
            self.close_request(request)

    def display(self):
        try:
            with socket.socket(socket.AF_UNIX) as client:
                client.settimeout(1)
                client.connect(str(self.runtime / "sidepanel-host.sock"))
                client.sendall(b'{"action":"status"}\n')
                with client.makefile("rb") as response:
                    state = json.loads(response.readline(65536))
            link = SESSION.fullmatch(state.get("url", "").encode())
            code = SETUP.fullmatch(("Setup code: " + state.get("code", "")).encode())
            if link and link[1].decode() == self.address:
                return link[2].decode(), code[1].decode() if code else ""
        except (OSError, ValueError):
            pass
        return None

    def pair(self, setup):
        with self.pair_lock:
            display = self.display()
            if not display or not display[1]:
                return 503, None
            token, code = display
            attempts = self.attempts[1] if self.attempts[0] == token else 0
            if attempts >= 8:
                return 429, None
            if not hmac.compare_digest(setup, code.replace("-", "")):
                self.attempts = (token, attempts + 1)
                return 401, None
            credential = secrets.token_hex(32)
            self.store_browser(credential, paused=False)
            return 204, credential

    def browser_paused(self, credential):
        if not credential:
            return None
        try:
            record = self.credential.read_bytes()
        except OSError:
            return None
        if record[32:] not in (b"", b"\x01") or not hmac.compare_digest(
                record[:32], hashlib.sha256(credential.encode()).digest()):
            return None
        return record[32:] == b"\x01"

    def store_browser(self, credential, paused):
        # Existing pairings contain only the hash. A paused pairing adds one byte.
        digest = hashlib.sha256(credential.encode()).digest()
        temporary = self.credential.with_suffix(".new")
        temporary.write_bytes(digest + (b"\x01" if paused else b""))
        temporary.replace(self.credential)

    def pause_browser(self, credential, paused):
        with self.pair_lock:
            if self.browser_paused(credential) is None:
                return False
            self.store_browser(credential, paused)
            return True


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_args):
        pass

    def send(self, status, body=b"", mime="text/plain", cookie=None):
        self.send_response(status)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Content-Security-Policy",
                         "default-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'")
        if cookie:
            self.send_header("Set-Cookie", f"{COOKIE}={cookie}; Path=/; Max-Age=31536000; Secure; HttpOnly; SameSite=Strict")
        self.end_headers()
        self.wfile.write(body)

    def browser_credential(self):
        try:
            cookies = SimpleCookie(self.headers.get("Cookie", ""))
            value = cookies[COOKIE].value
            if re.fullmatch(r"[a-f0-9]{64}", value):
                return value
        except (CookieError, KeyError, ValueError):
            pass
        return ""

    def do_GET(self):
        if self.headers.get("Host") != self.server.host:
            self.send(400)
        elif self.path in ASSETS:
            path, mime = ASSETS[self.path]
            self.send(200, (ROOT / path).read_bytes(), mime)
        elif self.path == "/api/status":
            paused = self.server.browser_paused(self.browser_credential())
            body = {"paired": paused is not None, "paused": paused is True,
                    "active": self.server.display() is not None}
            self.send(200, json.dumps(body).encode(), "application/json")
        else:
            self.send(404)

    def do_POST(self):
        if self.headers.get("Host") != self.server.host or self.headers.get("Origin") != self.server.origin:
            return self.send(403)
        length = self.headers.get("Content-Length", "0")
        if not length.isdecimal() or len(length) > 5 or int(length) > MAX_BODY:
            return self.send(413)
        if self.path == "/api/pair":
            if int(length) > 256:
                return self.send(413)
            try:
                code = json.loads(self.rfile.read(int(length)))["code"]
                setup = re.sub(r"[\s-]", "", code.upper())
            except (ValueError, KeyError, AttributeError, TypeError):
                return self.send(400)
            if not re.fullmatch(r"[A-F0-9]{16}[0-9]{6}", setup):
                return self.send(400, b"Enter the full setup code shown in the quick tray.")
            status, credential = self.server.pair(setup)
            return self.send(status, cookie=credential)
        credential = self.browser_credential()
        if self.path == "/api/pause":
            if int(length) > 32:
                return self.send(413)
            try:
                paused = json.loads(self.rfile.read(int(length)))["paused"]
            except (ValueError, KeyError, TypeError):
                return self.send(400)
            if not isinstance(paused, bool):
                return self.send(400)
            return self.send(204 if self.server.pause_browser(credential, paused) else 401)
        if self.path not in ("/offer", "/answer", "/release"):
            return self.send(404)
        paused = self.server.browser_paused(credential)
        if paused is None:
            return self.send(401, b"Pair this browser in Sidepanel.")
        if paused and self.path != "/release":
            return self.send(409, b"Disconnected. Tap Connect to resume.")
        display = self.server.display()
        if not display:
            return self.send(503, b"Waiting for display.")
        body = self.rfile.read(int(length))
        upstream = http.client.HTTPConnection(self.server.address, 48080, timeout=5)
        try:
            upstream.request("POST", self.path, body, {"Authorization": "Bearer " + display[0],
                                                      "Content-Type": "application/json"})
            response = upstream.getresponse()
            data = response.read(MAX_BODY + 1)
            if len(data) > MAX_BODY:
                return self.send(502)
            self.send(response.status, data, "application/json" if self.path == "/offer" and response.status == 200 else "text/plain")
        except OSError:
            self.send(503, b"Waiting for display.")
        finally:
            upstream.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--address", default="192.168.240.1", type=ipaddress.IPv4Address)
    parser.add_argument("--port", type=int, default=48082)
    parser.add_argument("--init", action="store_true")
    options = parser.parse_args()
    os.umask(0o077)
    directory = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share")) / "sidepanel-web"
    directory.mkdir(parents=True, exist_ok=True)
    address = str(options.address)
    tls = certificates(directory, address)
    if options.init:
        print(directory / "Sidepanel-Web-CA.crt")
        return
    with WebServer(address, options.port, directory, Path(os.environ["XDG_RUNTIME_DIR"]), tls) as server:
        server.serve_forever()


if __name__ == "__main__":
    main()
