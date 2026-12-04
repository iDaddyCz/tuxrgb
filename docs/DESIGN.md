# TuxRGB: a native Linux app for smart lights

> Started as a Govee app; since 0.1 TuxRGB has one driver per brand (see README) and an HTTP API,
> events, webhooks and MCP (see API.md). The sections below are the original Govee-first plan.
>
> Bluetooth status (2026-12-04): built in `src/drivers/goveeble.*`, see "Bluetooth LE as built"
> at the end.

Status: design, 2026-11-28. Nothing is built yet. The scripts in this folder are the working
prototype of the screen-sync part.

The app is unofficial and not affiliated with Govee, which is why "Govee" is not in its name.
(Early drafts used the working name "Halo".)

## 1. Goal

One desktop app that does what Govee Desktop (Windows only) and the Govee Home phone app do
for day-to-day use, on any Linux distribution:

- **Set up**: find the lights, diagnose why one is missing, map where each light sits.
- **Control**: power, brightness, colour, colour temperature, per-segment colours, scenes.
- **Configure**: screen sync (DreamView), music sync, profiles, start at login, shortcuts.

It must keep working with the window closed (tray + background mode) and be scriptable.

## 2. What testing on the real lights showed

These results drive the design; all were measured on this PC on 2026-11-28.

| Finding | Consequence for the app |
|---|---|
| Both lights answer LAN discovery (multicast 239.255.255.250:4001) and take commands on UDP 4003 | LAN is the main transport; no cloud account needed for the core features |
| Replies always go to UDP 4002 from a random source port | A default-deny firewall (ufw, firewalld) drops them and connection tracking cannot help. The app must detect this and show the exact rule to add |
| DreamView ("razer") mode gives per-segment colour at 30 fps on H6048 and H6056, 20 segments each (2 bars x 10) | Screen sync and music sync run fully local |
| Segment order differs per model: H6048 is left then right, both bottom-up; H6056 is right top-down, then left bottom-up | Layout cannot be guessed; a calibration wizard is required |
| Setting brightness switches a light on; commands sent back to back get lost | Transport needs per-device command queue with pacing, retry and read-back |
| Capturing a 240 Hz desktop uncapped cost KWin ~30 % of a core; capped to 30 fps it cost ~8 % | Capture must negotiate a frame-rate cap with PipeWire |
| Bluetooth-style commands tunnelled over LAN ("ptReal") worked on H6048, were ignored by H6056 | Features need a per-model capability table, with Bluetooth as the fallback path |
| Bluetooth scan sees three lights: H6048, H6056 and an **H6099** that does not answer on LAN | Setup must merge Bluetooth and LAN discovery and explain "seen on Bluetooth, not on LAN" |

## 3. Features

### Version 1
- Discovery over LAN and Bluetooth, merged into one device list, with manual "add by IP".
- Setup assistant: firewall check with copy-paste fix for ufw / firewalld / nftables, "LAN Control
  is off" guidance, placement wizard (which bar is where, which end is segment 1).
- Control: power, brightness, colour, white temperature, per-segment colour painting, groups
  ("Desk" = both bar sets), save/restore of the previous state.
- Screen sync: monitor picker (desktop portal), zone editor, saturation / gamma / smoothing /
  edge depth, black-screen off, profiles, auto-start with chosen apps or games.
- Tray icon, background mode, start at login, command line, D-Bus interface.

### Later
- Scenes and DIY effects: over tunnelled Bluetooth packets where the model supports it,
  direct Bluetooth otherwise.
- Music sync from system audio (PipeWire monitor source, FFT, beat detection).
- Optional Govee cloud account (API key) for the official scene catalogue and for lights that
  only work through the cloud.
- Built-in local effects engine (gradients, breathing, notifications, CPU/GPU load).

### Not planned
- First-time pairing of a new light to Wi-Fi and switching on "LAN Control". Both are done in
  the Govee Home phone app; the pairing protocol is undocumented. The app links to the steps.
- Firmware updates.

## 4. Architecture

One binary, three faces, one core:

```
 tuxrgb (GUI window)      tuxrgb --background (tray)      tuxrgb <command> (CLI)
        \                        |                          /
         +---------- D-Bus: io.github.<owner>.TuxRGB ---------+     <- also Stream Deck, scripts,
                                 |                                   desktop widgets, Home Assistant
                           +-----------+
                           |   Core    |
                           +-----------+
   Device registry | Capability table | Profiles + config (~/.config/tuxrgb)
   Engines:   Screen sync | Music sync | Effects | State save/restore
   Capture:   xdg-desktop-portal ScreenCast -> PipeWire (Wayland + X11)
   Transports: LAN (UDP 4001/4002/4003) | Bluetooth LE (BlueZ) | Cloud (HTTPS, optional)
```

- **Single instance.** The first start owns the D-Bus name and the lights. Later starts (window,
  CLI, a Stream Deck key) just talk to it. Closing the window leaves the tray running.
- **Transports are plug-ins behind one interface** (`discover`, `state`, `set`, `stream`).
  Each device records which transports reach it; the core picks the best one per command
  (LAN first, Bluetooth second, cloud last).
- **Capability table** (JSON shipped with the app, user-overridable): per model, segment count
  and default order, whether razer mode and ptReal work, scene list source. Unknown models get
  probed and start with safe defaults.
- **Engines own the lights exclusively.** Starting screen sync saves each light's state and
  takes it over; stopping restores it (already proven in the prototype).

### Transport capabilities

| | LAN | Bluetooth LE | Cloud API |
|---|---|---|---|
| Discovery | yes | yes | yes (account) |
| Power, brightness, colour | yes | yes | yes |
| Per-segment live stream (30 fps) | yes | no (too slow) | no |
| Scenes, static segments | model-dependent | yes | yes |
| Needs | LAN Control on, UDP 4002 open | adapter in range | API key, internet |

## 5. Setup assistant

1. Scan LAN and Bluetooth together for 5 seconds.
2. Match devices by the MAC suffix both transports report (for example `...2E:7E`).
3. For each device show a plain status:
   - On LAN: ready.
   - Bluetooth only + other devices answer on LAN: "LAN Control is off for this light" with the
     phone-app steps.
   - Bluetooth only + nothing answers on LAN: probable firewall block. Detect the active
     firewall and show the one rule to add, with a copy button and a "test again" button.
4. Placement wizard per light: the light shows red on its first half and green on the second;
   the user clicks which side is red, then which end is lit. Two clicks per bar pair replaces
   the manual calibration done for the prototype.

## 6. Screen sync

- Capture through the ScreenCast portal, so it works on KDE, GNOME, wlroots and X11 without
  per-desktop code. The restore token avoids repeated share prompts.
- Frame-rate cap negotiated with PipeWire (default 30), downscale to about 320 px wide.
- Zone editor: a picture of the screen with draggable strips; each light segment maps to a zone.
  Presets: sides, top, behind-monitor ring.
- Colour pipeline: brightness-weighted average, saturation, gamma, temporal smoothing, black
  floor. HDR desktops: tone-map before sampling so highlights do not wash the lights out.
- Profiles (Desktop, Game, Film) and rules: start when a chosen app or any fullscreen game runs.

## 7. Interface

Sidebar + content, three top-level areas:

- **Lights**: one page per light or group: power, brightness, colour wheel, white temperature,
  segment strip to paint, mode switch (Colour / Scene / Screen sync / Music).
- **Screen sync**: screen picture with zones, live preview of what each bar shows, tuning
  sliders, calibrate, start/stop.
- **Settings**: start at login, tray, firewall check, cloud key, capability overrides.

Tray menu: sync on/off, profile, per-group power and brightness, open window.

CLI examples: `tuxrgb list`, `tuxrgb set desk --brightness 60 --color ff8800`,
`tuxrgb sync toggle`, `tuxrgb sync start --profile game`.

## 8. Technology

Recommended: **C++20 with Qt 6 (Qt Quick / QML)**.

- One toolchain covers everything needed: UDP (QtNetwork), Bluetooth LE (QtBluetooth on BlueZ),
  D-Bus (QtDBus), tray, and a GPU-drawn UI that suits live light previews and a zone editor.
- Looks native on Plasma, runs fine on GNOME and others.
- Capture: portal over D-Bus plus libpipewire directly (no GStreamer dependency).
- Build with CMake. Qt 6 runtime libraries are already on this PC; CMake is not.

Alternative: **Rust with GTK 4 / libadwaita**. Memory-safe core and the most common stack on
Flathub, but it looks like a GNOME app on Plasma, has no built-in tray, and neither Rust nor
Meson is installed here.

