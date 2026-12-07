"""Exercise the persistent service through its real control and network endpoints."""

from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import tempfile
import time

from pairing import request


ADDRESS = "127.0.0.1"
SOCKET = Path(os.environ["XDG_RUNTIME_DIR"]) / "sidepanel-host.sock"


def control(action="status", **options):
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(8)
        client.connect(str(SOCKET))
        client.sendall(json.dumps({"action": action, **options}).encode() + b"\n")
        with client.makefile("rb") as response:
            return json.loads(response.readline(65536))


def until(check, timeout=6):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            result = check()
            if result:
                return result
        except (OSError, ValueError):
            pass
        time.sleep(0.15)
    raise AssertionError("Sidepanel did not reach the expected state")


def monitors():
    data = subprocess.check_output(["hyprctl", "-j", "monitors"])
    return {monitor["name"]: monitor for monitor in json.loads(data)}


def outputs():
    return monitors().keys()


def verify_placement(reference, output):
    name = reference["name"]
    assert control("reference", monitor=name)["ok"]

    def positions(position):
        frame = monitors()
        relative = frame[name]
        rotated = relative["transform"] % 2 == 1
        scale = relative["scale"]
        width = round(relative["height" if rotated else "width"] / scale)
        height = round(relative["width" if rotated else "height"] / scale)
        x, y = relative["x"], relative["y"]
        expected = {"left": (x - 1280, y), "right": (x + width, y),
                    "above": (x, y - 960), "below": (x, y + height)}[position]
        actual = (frame[output]["x"], frame[output]["y"])
        return actual, expected

    for position in ("left", "right", "above", "below"):
        assert control("placement", position=position)["ok"]

        def aligned():
            actual, expected = positions(position)
            return actual == expected

        try:
            until(aligned)
        except AssertionError as error:
            actual, expected = positions(position)
            raise AssertionError(f"{position}: expected {expected}, got {actual}") from error


@contextmanager
def running(config, *, recovering=False):
    assert recovering or not SOCKET.exists(), "Stop the existing Sidepanel host before starting this test"
    with subprocess.Popen(["./build/sidepanel", "--host"], env=os.environ | {
        "QT_QPA_PLATFORM": "offscreen", "XDG_CONFIG_HOME": str(config),
    }) as process:
        try:
            until(lambda: control().get("ok"))
            yield process
        finally:
            if process.poll() is None:
                process.terminate()
                assert process.wait(timeout=10) == 0


def verify_stale_compositor_socket():
    with tempfile.TemporaryDirectory(prefix="sidepanel-ipc-") as runtime:
        signature = "dead-compositor"
        directory = Path(runtime, "hypr", signature)
        directory.mkdir(parents=True)
        # An abruptly killed compositor leaves a pathname with no listener.
        with socket.socket(socket.AF_UNIX) as stale:
            stale.bind(str(directory / ".socket.sock"))
        subprocess.run(["./build/sidepanel", "--host"], env=os.environ | {
            "QT_QPA_PLATFORM": "offscreen",
            "XDG_RUNTIME_DIR": runtime,
            "XDG_CONFIG_HOME": str(Path(runtime, "config")),
            "HYPRLAND_INSTANCE_SIGNATURE": signature,
        }, check=True, timeout=8)
        assert not Path(runtime, "sidepanel-host.sock").exists()


