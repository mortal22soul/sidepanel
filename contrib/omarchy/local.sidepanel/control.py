#!/usr/bin/env python3
"""Send quick tray actions to the Sidepanel host over its local socket."""

import argparse
import base64
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess


def host(runtime, action, **options):
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(8 if action != "status" else 0.3)
        client.connect(str(runtime / "sidepanel-host.sock"))
        client.sendall(json.dumps({"action": action, **options}).encode() + b"\n")
        with client.makefile("rb") as response:
            return json.loads(response.readline(65536))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("status", "remember-opened", "start", "stop", "copy",
                                          "approve", "deny", "revoke", "remote", "touch"))
    parser.add_argument("--address")
    parser.add_argument("--touch", action="store_true")
    parser.add_argument("--enable", action="store_true")
    parser.add_argument("--request")
    parser.add_argument("--qr", action="store_true")
    args = parser.parse_args()
    runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    directory = runtime / "sidepanel-bar"
    directory.mkdir(mode=0o700, exist_ok=True)
    opened = directory / "opened"
    instance = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")

    if args.action == "remember-opened":
        if not instance:
            return 1
        opened.write_text(instance, encoding="utf-8")
        app = shutil.which("sidepanel")
        return subprocess.run([app, "--ensure-host"], timeout=4).returncode if app else 1

    if args.action == "status":
        try:
            snapshot = host(runtime, "status")
        except (OSError, ValueError):
            snapshot = {"state": "unavailable"}
        snapshot["opened"] = bool(instance) and opened.exists() and opened.read_text(encoding="utf-8") == instance
        link = snapshot.pop("url", "")
        snapshot["qr"] = ""
        if link and args.qr:
            png = subprocess.run(["qrencode", "-s", "5", "-o", "-"], input=link.encode(),
                                 capture_output=True, timeout=4, check=True).stdout
            snapshot["qr"] = base64.b64encode(png).decode("ascii")
        if not args.qr:
            snapshot.pop("code", None)
            snapshot.pop("pending", None)
        print(json.dumps(snapshot))
        return 0
    if args.action == "copy":
        link = host(runtime, "status").get("url")
        if not link:
            return 1
        return subprocess.run(["wl-copy"], input=link.encode(), timeout=4).returncode
    return 0 if host(runtime, args.action, address=args.address, touch=args.touch,
                     enabled=args.enable, id=args.request).get("ok") else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, KeyError, ValueError, subprocess.SubprocessError):
        raise SystemExit(1)
