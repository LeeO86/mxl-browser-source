# HTTP and WebSocket API

Everything is on `WEB_PORT` (default 8160). JSON bodies are UTF-8. Errors are `{"error": "<message>"}` with a 4xx/5xx status. **507** means that the state volume is full or cannot be written. A change of the source, a preset or the OGraf library is then active until the restart, but not saved; a change of settings, an import and an upload that does not fit change nothing. The message says which. With `BROWSER_API_TOKEN` set, every `/api/v1/…` and `/devtools/…` request needs `Authorization: Bearer <token>`; WebSockets pass it as `?token=<token>` (browsers cannot set headers on a WebSocket). SPEC §10 is the normative description; this file is the exact wire format.

## Ops

| Method | Path | Response |
| --- | --- | --- |
| GET | `/livez` | `200 {"live":true}` or `503 {"live":false,…}`; `"thread":"tick"` or `"converter"` names a media thread that has not moved for 10 s |
| GET | `/readyz` | `200 {"ready":true,"nmos_registered":true,"timing_trusted":true}` or `503 {"ready":false,"reason":"…",…}`. With a registry configured it waits until the node was registered once; later only `nmos_registered` shows a lost registry. `timing_trusted` is `false` when the TAI offset of the host clock is wrong |
| GET | `/statusz` | plain text summary |
| GET | `/metrics` | Prometheus text, prefix `mxl_browser_source_` |

## Information and status

`GET /api/v1/info`

```json
{"version":"1.0.0","cef":"144.0.21+g4f5b28c+chromium-144.0.7559.248","chromium":"144.0.7559.248",
 "mxl_revision":"218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7","nmos_cpp":"fe303849527394b03bdedc8f161f377fe458bb62",
 "format":{"name":"1080p50","width":1920,"height":1080,"rate":"50/1"},
 "key_mode":"v210a","audio_channels":2,"render":{"requested":"auto","mode":"gpu"},
 "label":"Browser","devtools":false,"token":false}
```

`GET /api/v1/status` (also pushed as `{"type":"status",…}` on `/api/v1/events` four times a second)

```json
{"type":"status","ready":true,"not_ready":"",
 "page":{"url":"https://templates.local/bars.html","title":"Bars","state":"loaded","loading":false,"error":"","loads":3,
         "can_go_back":true,"can_go_forward":false},
 "render":{"mode":"gpu","renderer":"ANGLE (NVIDIA Corporation, NVIDIA A16/PCIe/SSE2, OpenGL ES 3.2)","requested":"gpu","degraded":false,
           "format":"1080p50","width":1920,"height":1080},
 "grains":{"video":180000,"key":180000,"repeated":12,"missed":0,"late_paints":0,"begin_frames":180000},
 "audio":{"channels":2,"stream":true,"drift_ppm":3.1,"buffer_ms":60.2,"target_ms":60.0,"video_delay_grains":3,"peaks_dbfs":[-20.1,-20.1],"underruns":0,"overruns":0,
          "gaps":0,"gap_ms":0,"gaps_unfilled":0},
 "frame_clock":{"mode":"internal","locked":true,"phase_error_ms":0.02,"locks":2},
 "interact":{"sessions":2,"controlled":true},
 "nmos":{"registered":true,"node_id":"…","device_id":"…","domain_id":"…","senders":{"video":{"id":"…","flow_id":"…","enabled":true},
         "key":{"id":"…","flow_id":"…","enabled":true},"audio":{"id":"…","flow_id":"…","enabled":true}}},
 "devtools":{"enabled":false,"sessions":0}}
```

`page.state` is `loading`, `loaded`, `error`, `crashed` or `hung`. `not_ready` gives the reason while `ready` is false. `audio.target_ms` is the FIFO target now and `audio.video_delay_grains` the video delay now: with the adaptive target (`BROWSER_AUDIO_BUFFER_MAX_MS`, SPEC §6) both rise after an underrun and fall back slowly (1.3.0). `render.mode` is what the page reports (`unknown` before the first load). `grains.repeated` counts repeats for every reason (an unchanged page, a late paint, a page that loads or crashed); `late_paints` counts paints that were never committed because a newer one arrived before the tick. Paint latency and conversion time are histograms in `/metrics`. Senders that do not exist in the current key mode or audio setting are absent.

