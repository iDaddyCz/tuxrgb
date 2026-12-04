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
