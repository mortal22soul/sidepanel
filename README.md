# Sidepanel

![Sidepanel pairing window](docs/pairing.png)

Sidepanel turns an iPad into a second display for Omarchy. It creates a 1280 × 960 Hyprland output and sends it to Safari as H.264 video over WebRTC. The iPad joins from a QR code. You can use the computer’s mouse and keyboard or opt in to touch input from the iPad.

## Start a display

1. Run `./build/sidepanel` from this directory, or open **Sidepanel** from the Omarchy launcher after installing the package.
2. Choose the network interface your iPad can reach. To control the display from the iPad, check **Allow iPad touch**, then select **Start display**.
3. Scan the QR code in the iPad Camera app, open the link in Safari, and tap **Connect**.
4. Hold the iPad in landscape and tap **Full screen** in the viewer. The 4:3 stream fills a 4:3 display, including the iPad (9th generation).
5. Use **iPad position** to place the virtual display on the left, right, above, or below your desktop. You can change it while connected, and Sidepanel remembers it for the next session.
6. Drag a window past that edge onto the iPad. Select **Stop display** to remove the virtual monitor.

This version supports one viewer at a time on a trusted local network. WebRTC encrypts the video. The temporary pairing link and signaling use local HTTP. Keep the pairing link private while the display is active. With touch enabled, one finger taps and drags and two fingers scroll vertically. Touch events travel over the paired WebRTC connection. Keep using the computer’s keyboard for typing.

Sidepanel listens on TCP 48080 for the pairing page and UDP 48080 for video. If your firewall blocks inbound connections, allow both ports from the iPad’s local IP address to the desktop’s selected interface.

### Wired connections

For a Wi-Fi-only Lightning iPad, a data cable can carry a private USB Ethernet link. The Linux host needs a version of [usbmuxd](https://github.com/libimobiledevice/usbmuxd) that supports `USBMUXD_DEFAULT_DEVICE_MODE=3`, the `cdc_ncm` kernel driver, and IPv4 addressing on the iPad’s USB Ethernet interface. The iPad requests its address over DHCP. On hosts that expose two Apple NCM interfaces, use the primary one for network traffic. You can give the iPad a local DHCP lease without advertising an internet gateway. [USB networking protocol and Linux driver details](https://www.synacktiv.com/en/publications/ios-a-journey-in-the-usb-networking-stack.html)

Once the USB link is up, refresh Sidepanel’s interface list, select **USB Ethernet**, start the display, and open the new QR link on the iPad. As with Wi-Fi, the firewall must allow TCP and UDP 48080 from the iPad’s address on that interface.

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
cp -r contrib/omarchy/local.sidepanel ~/.config/omarchy/plugins/
omarchy plugin enable local.sidepanel --section tray
```

Open Sidepanel from the app menu once per Hyprland session to reveal its cast icon in the quick tray. Click it to choose a network, start or stop the display, and scan or copy the pairing link. The display stays active when you close the popover. Use **Open app** for the desktop window and display placement settings. The widget uses Python 3, systemd user services, `ip`, `ss`, `qrencode`, and `wl-copy`.

### Connect the native iPad app

Start the display and open Sidepanel on the iPad. The iPad finds the active session using Bonjour or the default USB address `192.168.240.1`. On the first connection, choose **Pair** and enter the setup code from the desktop window or quick tray. After pairing, opening the iPad app connects to that computer whenever it has an active session.

Native signaling uses TLS on TCP `48081`. Avahi must run on the host for Bonjour discovery. A new pairing replaces the previous iPad credential. To revoke pairing on the host, remove the `viewer` file from the host's Sidepanel `pairing` configuration directory and restart the display. The QR code and TCP `48080` client remain available for Safari.

### Sidepanel Home Screen app over USB

1. Run `./bin/install-web` on the host. It starts a user service for `https://192.168.240.1:48082/` and puts `Sidepanel-Web-CA.mobileconfig` in Downloads. If needed, allow TCP 48082 from the iPad on the USB interface.
2. Transfer the profile to the iPad and open it. Install it in **Settings → General → VPN & Device Management**, then enable trust for **Sidepanel Local Web CA** under **Settings → General → About → Certificate Trust Settings**. [Apple certificate instructions](https://support.apple.com/102390)
3. Open `https://192.168.240.1:48082/` in Safari. Use **Share → Add to Home Screen**, with **Open as Web App** enabled if offered. Open the Home Screen icon.
4. Start a display with **USB Ethernet** from the Sidepanel quick tray. Enter its current setup code once in the web app. Later launches reuse that pairing and wait for the USB display automatically.

The web server stays up between display sessions. It uses the quick tray's display session at the default USB address and keeps a separate pairing from the native iPad app. Pairing a new browser replaces the last browser pairing. To revoke access, remove `browser` from `$XDG_DATA_HOME/sidepanel-web` or `~/.local/share/sidepanel-web`. Rerun `./bin/install-web` to update the app or renew the HTTPS certificate. Keep the CA private key on the host.

| Key | Action |
| --- | --- |
| Space | Start or stop the display |
| Q | Quit Sidepanel |
| ? | Show keyboard shortcuts |

## Verify locally

Run `./bin/test` from a Hyprland session with Chromium and Node.js 22 or later installed. The test adds a temporary virtual output, checks that unauthenticated pairing requests are rejected, decodes video on the initial connection and after reconnecting, enters and leaves full screen, and verifies that the output is removed on exit. Run `./bin/test --touch` to include full-screen touch input. To test a specific network interface on the host, pass its IPv4 address to `./bin/test`.

Run `python3 tests/pairing.py <local-ipv4>` after building to check native iPad enrollment and authorization across two host sessions.