## Source

`GET /api/v1/source` → the source document:

```json
{"url":"https://templates.local/blank.html","background":"transparent","zoom":1.0,"device_scale_factor":1.0,
 "css":"","js":"","user_agent_suffix":"","reload_interval_s":0,"audio":true,"mode":"page"}
```

`mode` is `page` (show `url`) or `ograf` (show the OGraf renderer, `docs/ograf.md`). Leaving `ograf` while a layer holds a graphic answers 409 unless the request has `?force=true` (also for a preset and a config import); in mode `ograf`, `navigate`, `back`, `forward` and the template API answer 409.

`PUT /api/v1/source` replaces it, `PATCH /api/v1/source` merges the given fields; both apply at once and answer with the new document. `background` is `transparent` or `#RRGGBB`.

| Method | Path | Body | Effect |
| --- | --- | --- | --- |
| POST | `/api/v1/source/navigate` | `{"url":"…"}` | navigate (URL policy applies; 403 when refused) |
| POST | `/api/v1/source/reload` | `{"ignore_cache":false}` | reload |
| POST | `/api/v1/source/stop` | – | stop loading |
| POST | `/api/v1/source/back` | – | back in the page's history (202) |
| POST | `/api/v1/source/forward` | – | forward in the page's history (202) |
| POST | `/api/v1/source/clear-cache` | `{"cookies":false}` | clear the HTTP cache (and cookies) |
| POST | `/api/v1/source/execute` | `{"js":"…"}` | run JavaScript in the main frame (202) |

## Presets

`GET /api/v1/presets` → `[{"name":"Bars","url":"…", …source fields…}]`
`POST /api/v1/presets` with a preset object creates or replaces it by `name`.
`DELETE /api/v1/presets/{name}` deletes. `POST /api/v1/presets/{name}/apply` applies it to the source (answers with the source document).

## Template control

`POST /api/v1/template/{verb}`, answers `202 {"queued":true}`:

| Verb | Body |
| --- | --- |
| `play`, `stop`, `next`, `remove` | – |
| `update` | `{"data": <string or object>}` |
| `invoke` | `{"function":"name","args":[…]}` |

`GET /api/v1/templates` → `{"files":["blank.html","bars.html", …]}` (served to the browser at `https://templates.local/<file>`).

## OGraf (`docs/ograf.md`)

