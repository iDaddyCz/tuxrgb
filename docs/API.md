# TuxRGB API

TuxRGB listens on port 8780 by default. It answers on 127.0.0.1 only, or on the home network
too, depending on Settings → API and MCP. Every request needs the key, sent as one of:

    Authorization: Bearer <key>
    X-API-Key: <key>

You can find the key in Settings → API and MCP, or with `tuxrgb api-key`. `tuxrgb api-key --new`
replaces it. The event stream also accepts `?key=` because browsers can't set headers on an
`EventSource`. Requests without a valid key get `401`. Requests with an `Origin` header get CORS
headers.

## Lights

A light looks like this:

```json
{"id": "govee/AA:BB:CC:DD:EE:FF:00:11", "name": "Gaming Light Bars Pro", "brand": "govee",
 "brand_title": "Govee", "kind": "light", "model": "Gaming Light Bars Pro", "model_code": "H6048",
 "address": "192.168.1.50", "online": true, "on": false, "brightness": 57, "color": "#ff0000",
 "color_temp_kelvin": 0, "min_kelvin": 2000, "max_kelvin": 9000,
 "capabilities": ["power", "brightness", "color", "color_temp", "screen_sync"],
 "follows_screen": true, "busy": false}
```

`kind` is `light`, `switch` (relays and plugs) or `pc` (OpenRGB). `color_temp_kelvin` is 0 when
the light shows a colour. `busy` means screen sync or a test pattern is using the light.

| Request | What it does |
|---|---|
| `GET /api/v1` | name, version, instance id, endpoints, event names |
| `GET /api/v1/lights[?light=<match>]` | `{"lights": [...]}` |
| `GET /api/v1/lights/{light}` | one light; several if the match is wider |
| `PATCH /api/v1/lights/{light}` | change: `{"on", "brightness" 0-100, "color" "#RRGGBB" or a CSS name, "color_temp_kelvin"}` |
| `POST /api/v1/lights/{light}/identify` | test pattern (or blinking) for about 8 s |
| `POST /api/v1/scan` | search the network again |

`{light}` can be an id (sent as is or with `/` encoded as `%2F`), an exact name, an IP address,
a brand (`hue`), a model code, part of a name, or `all`. Setting brightness, a colour or a
temperature also switches the light on. Brightness 0 switches it off. A change answers `200`
with the changed lights. Lights that couldn't be changed are listed in `"skipped"` (offline,
busy, or missing that capability). It answers `409` if no light could be changed and `400` if
the body is invalid.

## Screen sync

| Request | What it does |
|---|---|
| `GET /api/v1/sync` | `{"state": "off|starting|running|error", "active", "lights": [ids], "capture_fps", "skipped_frames", "settings": {...}}` |
| `POST /api/v1/sync/start`, `/stop`, `/toggle` | start, stop or toggle sync |
| `PATCH /api/v1/sync` | settings `{"brightness" 1-100, "saturation" 0.5-2.5, "smoothing" 0-0.95, "depth" 0.02-0.5, "gamma" 0.5-2.5}`; `"active": true/false` starts or stops sync |

## Events

`GET /api/v1/events` is a server-sent event stream. It starts with a `hello` event that holds all
lights and the sync state. After that it sends:

| Event | `data` |
|---|---|
| `light.changed` | the light (sent only on a real change, collected over 300 ms) |
| `light.added` | the light |
| `light.removed` | `{"id", "name"}` |
| `sync.changed` | the sync state |
| `sync.settings` | the sync settings |

Each message is an envelope: `{"event", "time", "instance", "data"}`. A comment is sent every
20 s to keep the connection open.

## Webhooks

Add webhooks in Settings → API and MCP. TuxRGB POSTs the same envelope to each webhook address,
with these headers:

    Content-Type: application/json
    X-TuxRGB-Event: light.changed
    X-TuxRGB-Delivery: <uuid>
    X-TuxRGB-Signature-256: sha256=<hex HMAC-SHA256 of the body with the webhook's secret>

A delivery times out after 5 s. A network error or 5xx is retried once after 3 s. If more than
8 deliveries to one address are waiting, new events for that address are dropped. "Test" sends
a `ping` event.

## MCP

