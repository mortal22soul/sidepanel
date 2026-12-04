#!/usr/bin/env python3
"""Run the bar's Sidepanel session independently of the shell's lifetime."""

import argparse
import base64
import fcntl
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


UNIT = "sidepanel-bar.service"
LINK = re.compile(rb"http://(?:[0-9]{1,3}\.){3}[0-9]{1,3}:48080/#[0-9a-f]{64}")
SETUP_CODE = re.compile(rb"Setup code: ((?:[0-9A-F]{4}-){4}[0-9]{6})")


def run(*command, data=None, timeout=4):
    return subprocess.run(command, input=data, capture_output=True, check=True, timeout=timeout).stdout


def networks():
    choices = []
    interfaces = json.loads(run("ip", "-j", "-4", "address", "show", "up"))
    for interface in interfaces:
        flags = interface["flags"]
        name = interface["ifname"]
        if "LOOPBACK" in flags or "LOWER_UP" not in flags or not re.fullmatch(r"[\w.-]{1,15}", name):
            continue
        sysfs = Path("/sys/class/net", name)
        device = (sysfs / "device").resolve()
        wireless = (sysfs / "wireless").is_dir() or (sysfs / "phy80211").exists()
        usb = not wireless and any(re.fullmatch(r"usb\d+", part) for part in device.parts)
        for address in interface["addr_info"]:
            choices.append({"address": address["local"], "name": name, "usb": usb})
    return sorted(choices, key=lambda choice: (not choice["usb"], choice["name"]))[:32]


def pairing_link(path):
    try:
        with path.open("rb") as link_file:
            value = link_file.readline(128).strip()
    except FileNotFoundError:
        return None
    return value if LINK.fullmatch(value) else None


def pairing_code(path):
    try:
        with path.open("rb") as link_file:
            link_file.readline(128)
            code = SETUP_CODE.fullmatch(link_file.readline(128).strip())
    except FileNotFoundError:
        return ""
    return code[1].decode("ascii") if code else ""


def session_state(path):
    state = run("systemctl", "--user", "show", UNIT, "--property=ActiveState", "--value").strip()
    if state in (b"active", b"activating"):
        link = pairing_link(path)
        return ("active", link) if link else ("starting", None)
    if state == b"deactivating":
        return "starting", None
    if run("ss", "-H", "-ltn", "sport = :48080"):
        return "external", None
    return ("failed" if path.exists() else "idle"), None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("status", "remember-opened", "start", "stop", "copy"))
    parser.add_argument("--address")
    parser.add_argument("--touch", action="store_true")
    parser.add_argument("--qr", action="store_true")
    args = parser.parse_args()

    directory = Path(os.environ["XDG_RUNTIME_DIR"]) / "sidepanel-bar"
    directory.mkdir(mode=0o700, exist_ok=True)
    path = directory / "pairing"
    # The user's runtime directory can outlive Hyprland when linger is enabled.
    opened = directory / "opened"
    instance = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")
    # Serialize actions from popovers on different monitors.
    with (directory / "lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if args.action == "remember-opened":
            if not instance:
                return 1
            opened.write_text(instance, encoding="utf-8")
            return 0
        state, link = session_state(path)
        if args.action == "status":
            qr = ""
            if link and args.qr:
                qr = base64.b64encode(run("qrencode", "-s", "5", "-o", "-", data=link)).decode("ascii")
            seen = bool(instance) and opened.exists() and opened.read_text(encoding="utf-8") == instance
            print(json.dumps({"state": state, "networks": networks(), "qr": qr, "opened": seen,
                              "code": pairing_code(path) if link and args.qr else ""}))
        elif args.action == "start":
            app = shutil.which("sidepanel")
            if not app or state not in ("idle", "failed") or args.address not in {choice["address"] for choice in networks()}:
                return 1
            path.unlink(missing_ok=True)
            command = [
                "systemd-run", "--user", "--quiet", "--collect", f"--unit={UNIT}",
                "--property=Type=exec", "--property=UMask=0077", "--property=TimeoutStopSec=8s",
                f"--property=StandardOutput=truncate:{path}", "--setenv=QT_QPA_PLATFORM=offscreen",
            ]
            for name in ("WAYLAND_DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE"):
                if os.environ.get(name):
                    command.append(f"--setenv={name}={os.environ[name]}")
            command += [app, "--listen", args.address]
            if args.touch:
                command.append("--touch")
            run(*command)
        elif args.action == "stop":
            if state in ("active", "starting"):
                run("systemctl", "--user", "stop", UNIT, timeout=10)
                path.unlink(missing_ok=True)
        elif link:
            subprocess.run(["wl-copy"], input=link, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, check=True, timeout=4)
        else:
            return 1
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, KeyError, ValueError, subprocess.SubprocessError):
        # Do not log subprocess output, which may contain the pairing link.
        raise SystemExit(1)