The OGraf Server API v1 at `/ograf/v1` (EBU `server-api.yaml`): one renderer `main`, render targets `{"layer": 1…8}` (8 on top). Same token rule as `/api/v1`; CORS only for the origins in `BROWSER_OGRAF_CORS_ORIGINS`. Errors are RFC 7807 objects (`status`, `title`, `detail`), also a 401: 404 = unknown graphic, layer or instance (a `graphicInstanceId` that is not the layer's), 550 = the graphic's method threw, 504 = it did not settle within `BROWSER_OGRAF_ACTION_TIMEOUT_MS`, 409 = no renderer page (mode `page`, loading or recovering). 409 and 504 are not in the spec's list (200/404/500/550); they are kept instead of 500 because they say what happened (`docs/ograf.md` §6, "Error codes"). A 200 action answer carries the graphic's own `statusCode` (and `currentStep` for `playAction`).

CORS (`/ograf/v1/…` and `/api/v1/ograf/…`): an `Origin` listed in `BROWSER_OGRAF_CORS_ORIGINS` gets `Access-Control-Allow-Origin: <Origin>`, `Access-Control-Allow-Methods: GET, PUT, POST, HEAD, OPTIONS, DELETE`, `Access-Control-Allow-Headers: Content-Type, Accept, Authorization` and `Access-Control-Max-Age: 3600`; every answer has `Vary: Origin`. A preflight (`OPTIONS`) answers 204 without a token. Other origins, and every origin while the setting is empty (default), get no CORS headers.

| Method | Path | Notes |
| --- | --- | --- |
| GET | `/ograf/v1` | name, description, version |
| GET | `/ograf/v1/graphics` | `{"graphics":[GraphicListInfo + v_warnings, v_updatedAt, v_inUse:[{layer, current}]]}` |
| GET, DELETE | `/ograf/v1/graphics/{id}` | manifest and metadata; `DELETE ?force=true` clears the layers that use it first |
| GET | `/ograf/v1/graphics/{id}/thumbnail?file=…` | only files the manifest lists |
| GET | `/ograf/v1/renderers`, `/ograf/v1/renderers/main` | status, renderCharacteristics, renderTargetSchema, the 8 targets |
| GET | `/ograf/v1/renderers/main/target?renderTarget={"layer":n}` | one layer (JSON in the query, URL-encoded) |
| PUT | `/ograf/v1/renderers/main/target/graphicInstance/clear` | `{"filters":[{renderTarget?, graphicId?, graphicInstanceId?}]}` |
| POST | `…/graphicInstance/load` | `{"renderTarget":{"layer":n},"graphicId":"…","params":{"data":{…}}}` → `graphicInstanceId`, `statusCode` |
| POST | `…/graphicInstance/playAction`, `stopAction`, `updateAction`, `customActions/{id}` | `{"renderTarget","graphicInstanceId","params"}` |

Our own routes:

| Method | Path | Notes |
| --- | --- | --- |
| POST | `/api/v1/ograf/graphics` | the ZIP as the body (`application/zip`, up to `BROWSER_OGRAF_UPLOAD_MAX_MB`): `200 {"package","graphics":[{id,name,replaced,warnings}]}`, or `422 {"error","manifests":[{path,id,errors,warnings}]}` and nothing is added; 413 when too large |
| GET | `/api/v1/ograf/layers` | `{"layers":[{layer,state,graphicId,graphicName,package,graphicInstanceId,stepCount,data,step,pending,error}]}`; `state` is `empty`, `loading`, `ready`, `on`, `stopped` or `error` |

## Console

`GET /api/v1/console` → `{"messages":[{"time":"2026-10-05T10:00:00Z","level":"error","message":"…","source":"…","line":12}]}` (last 200).

`GET /api/v1/debug/frame-trace` → `{"period_ns":20000000,"frame_clock":"external","phase_ns":0,"events":[[<TAI ns>,"<kind>",a,b],…]}`, the newest 12 288 frame-loop events (about 40 s at 1080p50), oldest first (1.3.0, for diagnosis, only with `BROWSER_DEVTOOLS=true`, 404 otherwise; `tests/tools/frame_trace.py` splits it into stages). Kinds: `tick` (a: the grain index the tick woke for), `commit` (a: grain index, b: the BeginFrame time of the fresh frame, 0 for a repeat), `bf_posted` (the tick posted a BeginFrame), `bf_sent` (the UI thread sent it; b: its posted time), `paint` (`OnPaint` copied; a: paint number, b: `OnPaint` entry), `convert_start` (a: paint number, b: its BeginFrame), `convert_end` (a: paint number, b: buffer set), `anchor` (internal frame clock, 1.3.0: a: the target time T(k+1) + φ, b: when `SetWindowlessFrameRate` ran, 0 when the UI thread was too late and nothing ran). With the internal frame clock there are no `bf_posted`/`bf_sent` events; a paint's BeginFrame is the newest T(n) + φ before it.

`GET /api/v1/debug/audio-trace` → `{"events":[[<TAI ns>,"<kind>",a,b,c,d,e],…]}`, the newest 16 384 audio events (about 100 s), oldest first (1.3.0, for diagnosis, only with `BROWSER_DEVTOOLS=true`, 404 otherwise; `tests/tools/audio_trace.py` finds Chromium's delivery stalls, `pts` jumps and the underruns they caused). Both traces are lock-free rings: reading them never holds up the tick or CEF's threads. Kinds: `packet` (`OnAudioStreamPacket` arrived; a: its `pts` in ms, wall time (UTC) as CEF 144 gives it, not `CLOCK_MONOTONIC`: in the M7 traces TAI − `pts` is 37 s plus about 20 ms, b: frames, c: FIFO frames after it, d: frames of gap fill put before it, e: arrival in `CLOCK_MONOTONIC` ns) and `tick` (a grain written while a stream plays; a: FIFO frames before it, b: the target in frames, c: underrun frames so far, d: frames dropped as late so far, e: FIFO frames after it).

`POST /api/v1/debug/audio-hold?ms=N` (1–1000) → 202 `{"held_ms":N}`, only with `BROWSER_DEVTOOLS=true` (404 otherwise): the page's audio packets of the next N ms are held and then delivered at once with their own `pts`, as Chromium's late bursts do. It makes an underrun on air; it exists to measure the adaptive target and lip sync (`docs/performance.md`, M7).

## Preview

`GET /api/v1/preview.jpg` → `image/jpeg`, the newest frame at `BROWSER_PREVIEW_WIDTH` and JPEG quality `BROWSER_PREVIEW_QUALITY` (75; also for the WebSocket preview), composited over a mid-grey checkerboard where transparent. The preview is made after the request arrives (up to 100 ms); only when none comes in time is the last one sent (503 before the first paint).

## Widgets

No token (the page asks for it). SPEC §10.6.

`GET /widgets` → `[{"id":"interaction","title":"Browser interaction","params":{"type":"object","properties":{}},"min_size":{"w":640,"h":400},"version":"1.6.0"},{"id":"ograf","title":"OGraf graphics","params":{"type":"object","properties":{"layers":{"type":"string",…}}},"min_size":{"w":640,"h":480},"version":"1.6.0"}]`, with `Access-Control-Allow-Origin: <Origin>` when `WIDGET_FRAME_ANCESTORS` lists that origin (or `*`) and always `Vary: Origin`. Other methods: 405.

`GET /widget/interaction[?theme=dark|light|transparent]` and `GET /widget/ograf[?theme=…&layers=1,2]` → the UI page with only the interaction window, or the Graphics tab's preview, layers and form (only the listed layers; no library, upload or delete; `docs/ograf.md` §8), `Content-Security-Policy: frame-ancestors <WIDGET_FRAME_ANCESTORS>`, no `X-Frame-Options`. A bad `theme`: 400; another id: 404. Other query parameters are ignored.

## NMOS

`GET /api/v1/nmos` → `{"registered":true,"node_id":"…","device_id":"…","domain_id":"…","senders":{…as in status…}}`

## Configuration

`GET /api/v1/config`

```json
{"settings":[{"key":"BROWSER_FORMAT","value":"1080p50","default":"1080p50","source":"env","restart":true,"secret":false,
              "description":"Video format"}, …],
 "file":"/config/config.json"}
```

`source` is `env`, `file` or `default`. A secret's `value` is `""` and `set` tells whether it has one.

`PUT /api/v1/config` with `{"KEY":"value", "OTHER":null}` writes the file layer (`null` removes the key; an empty value means not set) and answers `{"restart_required":["KEY"]}`. Keys set by the environment cannot be changed here (409).

`GET /api/v1/config/env` → `text/plain` `KEY=value` lines (secrets omitted).

`GET /api/v1/config/export` → the config document (SPEC §11): `{"version":1,"settings":{…},"source":{…},"presets":[…],"senders":{…}}`.
`POST /api/v1/config/import` with that document → `{"restart_required":[…]}`. `senders` is ignored: only IS-05 switches a sender.

## WebSocket `/api/v1/events`

Server → client only: `{"type":"status",…}` (4 Hz), `{"type":"dialog","kind":"alert","message":"…","result":"dismissed"}`, `{"type":"console",…}`, `{"type":"page","state":"loaded","url":"…","title":"…"}`, `{"type":"event","data":<object from window.mxlBrowserSource.post>}`, `{"type":"ograf","layers":[…as /api/v1/ograf/layers…]}` (on connect and on every layer change).

## WebSocket `/api/v1/interact`

The interaction protocol of SPEC §7.2 (schema there).

Client → server (JSON text frames):

```json
{"type":"hello","client":"ui","protocol":1}
{"type":"interact","enable":true,"take":false}
{"type":"pointer","action":"move","x":0.42,"y":0.31,"modifiers":[],"seq":17}
{"type":"pointer","action":"down","x":0.42,"y":0.31,"button":"left","clicks":1,"modifiers":["shift"],"seq":18}
{"type":"pointer","action":"up","x":0.42,"y":0.31,"button":"left","clicks":1,"seq":19}
{"type":"pointer","action":"leave","x":0,"y":0}
{"type":"wheel","x":0.5,"y":0.5,"dx":0,"dy":-120,"modifiers":[]}
{"type":"key","action":"down","code":"KeyA","key":"a","modifiers":[],"repeat":false,"seq":20}
{"type":"key","action":"up","code":"KeyA","key":"a","modifiers":[]}
{"type":"text","text":"Grüezi 你好"}
{"type":"ime","action":"composition","text":"にほ","selection":[2,2]}
{"type":"ime","action":"commit","text":"日本"}
{"type":"focus","focused":true}
{"type":"preview","fps":25}
{"type":"preview"}
```

Server → client:

```json
{"type":"state","interact":{"enabled":true,"controller":"self","expires_in_s":118},
 "page":{"url":"…","title":"…","loading":false,"error":"","can_go_back":false,"can_go_forward":false},"render":{"mode":"gpu","format":"1080p50","width":1920,"height":1080}}
{"type":"ack","seq":18,"grain":123456789}
{"type":"cursor","cursor":"pointer"}
{"type":"dialog","kind":"confirm","message":"Sure?","result":"cancelled"}
{"type":"console","level":"error","message":"…","source":"…","line":3}
{"type":"error","code":"not_controller","message":"interaction is off for this session"}
```

Binary frames: 8-byte little-endian grain index, then a JPEG (the preview), at `BROWSER_PREVIEW_FPS`. `preview` sets this session's rate: up to 25 while it controls the page, else up to `BROWSER_PREVIEW_FPS`; without `fps` it goes back to `BROWSER_PREVIEW_FPS`. Losing control drops the rate to at most `BROWSER_PREVIEW_FPS`. The UI asks for 25 while it controls the page. A client that does not keep up misses preview frames (never text messages); one that reads nothing for 5 s is closed. Flow control: a client that sends `{"type":"preview_ack"}` for each binary frame it receives has at most 2 previews unanswered, so a proxy on the path cannot hold seconds of them (the UI does this); one that then answers nothing for 5 s is closed. `preview_ack` is not counted against the input limit. Schema: `docs/interact.schema.json`. `controller` is `self`, `other` or `none`. Input without control answers `error` `not_controller`. Coordinates are 0…1 of the picture. Wheel deltas are pixels with the DOM sign (positive `dy` scrolls down). A `down` focuses the page; the buttons that are down ride on every `move` until their `up` (a drag selects text), and `leave` or the end of control sends the `up` of a button still down.

## DevTools (`BROWSER_DEVTOOLS=true` only)

`GET /devtools/json/list`, `GET /devtools/json/version`, the frontend under `/devtools/…`, and the page WebSocket `/devtools/page/<id>` proxied to CEF on `127.0.0.1:BROWSER_DEVTOOLS_PORT`. The UI opens `/devtools/inspector.html?ws=<host>/devtools/page/<id>` (the `devtoolsFrontendUrl` in `/devtools/json/list` already points there). When DevTools is off, every `/devtools/…` path answers 404.