`POST /mcp` uses the Streamable HTTP transport (protocol versions 2024-11-05 to 2025-11-25).
Replies are plain JSON, and `GET /mcp` answers 405 because the server sends no messages of its
own. For agents that start a command, `tuxrgb mcp` speaks MCP over stdin/stdout and forwards to
the running app, starting it if needed.

Tools: `list_lights`, `set_light`, `identify_light`, `sync_status`, `sync_start`, `sync_stop`,
`set_sync_settings`. They take the same fields as the REST API and return `structuredContent`.

Claude Code:

    claude mcp add --transport http tuxrgb http://127.0.0.1:8780/mcp --header "Authorization: Bearer <key>"
    # or
    claude mcp add tuxrgb -- tuxrgb mcp

## TuxRGB as an MCP client

Settings → Brands and bridges → MCP servers connects to another MCP server and shows its lights:

- another TuxRGB: `http://<host>:8780/mcp` with that TuxRGB's key. TuxRGB refuses to connect to
  itself.
- Home Assistant's MCP server: `http://homeassistant.local:8123/api/mcp` with a long-lived token.
  It uses the HassTurnOn, HassTurnOff and HassLightSet tools, and colours are sent as the nearest
  colour name.

## Scenes and cloud accounts

Lights with the `scenes` capability offer scenes or effects stored in the light, its bridge or
its cloud account:

| Brand | Scenes | Needs |
|---|---|---|
| WLED | the controller's presets and built-in effects | nothing (local) |
| Philips Hue | the bridge's scenes for the light's rooms and zones | a paired bridge (local) |
| Govee | Govee's scenes, your DIY scenes and snapshots | a Govee API key (Settings → Brands and bridges) |
| LIFX | the scenes saved in your LIFX account | a LIFX personal access token |

A Hue scene sets every light in its room or zone, and a LIFX scene sets every light it
includes, not just the one it was started from.

| Request | What it does |
|---|---|
| `GET /api/v1/lights/{light}/scenes` | `{"id", "name", "scenes": [{"id", "name", "category"}]}`; `{"lights": [...]}` if `{light}` matches several |
| `PATCH /api/v1/lights/{light}` with `{"scene": "<id or name>"}` | starts the scene; `brightness` may be given too |
| `PATCH /api/v1/lights/{light}` with `{"segments": ["#ff0000", "blue", ...]}` | one colour per segment, first segment first, for lights with the `segment_colors` capability (`segment_count` says how many) |

A scene is matched by its id first, then by its name (ignoring case). It can't be combined with
`color`, `color_temp_kelvin`, `segments` or `"on": false`. Scene ids look like `ps:3` and `fx:12`
(WLED preset and effect), `lightScene:3853-4280`, `diyScene:8216930` and `snapshot:5` (Govee),
or the bridge's or account's own id (Hue, LIFX). Lists can change: they are read from the light,
bridge or account again every few minutes.

MCP: `list_scenes` (optional `light` filter) returns the same lists, and `set_light` takes
`scene` and `segments`.

### Govee and LIFX cloud lights

With a Govee API key or a LIFX token, lights the account holds are matched with the lights found
on the local network by their device id (Govee) or serial number (LIFX). A light found on both is
listed once, as the local light (brand `govee` or `lifx`): its commands stay on the local
network, and only scenes go through the cloud. Lights the local network doesn't reach (for
example a Govee light with LAN Control off) are listed with brand `goveecloud` or `lifxcloud` and
are controlled through the cloud. Their state is read once a minute; Govee allows 10,000 requests
a day per account, so with many cloud-only Govee lights each is read less often.

For testing only, `TUXRGB_GOVEE_CLOUD_URL` and `TUXRGB_LIFX_CLOUD_URL` point the cloud drivers at
another server (for example a local stand-in) instead of `https://openapi.api.govee.com` and
`https://api.lifx.com`. The key or token is sent to that server.

## Password-protected Shelly devices and Hue Entertainment

Neither adds a request; they change what some lights report.

- A Shelly (Gen2 or newer) with a password that TuxRGB doesn't have, or that it refuses, is
  `"online": false` with a `note` that says so. If TuxRGB has never seen its outputs, the device
  is listed once as `shelly/<mac>-locked` until the password works; then that entry is removed
  (`light.removed`) and its outputs are added (`light.added`). Passwords are entered in the app,
  per device on the light's page or as a default in Settings → Brands and bridges, and are never
  sent over the API. TuxRGB answers the device's HTTP Digest challenge (SHA-256, user `admin`).
