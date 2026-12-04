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