Rejected: Electron/Tauri (not native), Python + PySide (heavier packaging, about 15 % of a core
for the capture path versus low single digits compiled).

## 9. Distribution ("all distros")

| Channel | Role |
|---|---|
| **Flatpak** (Flathub, `org.kde.Platform` runtime) | Main channel; works on every distribution |
| **AppImage** | Single-file download, no install |
| **AUR** package | Arch / CachyOS native |
| deb / rpm via CPack | Later, if wanted |

Flatpak permissions: network, Bluetooth, session D-Bus name, portals (ScreenCast, Background
for start at login). A Flatpak cannot change the firewall, which is why the assistant shows
the command rather than running it.

## 10. Milestones

1. Core + LAN transport + CLI: discover, control, command queue with read-back. Tests against
   a fake light (UDP responder) so CI needs no hardware.
2. GUI: light pages, groups, tray, single instance, D-Bus.
3. Screen sync: capture, zone editor, placement wizard, profiles. Replaces the scripts in this
   folder and the `dreamview-toggle` command.
4. Setup assistant: Bluetooth discovery, firewall diagnosis.
5. Packaging: Flatpak, AppImage, AUR.
6. Scenes, music sync, cloud.

## 11. Risks and open points

- The razer and ptReal commands are undocumented; a firmware update could change them. The
  capability table and transport fallback contain the damage.
- Scenes on the H6056 need direct Bluetooth or the cloud, since it ignored ptReal.
- The H6099 seen over Bluetooth has LAN Control off; it is controlled over Bluetooth since
  2026-12-04 (see below).
- Only three models are available for testing. Other models rely on the capability table and
  user reports.
- Licence (GPL-3.0 suggested) is still to be chosen. Name: TuxRGB, app ID `cz.idaddy.TuxRGB`.

## 12. Bluetooth LE as built (2026-12-04)

Measured on the H6099 (TV Backlight 3 Lite, Bluetooth only); the H6048 and H6056 were only
scanned, never connected.

- **Matching**: the last six bytes of the LAN device id are the Bluetooth address (checked on all
  three lights), so a light seen both ways is one light. Bluetooth-only lights use the address as
  their id and are merged into the LAN light when it starts answering.
- **Protocol**: service `...1910`, write `...2b11`, replies as notifications on `...2b10`.
  20-byte packets, XOR checksum last. Power `33 01 on`, brightness `33 04 v` (H6099: 1-100),
  colour by family: `33 05 02 rgb`, `33 05 0D rgb`, or for segmented lights
  `33 05 15 01 rgb 00x5 mask` with one mask bit per segment (H6099: 14 segments, `ff 3f`).
  White on segmented lights: `33 05 15 01 ff ff ff kelvin(2, big endian) tint(3) mask`; the light
  works out its own tint from the kelvin value. A colour command answers `33 05 00` when done and
  `33 05 01` when the light doesn't take that form (H6099 refused `0D`), which lets unlisted
  models find their family by trying.
- **State**: `aa 01` power, `aa 04` brightness, `aa 05` mode (`15` = segments, then `aa a5 01`
  gives brightness + rgb of the first four segments). Power changes also arrive unasked as
  `ee 30 01 on`.
- **Connections**: connect on demand, keep-alive `aa 01` every 2 s, one last read 30 s after the
  last command, then disconnect. Reads alone connect at most twice a minute (and every 2 min for
  a Bluetooth light while nothing else happens), because the light takes only one connection
  and the phone app needs it too. BlueZ often aborts the first connection after a pause
  ("le-connection-abort-by-local"); up to three attempts are made.
- **Transport choice**: LAN while it answers (4 polls); Bluetooth for Bluetooth-only lights and
  as a fallback for silent LAN lights. Screen sync and its restore always stay on the LAN, and a
  Bluetooth-only light has no Sync capability.
- **Scanning**: a 6 s LE scan with each driver search (every 30 s), switchable in Settings.
- **Test aids** for a second copy next to the running app: `TUXRGB_DRIVERS=govee` (only these
  brands), `TUXRGB_GOVEE_LAN=0` (no Govee LAN traffic at all), `TUXRGB_BLE_CONNECT=<addresses>`
  (Bluetooth connections only to these lights; others are still scanned and merged).