- A Hue light in the entertainment area chosen in Settings → Brands and bridges follows the screen
  over the bridge's Entertainment stream (DTLS on UDP 2100, up to 25 updates a second) instead of
  REST commands. A gradient light there can be split into parts, one per channel. A bridge paired
  before this version has no stream key; pair it again to use the stream. Without it, or when
  the stream can't start, screen sync uses REST as before.

## Music sync and light zones

Sync can follow the music the computer plays instead of the screen, or both. TuxRGB listens to
the monitor of the default sound output through PipeWire; no screen is shared and the portal is
not asked when the source is music only. Three more sync settings, accepted by
`PATCH /api/v1/sync` and the MCP tool `set_sync_settings`, and returned in `"settings"`:

| Setting | Values | What it does |
|---|---|---|
| `source` | `"screen"` (default), `"music"`, `"both"` | what the lights follow; `both` shows the screen with brightness following the music and a flash on each beat |
| `music_mode` | `"spectrum"` (default), `"pulse"`, `"glow"` | with `source: "music"`: bass to treble along each light part (red at the bottom or left end, violet at the other), a new colour on every beat, or one slowly changing colour whose brightness follows the loudness |
| `sensitivity` | 0.25-3, default 1 | how strongly the lights react; the level adapts to the volume by itself |

Changing `source` while sync runs keeps the lights taken over and only starts or stops the
screen share or the sound capture. When nothing plays, the lights glow softly instead of going
dark. While sound is being captured, `GET /api/v1/sync` also returns
`"music": {"silent", "level", "bass", "mid", "treble", "beats"}` (levels 0-1, `beats` counts up).

Example:

    curl -X PATCH -H "Authorization: Bearer $KEY" -d '{"source": "music", "music_mode": "pulse"}' \
         http://127.0.0.1:8780/api/v1/sync

Each light part can cover only a stretch of its screen edge and sample its own depth. They are
set by dragging in the zone editor on the Screen sync page and saved with the light in
`config.json` as optional `"start"` and `"end"` (0-1 along the edge, 0 = top or left) and
`"depth"` (0.02-0.5; missing or 0 = the sync setting) on each entry of `"bars"`. Parts saved
without them cover the whole edge, as before. The API does not change zones.

## Groups and screen sync profiles

### Groups

A group is a named set of lights, such as "Desk" for both light bar sets. It is controlled like
a light: each member takes what it can (a plug only switches, a light without colour keeps its
white), and members that are offline or following the screen are skipped. A group name also
works wherever a light is matched (`{light}` in the REST API, `light` in MCP, the command line),
after exact light ids and names.

```json
{"id": "desk", "name": "Desk", "members": ["govee/AA:BB:...", "govee/CC:DD:..."],
 "member_names": ["Gaming Light Bars Pro", "Flow Plus Light Bars"], "online": true, "on": true,
 "brightness": 60, "color": "#ff8800", "color_temp_kelvin": 0, "min_kelvin": 2000, "max_kelvin": 9000,
 "capabilities": ["power", "brightness", "color", "color_temp"], "busy": false}
```

The id comes from the first name and stays the same when the group is renamed. `members` lists
light ids, also of lights that are not found right now; `member_names` only the ones found. The
state is a summary: on if any member is on, and brightness and colour of the members that are on.

| Request | What it does |
|---|---|
| `GET /api/v1/groups` | `{"groups": [...]}` |
| `POST /api/v1/groups` | new group `{"name", "members": [light ids or names]}`; answers `201` with the group, `409` if the name is taken |
| `GET /api/v1/groups/{group}` | one group; `{group}` is its id or name |
| `PATCH /api/v1/groups/{group}` | `{"name", "members"}` and/or a light change `{"on", "brightness", "color", "color_temp_kelvin"}`; answers `{"group", "lights", "skipped"}` |
| `DELETE /api/v1/groups/{group}` | delete the group (its lights stay as they are) |

A light change answers `409` if no member could be changed.

### Screen sync profiles

