"""Verify legacy native enrollment, reconnect, and host identity changes."""

from contextlib import contextmanager
import hashlib
import http.client
import json
import os
from pathlib import Path
import secrets
import ssl
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlsplit


@contextmanager
def running_host(address, config):
    output = config / "output"
    with output.open("wb") as log, subprocess.Popen(
        ["./build/sidepanel", "--listen", address, "--touch"],
        env=os.environ | {"XDG_CONFIG_HOME": str(config)}, stdout=log,
    ) as process:
        try:
            for _ in range(50):
                lines = output.read_text().splitlines()
                if len(lines) == 2 and lines[1].startswith("Setup code: "):
                    yield lines[0], lines[1].removeprefix("Setup code: ")
                    return
                if process.poll() is not None:
                    break
                time.sleep(0.1)
            raise AssertionError("The host did not start native pairing")
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=8)


def request(address, path, *, payload=None, credential=None, fingerprint=None):
    if fingerprint:
        # Pin the certificate before sending any credentials, as the iPad app does.
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE
        connection = http.client.HTTPSConnection(address, 48081, timeout=5, context=context)
    else:
        connection = http.client.HTTPConnection(address, 48080, timeout=5)
    try:
        if fingerprint:
            connection.connect()
            certificate = connection.sock.getpeercert(binary_form=True)
            assert hashlib.sha256(certificate).hexdigest() == fingerprint
        headers = {"Authorization": f"Bearer {credential}"} if credential else {}
        connection.request("GET" if payload is None else "POST", path,
                           None if payload is None else json.dumps(payload), headers)
        response = connection.getresponse()
        return response.status, response.read()
    finally:
        connection.close()


def main(address):
    with tempfile.TemporaryDirectory(prefix="sidepanel-pairing-") as directory:
        config = Path(directory)
        credential = secrets.token_hex(32)
        with running_host(address, config) as (link, code):
            status, body = request(address, "/discover")
            assert status == 200
            assert json.loads(body)["version"] == 1
            fingerprint = json.loads(body)["id"]
            assert code.replace("-", "").lower().startswith(fingerprint[:16])
            pin = code.rsplit("-", 1)[1]
            assert request(address, "/offer", payload={}, fingerprint=fingerprint)[0] == 401
            wrong_pin = "000000" if pin != "000000" else "111111"
            invalid = {"pin": wrong_pin, "credential": credential}
            assert request(address, "/pair", payload=invalid, fingerprint=fingerprint)[0] == 401
            payload = {"pin": pin, "credential": credential}
            assert request(address, "/pair", payload=payload, fingerprint=fingerprint)[0] == 204
            assert request(address, "/offer", payload={}, credential=credential)[0] == 401
            assert request(address, "/offer", payload={}, credential=urlsplit(link).fragment)[0] == 200
            status, offer = request(address, "/offer", payload={}, credential=credential, fingerprint=fingerprint)
            assert status == 200 and "H264/90000" in json.loads(offer)["sdp"]

        identity = next(config.rglob("identity.pem"))
        original_identity = identity.read_bytes()
        identity.with_name("identity-fingerprint").unlink(missing_ok=True)  # An upgrade from an older host.
        with running_host(address, config):
            assert json.loads(request(address, "/discover")[1])["id"] == fingerprint
            assert request(address, "/offer", payload={}, credential=credential, fingerprint=fingerprint)[0] == 200

        identity.unlink()
        with running_host(address, config) as (_, code):
            replacement = json.loads(request(address, "/discover")[1])["id"]
            assert replacement != fingerprint
            status, _ = request(address, "/offer", payload={}, credential=credential, fingerprint=replacement)
            assert status == 401, f"The previous pairing still works after identity reset (HTTP {status})"
            payload = {"pin": code.rsplit("-", 1)[1], "credential": credential}
            assert request(address, "/pair", payload=payload, fingerprint=replacement)[0] == 204
            assert request(address, "/offer", payload={}, credential=credential, fingerprint=replacement)[0] == 200

        identity.write_bytes(original_identity)
        with running_host(address, config):
            assert json.loads(request(address, "/discover")[1])["id"] == fingerprint
            status, _ = request(address, "/offer", payload={}, credential=credential, fingerprint=fingerprint)
            assert status == 401, f"The previous pairing still works after certificate replacement (HTTP {status})"

    print("Verified native enrollment, legacy signaling, reconnect across an upgrade, and reapproval after identity changes.")


if __name__ == "__main__":
    main(sys.argv[1])
