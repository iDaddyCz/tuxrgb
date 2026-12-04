# TuxRGB

A native Linux app that controls smart lights on your home network and makes them follow the
screen (like Govee DreamView or Hue Sync). It is written in C++20 with Qt 6 (Qt Quick) and
PipeWire. It has an HTTP API, live events, webhooks, and an MCP server, so scripts, home
automation and AI agents can use it. It also works as an MCP client for lights other servers
expose. TuxRGB is independent and not affiliated with any light maker.

Status: version 0.1 (2026-11-28). See [docs/DESIGN.md](docs/DESIGN.md) for the plan and
[docs/API.md](docs/API.md) for the API.

## Supported lights

| Brand / protocol | Found by itself | Control | Screen sync | Notes |
|---|---|---|---|---|
| Govee (LAN API) | yes | power, brightness, colour, white | per segment, 30 fps | "LAN Control" on in the Govee Home app |
| Govee (Bluetooth LE) | yes | power, brightness, colour, white | no | for lights with LAN Control off; fallback when a LAN light stops answering |
| Govee (cloud) | with an API key | power, brightness, colour, white, segments, scenes | no | only for lights the network doesn't reach, and for scenes |
| Philips Hue (bridge) | yes (mDNS) | power, brightness, colour, white, scenes | up to 25 fps per light in an entertainment area, otherwise ~10 updates/s per bridge | pair with the bridge button |
| WLED | yes (mDNS) | power, brightness, colour, presets and effects | per LED (DNRGB over UDP) | LED count and parts editable |
| LIFX | yes (broadcast) | power, brightness, colour, white | whole light | |
| LIFX (cloud) | with a token | power, brightness, colour, white, scenes | no | only for lights the network doesn't reach, and for scenes |
| WiZ | yes (broadcast) | power, brightness, colour, white | whole light | |
| Yeelight | yes (SSDP) | power, brightness, colour, white | no (rate limited) | "LAN Control" on in the Yeelight app |
| Shelly Gen2+ | yes (mDNS) | relays, plugs, RGB/RGBW/CCT dimmers | RGB/RGBW only | password-protected devices supported |
| Home Assistant | via URL + token | every `light.*` entity | whole light, 4 fps | long-lived access token |
| OpenRGB (PC lighting) | via SDK server | brightness, colour | per zone | other RGB programs may overwrite colours |
| MCP servers | via URL | lights another TuxRGB or Home Assistant's MCP server exposes | no | |

## What else works

- Screen sync on any desktop with the ScreenCast portal (KDE, GNOME, wlroots, X11): live
  preview, brightness / saturation / smoothing / edge depth, placement per light part (edge,
  whole screen, flip) with a test pattern. Each light is restored when sync stops or the app
  quits, and the restore is checked against what the light reports and repeated until it matches.
- Names: lights that carry no name of their own (most Shelly devices) are shown as model + last
  MAC digits. With Home Assistant connected, TuxRGB uses the names given there, matched by MAC,
  and keeps controlling those lights directly instead of listing them twice. A name typed in
  TuxRGB always wins.
- Tray icon, single instance, start at login, command line, D-Bus service `cz.idaddy.TuxRGB`.
  It is D-Bus activated, so `tuxrgb sync start` or `tuxrgb show` start the app in the tray if needed.
- HTTP API on port 8780 (local or home network, always with a key): REST, server-sent events,
  webhooks signed with HMAC-SHA256, and MCP at `/mcp`. `tuxrgb mcp` is a stdio MCP server for
  agents that run a command.

- Groups: put several lights under one name (Groups, + in the sidebar) and switch, dim or
  colour them together. A group name works wherever a light name does: `tuxrgb set desk
  --brightness 40`, the API and MCP.
- Screen sync profiles: Desktop, Game and Film each keep their own brightness, saturation,
  smoothing, depth, frame rate and lights. Switch them on the Screen sync page, in the tray menu
  or with `tuxrgb sync start --profile game`. A profile can start with an app: list program names
  such as `mpv` or `Cyberpunk2077.exe`, or desktop file names; sync runs with that profile while
  the app runs. ("Any fullscreen window" isn't supported: Wayland gives other programs no
  portable way to see it.)
- Zone editor: on the Screen sync page, drag each light part along its screen edge, pull its
  ends to cover only part of the edge, or drag it to another edge. Click a part to flip it, give
  it its own depth or show the test pattern. Quick layouts: Sides, Top, Ring behind the screen.