A profile is a named set of screen sync settings and the lights that take part. TuxRGB starts
with Desktop (the settings used before profiles existed), Game and Film. The settings of
`PATCH /api/v1/sync` and the window's sliders always belong to the active profile.

```json
{"id": "game", "name": "Game", "active": false,
 "settings": {"brightness": 100, "saturation": 1.6, "smoothing": 0.25, "depth": 0.1, "gamma": 1.2, "fps": 30},
 "lights": [], "apps": ["Cyberpunk2077.exe"]}
```

`lights` empty means every light set to follow the screen; otherwise only those of them. `apps`
are program names (as a process list shows them, or desktop file names): while one runs, TuxRGB
switches to that profile and starts sync; when it quits, sync stops again (if the app started it)
and the earlier profile comes back. "Any fullscreen window" is not offered: Wayland gives other
programs no portable way to see it.

| Request | What it does |
|---|---|
| `GET /api/v1/profiles` | `{"active": id, "profiles": [...]}` |
| `POST /api/v1/profiles` | new profile, a copy of the active one: `{"name", ...}` plus any field below; answers `201` |
| `GET /api/v1/profiles/{profile}` | one profile; `{profile}` is its id or name |
| `PATCH /api/v1/profiles/{profile}` | `{"name", "apps": [...] or "a, b", "lights": [ids], "settings": {...}}`; settings may also be given at the top level |
| `DELETE /api/v1/profiles/{profile}` | delete it (the last one can't be deleted) |
| `GET /api/v1/sync/profile` | the active profile |
| `PUT /api/v1/sync/profile` | switch: `{"profile": "game"}`; works while sync runs |
| `POST /api/v1/sync/start` | optional body `{"profile": "game"}`: switch first, then start |
| `PATCH /api/v1/sync` | also takes `"profile"` and `"fps"` (5-60) |

`GET /api/v1/sync` now has `"profile"` (the active id) and `"fps"` in `settings`. Switching
profiles while sync runs takes over or gives back lights as needed without stopping the others;
a new `fps` takes full effect at the next start.

### Events

| Event | `data` |
|---|---|
| `group.added` | the group |
| `group.changed` | the group (a new name or members, or a member's state; sent only on a real change) |
| `group.removed` | `{"id", "name"}` |
| `sync.profile` | the profile that became active |

### MCP tools

- `list_groups` (optional `group` filter) and `set_group` (`group`, plus `on`, `brightness`,
  `color`, `color_temp_kelvin`), answering like `set_light`.
- `list_profiles`.
- `sync_start` takes an optional `profile`; `set_sync_settings` takes an optional `profile` to
  switch to first, and `fps`.

### Command line and D-Bus

    tuxrgb groups
    tuxrgb set desk --brightness 40 --color ff8800
    tuxrgb sync start --profile game
    tuxrgb sync profile film
    tuxrgb sync profiles

D-Bus adds `ListGroups()`, `ListProfiles()`, `SyncProfile()`, `SetSyncProfile(s)` and
`SyncStartProfile(s)`; `SetPower`, `SetBrightness`, `SetColor` and `SetColorTemp` accept group
names. `tuxrgb --background --sync --profile game` starts with a profile.

## Govee lights over Bluetooth

TuxRGB also reaches Govee lights over Bluetooth LE (Settings → Brands and bridges → Govee over
Bluetooth). Lights carry one extra field, `transport`:

- `"lan"`: commands go over the network (the normal case).
- `"bluetooth"`: commands go over Bluetooth, either because the light was only seen there (LAN
  Control is off for it) or because a LAN light has stopped answering on the network.

A light seen only over Bluetooth has an id made of its Bluetooth address
(`govee/AA:BB:CC:DD:EE:FF`) instead of the Govee device id, no `address`, and no `screen_sync`
capability: Bluetooth is too slow for a stream. Its `note` says why it is Bluetooth-only and
what to do. When the light later answers on the network, it is merged into the LAN light (a
name given to it is kept) and gets a `light.removed` event under its Bluetooth id.

Changes work the same over both transports, but a Bluetooth light first has to be connected
(about one to three seconds), so `light.changed` with the light's own read-back comes later than
on the LAN. TuxRGB lets go of the connection 30 s after the last change so the Govee Home app
can connect.
