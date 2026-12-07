# Sidepanel

![Sidepanel pairing window](docs/pairing.png)

Sidepanel turns an iPad into a second display for Omarchy. The host creates a 1280 × 960 Hyprland output and sends H.264 video over WebRTC. It supports the native iPad app, a Safari session link, and a USB Home Screen app.

## Connect an iPad

1. Open Sidepanel once from the Omarchy launcher or run `./build/sidepanel`. It starts a background host for the current Hyprland login. Closing the window leaves the host ready.
2. On the iPad, open the [native viewer](https://github.com/mortal22soul/sidepanel-ipad), grant Local Network access, and choose **Pair**. Compare the host ID and request reference on both devices and approve in the desktop window or quick tray.
3. On later visits, the paired iPad can start a display automatically. You can disable automatic connection on the iPad or pause viewer starts on the host.
4. Hold the iPad in landscape, then drag a desktop window onto it. Select **iPad position** and **Reference display** on Omarchy to place it beside a particular monitor. Explicit reference placement works with fixed monitor layouts. If Hyprland repositions an automatic reference, Sidepanel falls back to compositor-managed placement. Enable **Allow iPad touch** before starting a display if you want taps, drags, and two-finger vertical scroll.

The desktop window or quick tray can still start a display manually. Select the network interface, choose **Start display**, and open the session's QR link in Safari, then tap **Connect** and **Full screen**. The QR flow also works with the terminal command. It uses local HTTP signaling with a temporary bearer token. WebRTC encrypts the media.

The older native iPad viewer uses the **Browser and legacy app setup code** from an active display. Start the display on Omarchy before pairing or reconnecting with that viewer.

The host supports one viewer at a time. **Stop display** removes the output and pauses viewer-initiated starts. Re-enable **Allow paired iPad to start the display** to resume them. A display started by a viewer remains attached for the configurable reconnect hold after the peer is released. Manual displays stay available until stopped.

The desktop service listens on all host IPv4 interfaces for TCP 48080 (address probing and legacy browser sessions) and TCP 48081 (native TLS signaling). WebRTC uses UDP 48080 on the interface selected for the display. Scope firewall rules to the trusted interfaces and devices. Bonjour discovery uses Avahi and multicast DNS. Use the host's local IP or resolvable hostname in the iPad app if discovery is unavailable.

If the host appears but **Pair** times out, check TCP 48081 first. A working Safari session only exercises TCP and UDP 48080. On an Omarchy host with UFW logging enabled, `journalctl -k --grep 'UFW BLOCK.*DPT=4808[01]'` shows blocked Sidepanel traffic. If direct IP access also fails and neither port shows traffic reaching the host, check for guest Wi-Fi or client isolation. Devices can have internet access on the same Wi-Fi while the access point blocks traffic between them.

### Wired connections

For a Wi-Fi-only Lightning iPad, a data cable can carry a private USB Ethernet link. The Linux host needs a version of [usbmuxd](https://github.com/libimobiledevice/usbmuxd) that supports `USBMUXD_DEFAULT_DEVICE_MODE=3`, the `cdc_ncm` kernel driver, and IPv4 addressing on the iPad’s USB Ethernet interface. The iPad requests its address over DHCP. On hosts that expose two Apple NCM interfaces, use the primary one for network traffic. You can give the iPad a local DHCP lease without advertising an internet gateway. [USB networking protocol and Linux driver details](https://www.synacktiv.com/en/publications/ios-a-journey-in-the-usb-networking-stack.html)

Use `192.168.240.1/24` on the host for automatic USB probing and the default Home Screen origin. Check that the iPad appears on USB, Linux exposes a separate Ethernet interface with an IPv4 address, and the iPad obtains a DHCP lease. A detected iPad with no USB interface points to cable trust, device mode or the CDC NCM driver. A link with IPv4 on the host and no iPad lease points to DHCP or interface selection. Turn off iPad Wi-Fi and use **Copy diagnostics** on the host after connecting to confirm the media route is USB Ethernet.

On Omarchy, check which `usbmuxd` build you have. The tested repository package `1.1.1-4` does not recognize `USBMUXD_DEFAULT_DEVICE_MODE`. An upstream build with mode support can run for the current session using a private socket. Start it as your own user if your session already has access to the iPad USB device. Use a trusted, unlocked iPad and unplug and reconnect the cable if it has not re-enumerated.

```sh
mux_run=$(mktemp -d "$XDG_RUNTIME_DIR/sidepanel-usb.XXXXXX")
USBMUXD_DEFAULT_DEVICE_MODE=3 usbmuxd \
  -C "$mux_run" -S "$mux_run/usbmuxd.sock" -P NONE
```

In a second terminal, find the `cdc_ncm` interface whose `device/bInterfaceNumber` is `02` under `/sys/class/net`. If you want a temporary DHCP-enabled setup using NetworkManager, substitute that interface for `USB_INTERFACE` below. Shared mode also shares the host's internet connection with the connected iPad. Use a dedicated local DHCP server without a router option if you want a display-only link.

```sh
nmcli connection add save no type ethernet ifname USB_INTERFACE \
  con-name sidepanel-usb connection.autoconnect no \
  ipv4.method shared ipv4.addresses 192.168.240.1/24 ipv6.method disabled
nmcli connection up id sidepanel-usb
```

Verify the iPad has a lease, then disable Wi-Fi on the iPad and connect. If discovery works over Wi-Fi but USB probing times out, check that the USB firewall rules allow the iPad's current DHCP address. Linux can reach the iPad over USB while the firewall still blocks connections initiated by the iPad. To undo the temporary setup, run `nmcli connection delete id sidepanel-usb` and stop the foreground daemon. Export `USBMUXD_SOCKET_ADDRESS="UNIX:$mux_run/usbmuxd.sock"` if using libimobiledevice tools with that private daemon.

A powered Apple Lightning to USB 3 Camera Adapter plus a supported USB Ethernet adapter can also connect the iPad to a wired network. [Apple’s compatible adapters](https://support.apple.com/en-us/111811)

## Build and install

Use a Hyprland session with Lua monitor rules and the Wayland image-copy-capture protocol. Development used Hyprland 0.56.2 on Omarchy.

```sh
omarchy pkg add base-devel qt6-declarative qt6-wayland wayland-protocols ffmpeg libdatachannel libmicrohttpd qrencode openssl avahi
./bin/build
./build/sidepanel
```

Run `./bin/install` to build and install the Arch package. An alternative for terminal use is `./build/sidepanel --listen <local-ipv4>`. Add `--touch` to allow the paired viewer to send touch input. It prints a temporary pairing URL and removes the monitor on Ctrl+C.

### Omarchy bar

With Sidepanel installed, copy the optional widget to your Omarchy plugins and put it in the quick tray:

```sh
mkdir -p ~/.config/omarchy/plugins
cp -r /usr/share/sidepanel/contrib/omarchy/local.sidepanel ~/.config/omarchy/plugins/
omarchy plugin enable local.sidepanel --section tray
```

Open Sidepanel from the app menu once per Hyprland session to reveal its cast icon in the quick tray. Use it to approve pairing, control viewer starts, stop the display, or copy the Safari link. The desktop window has placement, reconnect hold, revocation and diagnostics controls. If you already installed the widget, refresh it from the new package or repository before using the new host. The widget uses Python 3, `qrencode`, and `wl-copy`.

### Host startup and trust

The launcher starts `sidepanel-host.service` through the systemd user manager and passes the current compositor environment. The service restarts after failure and exits after the Hyprland session ends. To start it at login, copy `/usr/share/sidepanel/sidepanel-autostart.desktop` to your XDG autostart directory or run `sidepanel --ensure-host` from your existing Hyprland session startup. The quick tray icon still appears after opening the window.

Use **Revoke iPad** in the desktop window to remove the native iPad credential. Host identity and trust persist across restarts and upgrades. Resetting or replacing the host certificate clears its previous native approval. The first start after upgrading from a build without a recorded fingerprint keeps the current approval and records the identity, so existing pairings survive that upgrade. After the identity is recorded, replacing or deleting the certificate requires the iPad to pair again. Keychain data can survive reinstalling the iPad app. Use **Forget paired computer** on the iPad for a fresh enrollment.

`sidepanel --listen <local-ipv4>` remains a standalone session for terminal users. It requires the host ports to be free. Use `systemctl --user stop sidepanel-host.service` before opening a standalone session if the background host is running.

### Sidepanel Home Screen app over USB

1. Run the Home Screen installer on the host: `/usr/share/sidepanel/bin/install-web` from an installed package, or `./bin/install-web` from a source checkout. It starts a user service for `https://192.168.240.1:48082/` and puts `Sidepanel-Web-CA.mobileconfig` in Downloads. If needed, allow TCP 48082 from the iPad on the USB interface.
2. Transfer the profile to the iPad and open it. Install it in **Settings → General → VPN & Device Management**, then enable trust for **Sidepanel Local Web CA** under **Settings → General → About → Certificate Trust Settings**. [Apple certificate instructions](https://support.apple.com/102390)
3. Open `https://192.168.240.1:48082/` in Safari. Use **Share → Add to Home Screen**, with **Open as Web App** enabled if offered. Open the Home Screen icon.
4. Start a display with **USB Ethernet** from the Sidepanel quick tray. Enter its current setup code once in the web app. Later launches reuse that pairing and wait for the USB display automatically.

The web server stays up between display sessions. It uses the host's display session at the default USB address and keeps a separate pairing from the native iPad app. The gateway binds only to `192.168.240.1`, so the Home Screen app is not reachable over Wi-Fi; that is tracked as P1-01 in the [acceptance checklist](docs/spacedesk-parity-checklist.md). Pairing a new browser replaces the last browser pairing. To revoke access, remove `browser` from `$XDG_DATA_HOME/sidepanel-web` or `~/.local/share/sidepanel-web`. Rerun the installer to update the app or renew the HTTPS certificate. Keep the CA private key on the host.

| Key | Action |
| --- | --- |
| Space | Start or stop the display |
| Q | Quit Sidepanel |
| ? | Show keyboard shortcuts |

## GitHub releases

Download the x86_64 Arch package from [Sidepanel releases](https://github.com/mortal22soul/sidepanel/releases) and install it with `sudo pacman -U ./sidepanel-0.2.0-1-x86_64.pkg.tar.zst`, substituting the actual downloaded filename.

To publish a host release, update `pkgver` in [PKGBUILD](pkgbuild/PKGBUILD) and the application version in [main.cpp](src/main.cpp); increment `pkgrel` when only packaging files change. Once the changes are in `main`, create an annotated tag on that commit and push it:

```sh
git tag -a v0.2.0 -m "Sidepanel 0.2.0"
git push origin v0.2.0
```

The [release workflow](.github/workflows/release.yml) runs on `v*` tags. It checks both versions, builds the package in an x86_64 Arch container, and publishes it to GitHub. The iPad viewer has its own release process.

## Verify locally

Run `./bin/test` from a Hyprland session with Chromium and Node.js 22 or later installed. The test adds a temporary virtual output, checks that unauthenticated pairing requests are rejected, decodes video on the initial connection and after reconnecting, enters and leaves full screen, and verifies that the output is removed on exit. Run `./bin/test --touch` to include full-screen touch input. To test a specific network interface on the host, pass its IPv4 address to `./bin/test`.

Run `./bin/test --pwa` to exercise the HTTPS gateway and browser credential across two connections in Chromium.

With no Sidepanel host running, run `python3 tests/pairing.py <local-ipv4>` for legacy native enrollment and host identity changes. Run `python3 tests/host.py` for idle discovery, desktop approval and denial, authorization across restarts, busy handling, reconnect hold and revocation.

Run `unshare -Urn python3 tests/handoff.py` from a Hyprland test session with no Sidepanel host running. With user and network namespaces enabled, it removes the active address from a virtual interface and verifies that the viewer can request an offer on a second interface while keeping the same display.

For physical acceptance, record the host version, iPadOS version, selected route and first-frame timing. Run ten launches per transport after one approval, including host logout, iPad restart, cable reseat and Wi-Fi loss. Turn Wi-Fi off for the Lightning runs. Proposed P0 target is a 95th-percentile first frame under five seconds from opening the paired viewer.

See the [P0 acceptance checklist](docs/spacedesk-parity-checklist.md) for device test results and the remaining manual checks.
