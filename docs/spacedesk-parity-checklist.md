# Sidepanel checklist for spacedesk-style operation

**Target experience.** Open the Sidepanel app on a Wi-Fi-only ninth-generation iPad, discover the Omarchy host, approve the iPad once, and get a full-screen extended desktop over Wi-Fi or Lightning. Reopen the app on a later day and reconnect without scanning a QR code or typing another code. Keep the browser viewer as an additional way to connect.

This checklist uses the [spacedesk study](spacedesk-study.md) as the behavioral reference. The implementation uses Sidepanel's Hyprland, WebRTC, and native iPad stack. P0 is the daily-use release. P1 brings broader feature parity. P2 covers distribution and advanced use. A checkbox counts as complete once its pass criterion has been verified on the relevant client. Numerical targets below are proposed Sidepanel targets.

## Starting point before P0

- **Omarchy host** creates one 1280 × 960 Hyprland output, captures it and streams H.264 over WebRTC. Desktop and quick tray controls can start and stop a session. The desktop window supports saved edge placement. The tray appears after Sidepanel has opened in the current Hyprland session. [Host README](../README.md)
- **Native iPad viewer** discovers active hosts via Bonjour, also probes USB and the saved host address, and uses an enrollment code and a Keychain credential. A previously paired iPad can connect when the display is active. Its QR and link flow supports older hosts. [iPad viewer README](https://github.com/mortal22soul/sidepanel-ipad/blob/main/README.md)
- **Viewer and input** include landscape full-screen video and optional touch for taps, dragging and vertical scrolling. The host supports one active viewer. [Host stream and touch documentation](../README.md)
- **Browser viewer** has a session QR link. The in-progress PWA has a separate pairing credential and a fixed USB HTTPS origin. Verify what is actually installed before comparing it with the working tree. [PWA gateway](../web/server.py), [installer](../bin/install-web)

## P0 | Connection without a QR code

- [x] **P0-01 · Keep a host service discoverable while idle.** Start it in the logged-in graphical session when Sidepanel opens, with optional start at login. Closing the window leaves it ready. A paired iPad can request a display while no virtual monitor exists.
- [x] **P0-02 · Preserve the quick tray workflow.** Opening Sidepanel makes its icon available inside the quick tray. The desktop window, quick tray and iPad show the same session state and can recover after the host service restarts.
- [x] **P0-03 · Discover and identify the host.** Publish a stable host identity, service version and reachable addresses through Bonjour. The native picker shows a single entry when the same host is reachable by both USB and Wi-Fi and updates after a host address change.
- [x] **P0-04 · Provide manual fallback.** Add the host by its IP or hostname when discovery is unavailable. The app distinguishes denied Local Network permission, failed discovery, unreachable service and a host awaiting approval.
- [x] **P0-05 · Replace manual long-code entry for native enrollment.** Use explicit approval tied to an identity the user can verify on both devices, such as a matching short confirmation value. The desktop has Accept and Deny controls in the tray. An approval for a different or expired attempt grants no access.
- [x] **P0-06 · Persist trust securely.** Store the verified host identity and viewer credential in Keychain and persist host-side authorization across restarts. After pairing, a user can reopen the app and start or connect automatically according to the saved preference.
- [x] **P0-07 · Manage paired devices.** Show the trusted iPad and allow revocation from the host UI. A revoked device loses active access and must enroll again. A host certificate or identity change forces a new verification. Document the effect of app reinstall and host identity reset.
- [x] **P0-08 · Protect session creation.** Authenticate before creating a display or enabling input. Require encrypted signaling for the new flow, enforce bounded pending enrollment and attempt limits, and keep credentials out of logs. Failed, denied or expired requests leave no display or input state behind.
- [ ] **P0-09 · Preserve the current entry points.** Verify the app window, quick tray, terminal CLI, legacy Safari link and old native client against the compatibility policy. Existing pairings survive supported upgrades or receive a clear migration prompt.

## P0 | Wi-Fi, Lightning and recovery

- [ ] **P0-10 · Connect over a reachable LAN.** Enroll and reconnect with the desktop on Ethernet and again with the desktop on Wi-Fi. Document the actual firewall ports, interface binding and how to recognize a guest network that isolates clients.
- [x] **P0-11 · Make Lightning setup repeatable.** Document and detect the Apple USB networking interface, device trust prerequisites, missing CDC NCM support and DHCP failures. With iPad Wi-Fi turned off, the Wi-Fi-only iPad connects over the cable and gets video and touch.
- [x] **P0-12 · Prefer a verified wired path when available.** Show which route is carrying the video. With both links present, confirm the selected WebRTC candidate pair and verify that the same trusted host is recognized on either route.
- [ ] **P0-13 · Recover from brief interruptions.** Test Wi-Fi loss, cable reseat, app backgrounding, iPad lock and desktop sleep. Use bounded retries and a configurable display hold interval. If the same iPad returns within the interval, the existing output and its windows stay in place.
- [x] **P0-14 · Distinguish intentional disconnect.** Tapping Disconnect pauses automatic reconnection until the user requests it. Stop Display on the host tears down the session and pauses viewer-initiated starts until the host enables them again. Stop and timeout release input state and remove the output.
- [x] **P0-15 · Make startup and teardown safe to retry.** Test repeated starts, concurrent connect attempts, encoder crash, failed monitor creation, compositor restart and service shutdown. Only one session owns the output. A second viewer gets a clear busy state. Recovery leaves no stale monitor, process or input state.

## P0 | Full-screen extended desktop

- [x] **P0-16 · Verify extend mode across all launch paths.** Drag a window across the selected desktop edge into the iPad, interact with it, then stop the display and confirm that Hyprland returns its windows to an available output.
- [x] **P0-17 · Fill the iPad in landscape.** Confirm that the 4:3 stream fills the ninth-generation iPad's usable full-screen surface without stretching or cropping. Keep disconnect accessible. Verify the native app, Safari and the USB PWA separately.
- [x] **P0-18 · Persist display placement.** Verify left, right, above and below relative to the intended physical monitor. Restore the saved arrangement across reconnects and logins. Handle a missing reference monitor and a host monitor with fractional scale.
- [x] **P0-19 · Verify touch accuracy and safety.** Test edge taps, one-finger drag and two-finger scroll with the iPad on each side of the host display. Touch stays opt-in and scoped to the iPad output. Disconnecting during a drag releases the button.
- [x] **P0-20 · Wait for a real frame before reporting success.** Distinguish awaiting output, negotiating media, connected without frames and displaying video. Show actionable recovery for a stalled capture or dead encoder.

## P0 | Ship and verify the daily-use release

- [x] **P0-21 · Add diagnostics at both ends.** Report service and session states, selected interface and transport, output mode, encoder and measured frame rate. A copyable diagnostic summary excludes setup codes, credentials and sensitive signaling data.
- [x] **P0-22 · Run host and viewer regression suites.** Start from the existing stream, touch and pairing tests and the iPad Swift tests and simulator workflow. Add coverage for authorization across service restarts, timeout cleanup, accidental double start and protocol compatibility.
- [ ] **P0-23 · Test a real Lightning iPad.** From a fresh install, enroll once and run ten Wi-Fi sessions and ten Lightning sessions without a QR scan or code reentry. Repeat after logging out of Omarchy and after restarting the iPad. Test USB with Wi-Fi off.
- [x] **P0-24 · Set and measure first-frame budgets.** Start measurement when the paired iPad app opens and the host service is ready. Proposed initial target is a 95th-percentile first-frame time under five seconds on each link. Record host, iPadOS, software versions and output settings with the results.
- [x] **P0-25 · Verify distribution from Linux.** Produce a versioned iPad CI artifact and install it on the physical device using the documented personal signing path. Test an update and document signing renewal. Verify the Arch package installs the expected launcher, tray integration and service.

## P0 verification

The checkboxes reflect the evidence below. The host PR records the physical iPad runs and the isolated Hyprland tests. The viewer PR records the signed device runs and CI results. [Host PR](https://github.com/mortal22soul/sidepanel/pull/1), [iPad PR](https://github.com/mortal22soul/sidepanel-ipad/pull/1)

| Item | Verified coverage | Open or skipped check |
| --- | --- | --- |
| P0-01 | The installed login entry started the host in nested Hyprland. Paired iPad requests started a display from idle. The live host kept streaming with the desktop window closed. | |
| P0-02 | Opening the app revealed the live quick tray panel. The same desktop window and quick tray reported playback, then idle after the Sidepanel service restarted, then playback when the physical iPad resumed Wi-Fi video using its existing pairing and the Connect button. The Omarchy session stayed open. | |
| P0-03 | Build 26 showed a single paired host when both Wi-Fi and Lightning were reachable. After the host's Lightning address moved from `192.168.240.1` to `192.168.240.3`, the iPad with Wi-Fi disabled showed one entry at the new address with Connect. Bonjour resolved the new address, and the host retained the same identity across both links. | |
| P0-04 | Manual IP entry restored Wi-Fi access. The physical viewer accepted `omarchy.local`, showed an unreachable warning for an invalid name, and displayed the Local Network permission warning when access was disabled. Native approval was exercised separately. Build 26 showed the automatic discovery warning with Wi-Fi off and reconnected with the existing pairing when Wi-Fi was restored. | |
| P0-05 | The real iPad enrolled once through desktop approval. The host tests rejected denial and approval of the wrong request. The pairing code rejects an expired approval or claim; the 90-second expiry has no automated test yet. | |
| P0-06 | Signed in-place viewer updates and host restarts preserved trust. The physical iPad's automatic and intentionally paused launches matched its saved preference. | |
| P0-07 | The host tests verified the trusted label, active revocation, and reapproval after certificate changes. The host README documents identity reset and Keychain behavior. | |
| P0-08 | The host tests used pinned TLS and rejected unapproved credentials and denial without allocating a display. The pairing code rejects expired approvals and claims; that expiry path has no automated test yet. The new flow reports errors without logging credentials. | |
| P0-09 | The installed launcher, tray helper, standalone command, real Safari link, and in-place viewer upgrades were exercised. The persistent host accepted the older app's PIN enrollment and returned an H.264 offer. The unsigned pre-P0 0.1.0 build 1 IPA was retrieved and verified. | The older signed app's device check was skipped at the user's request. |
| P0-10 | The real iPad enrolled and reconnected over Wi-Fi. The host README documents ports, binding, client isolation, and troubleshooting. | Repeat enrollment and reconnect with the desktop wired to the iPad's Wi-Fi router. |
| P0-11 | A ninth-generation iPad streamed with Wi-Fi off. In the native viewer, the user confirmed that tapping, dragging, and two-finger scroll all worked in that cable-only configuration. The Home Screen viewer also sent touch over Lightning. The host README covers device trust, CDC NCM, and DHCP. | |
| P0-12 | Dual-link runs selected Lightning, confirmed by the selected media route and host interface counters. Build 24 recovered in both directions with one pairing. | |
| P0-13 | Build 24 survived physical Lightning and Wi-Fi loss on the same output and workspace. Separate physical runs covered app backgrounding and iPad lock. An isolated process freeze preserved the display. | Suspend and wake the physical Omarchy desktop, then check the same output and its windows. |
| P0-14 | Native and Home Screen Disconnect stayed paused through relaunch. The host regression verified that Stop disables viewer starts, and hold timeout removes the output. | |
| P0-15 | The tests covered a single offer owner, concurrent callers, failed monitor creation, host restart, encoder failure, compositor exit, and socket and monitor cleanup. | |
| P0-16 | A test window moved into the virtual output and back to an available monitor after stopping. The host tests covered the normal controls, CLI, and native-requested starts. | |
| P0-17 | The physical ninth-generation iPad displayed the 4:3 picture in the native viewer, Safari, and the USB Home Screen app. The native and Home Screen controls exposed Disconnect. | |
| P0-18 | The tests covered all four positions, saved placement in successive compositor sessions, a 1.25-scale reference, and a missing reference monitor. | |
| P0-19 | A target on the same virtual output and workspace recorded two edge taps, a one-finger drag, and vertical scroll from the native iPad over Wi-Fi at each of the four placements. Chromium exercised those placements too, and a Wayland test observed button release when the viewer disconnected mid-drag. | |
| P0-20 | The viewer waits for a decoded frame before reporting playback. The encoder-stall tests checked the recovery message and subsequent paired playback. Chromium kept decoding on the same output when its refresh rate changed at the same resolution. An incompatible resolution triggered the display-mode error and cleanup. | |
| P0-21 | Host diagnostics report the compositor's actual output mode, selected route, encoder, and encoded FPS. Viewer diagnostics report the connection phase, route, video size, codec, and decoded FPS. The host test verifies that the setup code and session URL are omitted from the copyable summary. | |
| P0-22 | Host, legacy native, handoff, Chromium touch, and Home Screen regression suites passed. The iPad Actions build passed the signaling and gesture tests and built the simulator app. | No automated test waits out the 90-second `Pairing::requestValid` expiry; that cleanup path is checked in code only. |
| P0-23 | The physical iPad enrolled once and passed ten Wi-Fi launches and ten Lightning launches, including cable-only runs with Wi-Fi off. After iPad reboot it reconnected and passed ten dual-link launches that selected Lightning. After a separate Omarchy reboot, build 24 reconnected over Wi-Fi using the existing pairing. After another Omarchy reboot, build 26 passed ten Wi-Fi relaunches on the same output and workspace. Its first decoded frames took 1.105–1.493 seconds from app activation. The iPad boot time was unavailable for this run. | The ten Wi-Fi launches immediately after an iPad restart were skipped at the user's request. The two launch series after an Omarchy logout and login remain open. |
| P0-24 | On build 22, the ten first-frame measurements ranged from 1.458 to 2.026 seconds over Wi-Fi and 0.741 to 0.945 seconds over Lightning when both links were available. Both observed 95th percentiles were under five seconds. The host PR records hardware, iPadOS, output mode, and earlier slower runs. | |
| P0-25 | GitHub Actions produced version 0.2.0 builds 24 and 26; build 26 was signed and installed on the iPad, and the iPad README covers signing renewal. The Arch package and installed launcher, tray helper, and transient service were verified in isolation. The package also ships the optional Home Screen installer and web assets. The host and iPad PRs add `v*`-tag release workflows that validate the app or package version and publish the Arch package and unsigned IPA after merge. | |

## P1 | Browser access without repeated pairing

- [ ] **P1-01 · Serve the PWA over Wi-Fi as well as USB.** Use a stable, reachable HTTPS origin and certificate trusted by the iPad. Handle DHCP lease changes and ensure the gateway selects the correct session and advertises media reachable from the Wi-Fi interface.
- [ ] **P1-02 · Simplify browser enrollment.** Use a separate, short-lived six-digit PIN or host approval over the trusted HTTPS origin. Store a revocable browser credential. After pairing once, launch from the Home Screen and connect without scanning a QR code.
- [ ] **P1-03 · Handle browser storage and service worker changes.** Test Safari and Home Screen contexts independently. An update preserves the appropriate credential and loads matching assets. Clearing site data leads to a clear re-enrollment screen. Expired trust, changed origin and revoked access get distinct messages.
- [ ] **P1-04 · Share display lifecycle across client types.** Native, PWA and Safari use the same host session controls, display policy and input permission. Confirm that an existing viewer stays connected if another client opens the landing page or attempts to connect.

## P1 | Display modes, stream quality and responsiveness

- [ ] **P1-05 · Add selectable display modes.** Offer a low-bandwidth mode, the existing 1280 × 960 mode and a device-appropriate higher-resolution mode after negotiation. Validate resolution and scale before allocation. Recover to the last working mode if the new mode fails.
- [ ] **P1-06 · Add orientation handling.** Switch between landscape and portrait using a matching output mode or deliberate fit. Update touch mapping after rotation, and verify no stuck touches during a mode change.
- [ ] **P1-07 · Add mirroring as a separate mode.** Select an existing host output to mirror. Verify that no additional desktop area appears in mirror mode and returning to extend restores the configured placement.
- [ ] **P1-08 · Add quality and frame-rate settings.** Expose resolution, bandwidth preference and requested 30 or 60 fps independently where supported. Report actual capture and presentation rates. Test text legibility and motion under available bandwidth.
- [ ] **P1-09 · Add hardware encoding with software fallback.** Keep H.264 as the tested baseline. Probe hardware encoder availability and verify low-latency interoperability with the native viewer and Safari. Fall back cleanly when hardware setup fails.
- [ ] **P1-10 · Bound latency under load.** Keep queues bounded, recover promptly after loss and verify a fresh frame after reconnect. Measure first frame, steady-state input-to-display latency, jitter, dropped frames, host CPU/GPU load, bandwidth and iPad battery behavior for USB and Wi-Fi.
- [ ] **P1-11 · Compare comparable workloads.** Use the same ninth-generation iPad, aspect ratio, resolution, frame rate settings and workload where both products support them. Record median and tail latency for typing, scrolling and dragging, and run a 30-minute session on each transport. Record host differences and compare against the proposed Sidepanel budgets.

## P1 | Input and audio

- [ ] **P1-12 · Add absolute and relative touch modes.** Preserve direct pointing and add trackpad-style movement with horizontal and vertical scroll and right-click. Verify behavior through viewport, resolution and orientation changes.
- [ ] **P1-13 · Add keyboard forwarding for the native viewer.** Test hardware and on-screen keyboards, layout, text entry, modifier state and key release on disconnect. Give it a separate host toggle and verify unauthenticated clients cannot send input.
- [ ] **P1-14 · Add stylus and pointer support where feasible.** Define the pen and mouse capability per viewer. On supported paths, verify Apple Pencil position and pressure, mouse buttons and scrolling, and behavior when switching from touch to pen.
- [ ] **P1-15 · Add optional host audio.** Route an explicitly selected host audio source to the native viewer. Test mute, volume, synchronization, reconnect and both transports. Treat browser audio as a separate compatibility test.

## P2 | Multiple devices and distribution

- [ ] **P2-01 · Pair and manage more than one client.** Authorize, label and revoke devices independently. Migrating from one native and one browser credential preserves existing enrollment where feasible.
- [ ] **P2-02 · Run two independent extended displays.** Allocate an output, stream and input policy per viewer. Verify independent placement and clean removal when either disconnects. Enforce and document a host resource limit based on measurement.
- [ ] **P2-03 · Allow multiple viewers of one source.** Decide where encoding can be shared. Keep per-client transport, disconnect and input permissions independent.
- [ ] **P2-04 · Offer a stable signed iPad release path.** Choose the distribution channel and verify signing, install, upgrade and rollback. Measure signing expiry and app-update impact on trust.
- [ ] **P2-05 · Track keyboard, audio, pen and mode support by client.** Publish a small compatibility matrix for native, Safari and Home Screen. Tie each advertised capability to a repeatable test.
- [ ] **P2-06 · Evaluate advanced modes against demand.** Define second-screen-only and video-wall behavior separately. For second-screen-only, verify local recovery if the iPad disconnects. For a wall, verify a shared canvas, per-device placement and acceptable synchronization. Establish a proven two-viewer baseline before choosing a supported display count.

## Implementation order

1. **Host lifecycle and trust.** Make the user service discoverable while idle, define who can start an output, and complete native enrollment and revocation.
2. **Native transport and recovery.** Ship Wi-Fi and Lightning with one saved pairing, verified path selection, a recoverable output lifetime and physical-iPad tests.
3. **Full-screen output and browser.** Finish display and touch checks, then give the installed web app a stable Wi-Fi origin and its own short enrollment flow.
4. **Performance and feature parity.** Measure before adding quality presets, hardware encoding, expanded input, audio and multiple viewers.