- Music sync: on the Screen sync page choose Follow → Music to make the lights follow whatever
  the computer plays (PipeWire, no screen share needed), or Screen + music for screen colours
  whose brightness follows the beat. Effects: Spectrum, Pulse and Glow. When it's quiet the
  lights glow softly.
- Scenes: WLED presets and effects and Hue bridge scenes appear on a light's page by
  themselves. Govee scenes, DIY scenes and snapshots need a Govee API key (Govee Home app →
  Profile → Settings → Apply for API Key); LIFX scenes need a personal access token from
  cloud.lifx.com. Enter either in Settings → Brands and bridges. With a key, lights on your
  network still get their commands directly; the cloud is used for scenes and for lights it
  alone reaches.
- Bluetooth (Govee): a light with LAN Control off shows up as a Bluetooth light, and a LAN light
  falls back to Bluetooth when it stops answering on the network. TuxRGB connects only when it
  has something to send and lets go 30 s later, so the Govee Home app can still connect. Switch
  it off in Settings → Brands and bridges.
- Shelly with a password: the light shows "needs a password". Enter it on the light's page, or
  set a default for all Shelly devices in Settings → Brands and bridges (user name `admin`).
- Hue fast screen sync: in Settings → Brands and bridges, pick an entertainment area (made in
  the Hue app). Lights in it follow the screen over the Hue Entertainment stream (DTLS, UDP
  2100). A bridge paired with an older TuxRGB needs "Pair again" first.

Tested on real hardware so far: Govee over LAN (H6048, H6056) and Bluetooth (H6099), Shelly,
OpenRGB. The Hue, WLED, LIFX, WiZ, Yeelight and cloud parts are written against the makers'
documentation and stand-in servers; reports from people who own those lights are welcome.

## Install

- **AppImage**: download `TuxRGB-x86_64.AppImage` from the
  [latest release](https://github.com/iDaddyCz/tuxrgb/releases/latest), make it executable and
  run it. It needs glibc 2.44 or newer (current Arch-based distributions).
- **Arch Linux**: build the `PKGBUILD` in [packaging/aur](packaging/aur) (`tuxrgb` for the release,
  `tuxrgb-git` for the latest commit) with `makepkg -si`. They are not on the AUR yet.
- **Flatpak**: download `TuxRGB-x86_64.flatpak` from the same release and run
  `flatpak install --user TuxRGB-x86_64.flatpak` (the KDE runtime comes from Flathub).

[packaging/README.md](packaging/README.md) says how to build each package.

## Build

You need Qt 6.5+ (base, declarative, svg, connectivity), libpipewire 0.3, CMake and Ninja.

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$HOME/.local
    cmake --build build
    cmake --install build

## Use

    tuxrgb                      # window
    tuxrgb --background --sync  # tray only, screen sync on
    tuxrgb list
    tuxrgb set all --brightness 60 --color ff8800
    tuxrgb off "flow plus"
    tuxrgb sync toggle
    tuxrgb api                  # where the API listens
    tuxrgb api-key              # the key for the API and MCP
    claude mcp add tuxrgb -- tuxrgb mcp

Govee, LIFX, WiZ and Yeelight lights send replies to fixed UDP ports (4002, 56700, 38900, 1983).
A firewall must allow those from the local network, plus the API's TCP port if other devices use
the API. Settings → General shows the exact command for ufw or firewalld.

While screen sync runs, lights being streamed to are not polled, and no Govee search goes out:
Govee light bars in DreamView mode black out for a moment whenever they answer one. To see every
Govee command and frame, start TuxRGB with `TUXRGB_TRACE_GOVEE=1`; the log goes to the journal.

Settings are stored in `~/.config/tuxrgb/config.json`, which only you can read. Any tokens and
keys you enter are kept there.

## Layout

- `src/core`: settings, the generic light (`Device`, with a paced command queue), drivers, mDNS, HTTP helpers
- `src/drivers`: one driver per brand or protocol
- `src/sync`: portal + PipeWire screen capture, audio capture, sync engine, profiles
- `src/api`: HTTP server, REST + events + webhooks, MCP server, stdio bridge
- `src/app`: app facade, D-Bus API, command line
- `qml`: interface
- `data/models.json`: Govee model defaults (segment count and order, Bluetooth colour format)
- `packaging`: desktop file, AppStream metadata, Flatpak, AppImage, AUR
- `tests`: offline self-test (`cmake -DTUXRGB_TESTS=ON` builds `tuxrgb-selftest`)

## License

TuxRGB is free software under the GNU General Public License, version 3 (GPL-3.0). See
[LICENSE](LICENSE).
