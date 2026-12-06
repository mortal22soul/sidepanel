"""Verify that a paired viewer can switch interfaces after the active address disappears."""

import json
from pathlib import Path
import secrets
import subprocess
import tempfile
import time

from host import control, outputs, running, until
from pairing import request


FIRST = "10.77.77.1"
SECOND = "10.88.88.1"


def ip(*args):
    subprocess.run(["ip", *args], check=True)


def main():
    interfaces = json.loads(subprocess.check_output(["ip", "-j", "link", "show"]))
    assert [interface["ifname"] for interface in interfaces] == ["lo"], (
        "Run this test in a fresh network namespace as described in the README"
    )
    ip("link", "set", "lo", "up")
    ip("link", "add", "sidepanel0", "type", "veth", "peer", "name", "sidepanel1")
    ip("link", "set", "sidepanel0", "up")
    ip("link", "set", "sidepanel1", "up")
    ip("address", "add", f"{FIRST}/24", "dev", "sidepanel0")
    ip("address", "add", f"{SECOND}/24", "dev", "sidepanel1")

    base = outputs()
    credential = secrets.token_hex(32)
    with tempfile.TemporaryDirectory(prefix="sidepanel-handoff-") as config, running(Path(config)):
        fingerprint = json.loads(request(FIRST, "/discover")[1])["id"]

        def post(address, path="/offer", **payload):
            return request(address, path, payload=payload, credential=credential, fingerprint=fingerprint)

        status, body = post(FIRST, "/enrollment", device="Test iPad")
        assert status == 202
        enrollment = json.loads(body)["id"]
        assert control("approve", id=enrollment)["ok"]
        assert post(FIRST, "/enrollment/claim", id=enrollment)[0] == 204

        assert post(FIRST)[0] == 425
        until(lambda: control().get("url", "").startswith(f"http://{FIRST}:"))
        assert post(FIRST)[0] == 200
        held = outputs()
        assert len(held - base) == 1
        assert post(SECOND)[0] == 409

        # The old offer remains unreleased when its address disappears.
        ip("address", "del", f"{FIRST}/24", "dev", "sidepanel0")
        deadline = time.monotonic() + 6
        while (status := post(SECOND)[0]) == 409 and time.monotonic() < deadline:
            time.sleep(0.1)
        assert status == 425, f"Alternate interface returned HTTP {status} after address loss"
        until(lambda: control().get("url", "").startswith(f"http://{SECOND}:"))
        status, body = post(SECOND)
        assert status == 200 and outputs() == held
        offer = json.loads(body)
        candidates = (line.split() for line in offer["sdp"].splitlines() if line.startswith("a=candidate:"))
        assert any(candidate[4] == SECOND for candidate in candidates)
        assert post(SECOND, "/release", id=offer["id"])[0] == 204

    assert outputs() == base
    print("Verified interface handoff after address loss with the same display.")


if __name__ == "__main__":
    main()