def main():
    base = outputs()
    reference = next(monitor for monitor in monitors().values() if monitor["focused"])
    credential = secrets.token_hex(32)
    other = secrets.token_hex(32)
    with tempfile.TemporaryDirectory(prefix="sidepanel-host-test-") as config:
        with running(config):
            assert control()["state"] == "idle" and outputs() == base
            terminal = subprocess.run(
                ["./build/sidepanel", "--listen", ADDRESS], capture_output=True, text=True, timeout=8,
                env=os.environ | {"XDG_CONFIG_HOME": config},
            )
            assert terminal.returncode == 1 and not terminal.stdout
            assert "Stop the Sidepanel background host" in terminal.stderr, terminal.stderr
            assert control()["state"] == "idle" and outputs() == base
            discovery = json.loads(request(ADDRESS, "/discover")[1])
            fingerprint = discovery["id"]
            assert discovery["version"] == 2

            def post(path, token=credential, **payload):
                return request(ADDRESS, path, payload=payload, credential=token, fingerprint=fingerprint)

            assert post("/offer", other)[0] == 401 and outputs() == base
            status, body = post("/enrollment", other)
            denied = json.loads(body)
            assert status == 202 and control()["pending"] == denied
            assert control("deny", id=denied["id"])["ok"]
            assert post("/enrollment/claim", other, id=denied["id"])[0] == 403
            assert post("/enrollment")[0] == 429
            time.sleep(5)

            status, body = post("/enrollment", device="Test iPad")
            approval = json.loads(body)
            assert status == 202 and control()["pending"] == approval
            assert approval["code"].replace("-", "").lower() == fingerprint[:16]
            assert post("/enrollment", other)[0] == 409
            assert post("/enrollment/claim", id=approval["id"])[0] == 202
            assert not control("approve", id=denied["id"])["ok"]
            assert control("approve", id=approval["id"])["ok"]
            assert post("/enrollment/claim", other, id=approval["id"])[0] == 404
            assert post("/enrollment/claim", id=approval["id"])[0] == 204
            assert control()["pairedDevice"] == "Test iPad" and outputs() == base
            assert post("/enrollment/claim", id=approval["id"])[0] == 404

            assert control("hold", seconds=3)["ok"]
            assert post("/offer")[0] == 425
            until(lambda: control().get("url"))
            with ThreadPoolExecutor(max_workers=4) as pool:
                offers = list(pool.map(lambda _: post("/offer"), range(4)))
            assert sorted(status for status, _ in offers) == [200, 409, 409, 409]
            offer_id = next(json.loads(body)["id"] for status, body in offers if status == 200)
            assert len(outputs() - base) == 1
            assert post("/offer")[0] == 409
            verify_placement(reference, next(iter(outputs() - base)))
            snapshot = control()
            assert snapshot["url"] not in snapshot["diagnostics"]
            assert snapshot["code"] not in snapshot["diagnostics"]
            assert post("/release", other, id=offer_id)[0] == 401
            assert post("/release", id=offer_id)[0] == 204
            held = outputs()
            status, offer = post("/offer")
            assert status == 200 and outputs() == held
            assert post("/release", id=json.loads(offer)["id"])[0] == 204
            until(lambda: outputs() == base)
            assert control()["state"] == "idle"
            assert control("stop")["ok"]
            assert post("/offer")[0] == 403 and outputs() == base

        with running(config) as process:
            assert control()["pairedDevice"] == "Test iPad" and not control()["remote"]
            assert post("/offer")[0] == 403
            assert control("remote", enabled=True)["ok"]
            assert post("/offer")[0] == 425
            until(lambda: control().get("url"))
            assert post("/offer")[0] == 200
            process.kill()
            process.wait(timeout=5)
            assert len(outputs() - base) == 1

        with running(config, recovering=True):
            assert outputs() == base and control()["paired"]
            assert post("/offer")[0] == 425
            until(lambda: control().get("url"))
            assert post("/offer")[0] == 200
            assert control("revoke")["ok"]
            assert post("/offer")[0] == 401 and outputs() == base
            assert control("start", address=ADDRESS, touch=False)["ok"]
            assert len(outputs() - base) == 1
            pin = control()["code"].rsplit("-", 1)[1]
            payload = {"pin": pin, "credential": credential}
            assert request(ADDRESS, "/pair", payload=payload, fingerprint=fingerprint)[0] == 204
            status, body = post("/offer")
            assert status == 200
            offer = json.loads(body)
            assert "H264/90000" in offer["sdp"]
            assert post("/release", id=offer["id"])[0] == 204
    assert outputs() == base and not SOCKET.exists()
    verify_stale_compositor_socket()
    print("Verified discovery, desktop approval, legacy PIN pairing, layout, single viewer ownership, display hold, restart, revocation, and shutdown.")


if __name__ == "__main__":
    main()
