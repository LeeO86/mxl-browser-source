# mxl-browser-source — Specification

Status: v0.9 (implemented in this repository; spike results folded in, deviations in IMPLEMENTATION_PLAN.md)
Repository: `LeeO86/mxl-browser-source`
Sibling projects this spec aligns with: `LeeO86/mxl-multiviewer`, `LeeO86/mxl-test-player`, `LeeO86/mxl-webrtc-monitor`, `LeeO86/mxl-decklink`, and the (private) platform repository
Functional inspiration: the OBS Browser Source and its "Interact" window (`obsproject/obs-browser`), the CasparCG HTML producer and its template API (`CasparCG/server`, `src/modules/html`)

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are used as in RFC 2119.

The platform guideline for media functions G1–G14 ("contract v1.0.0") and the follow-ups after the v1 releases apply in full. Where this document and the guideline disagree, the guideline wins; §20 lists every such conflict. Statements marked **(spike)** are not proven for the pinned CEF version and are settled by the spikes in §19 before the code depends on them.

---

## 1. Purpose and scope

`mxl-browser-source` renders one web page offscreen with the Chromium Embedded Framework (CEF) and writes it as MXL flows: a video flow (with an optional key), and an audio flow. It registers as an NMOS node, and its senders are routed with IS-05 like every other media function (nmos-crosspoint, the platform's production-up). An operator controls and interacts with the page from the function's web UI, like the "Interact" window of the OBS Browser Source: a live preview, mouse and keyboard on the page, URL, reload, CSS and JavaScript injection, zoom. A small HTTP API drives HTML graphics templates the way CasparCG does (`play`, `stop`, `next`, `update`).

Design principles:

1. **House time drives the page.** The function, not Chromium, decides when a frame is made: one external BeginFrame per MXL grain index (TAI), one grain per index. A page that is late never stalls MXL; the last frame is repeated and counted.
2. **No screen capture.** Windowless (offscreen) CEF only. No Xvfb, no VNC, no window grabbing **(spike S3 confirms no X server is needed)**.
3. **Standards on the control surface.** IS-04/IS-05 with BCP-007-03 (MXL transport) through nmos-cpp, a static registry, IP literals only.
4. **The siblings' conventions.** Settings, ports, health, metrics, shutdown, image tags and docs follow the multiviewer and the test player.
5. **Safe by default.** Interaction off until an operator turns it on, DevTools off, popups, downloads and permissions denied, a URL policy, no secrets in logs.
6. **Crash isolation.** One browser source per process and per pod (§2.3).

v1 scope and later stages:

| Item | v1 | Later |
| --- | --- | --- |
| Sources per process | 1 | – (more instances = more pods, §2.3) |
| Formats | progressive 720p50, 1080p25, 1080p29.97, 1080p50, 1080p59.94 | 1080i50/1080i59.94 (v1.1, §5.6); 2160p50/59.94 (stage 3, needs the GPU conversion path) |
| Key | `off`, `v210a`, `fill_key` | – |
| Audio | 0, 2, 8 or 16 channels, float32 48 kHz | – |
| Rendering | GPU (ANGLE on NVIDIA) and software | GPU shared texture without readback (§5.5) |
| Conversion | CPU, scalar reference + AVX2 | CUDA from a shared texture (stage 3) |
| Control | web UI, interaction WebSocket, REST, template API | IS-07 tally into the page; OBS-websocket/AMCP compatibility |
| Inputs | none | an MXL flow as page background or `<video>` source |

Out of scope: compressed outputs (route to mxl-webrtc-monitor or mxl-srt-gateway), user authentication beyond an optional token, DNS-SD, ST 2110 (route through mxl-st2110-gateway), recording.

## 2. Architecture

### 2.1 Overview

```mermaid
flowchart LR
  subgraph op[Operator]
    UI[Web UI<br/>preview + interact]
    Ctl[Controller / automation<br/>REST, template API]
  end
  subgraph pod[mxl-browser-source pod]
    WEB[HTTP + WebSocket server<br/>WEB_PORT]
    SRC[Source manager<br/>URL, CSS/JS, policies]
    CEF[CEF browser process<br/>windowless, external BeginFrame]
    SUB[CEF subprocesses<br/>renderer, GPU, utility]
    TICK[TAI tick thread<br/>BeginFrame + grain commit]
    CONV[Converter<br/>BGRA to v210 / key / preview]
    AUD[Audio FIFO +<br/>async resampler]
    NMOS[nmos-cpp node<br/>NMOS_PORT]
    DT[DevTools proxy<br/>off by default]
  end
  subgraph mxl[MXL domain on tmpfs]
    V[(Video flow<br/>v210 / v210a)]
    K[(Key flow<br/>fill_key)]
    A[(Audio flow<br/>float32)]
  end
  REG[(NMOS registry)]
  XP[nmos-crosspoint /<br/>production-up]
  CONS[MV, MON, FlowXer,<br/>decklink, gateways]

  UI <--> WEB
  Ctl --> WEB
  WEB --> SRC --> CEF
  WEB <--> DT --> CEF
  CEF <--> SUB
  TICK -- SendExternalBeginFrame --> CEF
  CEF -- OnPaint BGRA --> CONV --> TICK
  CEF -- OnAudioStreamPacket --> AUD --> TICK
  TICK --> V & K & A
  CONV -- JPEG --> WEB
  NMOS <--> REG
  XP -- IS-05 --> NMOS
  V & K & A --> CONS
```

### 2.2 Components and threads

| Thread | Work | Must not |
| --- | --- | --- |
| main = CEF UI thread | `CefRunMessageLoop`; all `CefBrowserHost` calls (BeginFrame, the internal frame clock's anchor, input, navigation, zoom); CEF handlers (`OnPaint`, load, dialogs, popups) | block on MXL, disk or the network |
| tick (TAI) | sleeps to each grain index, commits grain k, posts the BeginFrame for k+1 to the UI thread (external frame clock) or asks for an anchor when the internal clock's phase is off, writes audio samples, watchdog | wait for CEF; it only takes what is ready |
| converter | BGRA copy → v210 fill, key plane or key flow, preview downscale; `BROWSER_CONVERT_THREADS` bands of rows on a pool | allocate per frame |
| audio (CEF's) | `OnAudioStreamPacket` → lock-free FIFO | resample or touch MXL |
| preview | JPEG of the downscaled frame at `BROWSER_PREVIEW_FPS` | run when no client watches |
| HTTP/WebSocket | UI, REST, interaction, events, DevTools proxy | call CEF directly (it posts tasks to the UI thread) |
| nmos-cpp | node, registration, IS-05 | – |

`OnPaint` copies the buffer (it is valid only during the call) into one of three BGRA buffers and returns. Only the newest complete paint is kept. Locks are never held across a CEF call, an MXL call or I/O. The tick thread runs `SCHED_FIFO` (priority 10) when the process may, otherwise at normal priority with a one-time warning (as Strom does); the converter and its pool run `SCHED_FIFO` 9, below the tick (1.3.0; `BROWSER_REALTIME=false` keeps both at normal priority). The process runs as uid 1000, so `--cap-add SYS_NICE` alone gives it nothing (the capability is not effective for a non-root user, `CapEff` 0 on the lab); what works is `RLIMIT_RTPRIO` ≥ 10: `--ulimit rtprio=10` with Docker, `ulimits: {rtprio: 10}` in Compose; in Kubernetes the container runtime's default rlimits (for example containerd's `default_runtime` ulimits or a CRI-O `default_ulimits = ["rtprio=10:10"]`). Recommended for every deployment; the warning `tick_priority_normal` says when it is missing.

### 2.3 Process model and instances

- One process per browser source. The process starts CEF with a separate helper executable (`mxl-browser-source-helper`) as `browser_subprocess_path`, so renderers do not run the main binary's static initialisation (nmos-cpp, Boost). CEF spawns renderer, GPU and utility processes inside the container.
- **One pod (or one Compose service) per browser source.** Reasons: a renderer or GPU-process crash, a memory leak in a page, or a hung page affects only one output; each instance has its own NMOS node, readiness and restart; the scheduler and the GPU time-slicing count each instance; resource limits are per page. Cost: about 300–600 MB of RAM per instance for the CEF processes (to be measured), shared image layers.
- Alternatives, not chosen: (a) several `CefBrowser`s in one process — less memory, but one GPU-process crash or `CefShutdown` takes all outputs down, and the NMOS and readiness model gets one node for unrelated outputs; (b) one pod with several processes — isolation of processes but not of restarts, probes or limits.
- `mallinfo` shim: the Spotify CEF builds call the legacy `mallinfo()`, whose `int` fields overflow when a process passes 2 GiB and trip a Chromium `CHECK()` (seen as SIGILL, exit 132, after hours or weeks in Strom). The image MUST preload a shim that returns zeros (`LD_PRELOAD`, Strom `docker/gstcefsrc/mallinfo_shim.c`) and pass `--disable-features=BackgroundTracing`.

### 2.4 Timing model

Definitions: P is the grain period of the format, T(k) the TAI start of grain index k (`mxlGetNsUntilIndex`, `mxlIndexToTimestamp`), ε a scheduling margin (default 1 ms). Media-path time is TAI only; the UTC offset is never added or removed.

The tick thread runs once per index:

1. Sleep until T(k) + ε.
2. **Commit grain k.** If a converted frame waits (the frame pipeline below), copy the oldest into MXL grain k (`mxlFlowWriterOpenGrain`, all slices valid, `CommitGrain`) for the video flow, and the key flow in `fill_key`. If no paint arrived, commit the last converted frame again and count it: `repeated_grains_total{reason="late"}` for a ready page (unchanged or late), `{reason="hold"}` while the page is loading, crashed or hung (§13).
3. **Write audio** samples for the interval of grain k (§6).
4. **Request the next frame:** post one `SendExternalBeginFrame()` to the UI thread, on every tick (none while the renderer is gone). With the internal frame clock (below) the tick sends none; Chromium paces the page itself.
5. If the thread woke after T(k+1), the indexes in between are committed as repeats and counted as `missed_grains_total` (the writer never leaves a gap in the ring).

Spike S2 (IMPLEMENTATION_PLAN.md §2) settled the BeginFrame semantics of CEF 144: one BeginFrame gives exactly one `OnPaint` when the page changed and none when it did not, and `Invalidate(PET_VIEW)` produces an immediate extra paint of the current frame. So there is no `Invalidate` per frame and no "outstanding BeginFrame" state: a static page never answers, which an outstanding rule would mistake for a stall. `Invalidate` is sent only after a load, a resize and a source change, so that a static page paints once.

Consequences:

- Exactly one BeginFrame per grain index. The page's `requestAnimationFrame` runs once per BeginFrame (spike S2: 1225 callbacks for about 1250 BeginFrames), so its timestamps and CSS animations advance in steps of P: animations are frame-locked to house time.
- Latency from the page state to MXL is one period (BeginFrame at about T(k−1), grain at T(k)) plus the conversion, plus one period while the frame pipeline holds a frame, plus the video delay of §6.
- **Frame pipeline (1.3.0, `BROWSER_FRAME_PIPELINE`, default 1).** Up to two converted frames wait and each tick commits the oldest. A paint that misses its tick (Chromium paints a busy page at its display deadline, 17–20 ms after the BeginFrame; with the copy and the conversion it is ready 23–28 ms after it) is shown at the next tick instead of being replaced by the following paint, and the frame behind it waits one period. The latency is one period more while a frame waits (most of the time once a page has been late once), never more than two; the automatic video delay counts one. Lab (docs/performance.md): held frames with 2–8 animated layers from about 1 % to 0. With `BROWSER_FRAME_PIPELINE=0` (1.2.0) only the newest paint is kept: a late paint repeats the previous frame for one grain and is then replaced (a held frame and a skipped one).
- **Late paint:** a converted frame that is replaced before a tick takes it counts in `late_paints_total` (with the pipeline only when a third frame arrives before the tick). A paint belongs to the newest BeginFrame the UI thread dispatched before it (both run on that thread); `paint_latency_seconds` measures from that BeginFrame's post, and the trace `GET /api/v1/debug/frame-trace` (§10.3) has every step per grain: BeginFrame posted and sent, `OnPaint` and its copy, conversion start and end, commit.
- `windowless_frame_rate` is set to the format's rate (rounded up); with `external_begin_frame_enabled` it only caps internal scheduling.
- **Frame clock (1.3.0, `BROWSER_FRAME_CLOCK`, default `internal`).** `external` is the model above (and 1.2.0): one `SendExternalBeginFrame()` per grain. In CEF 144 that call has defects that no buffering on our side can hide (CEF issue #4311, fix proposed in PR #4312): the BeginFrame's frame time is the time of the UI-thread call (so it carries the dispatch jitter), its deadline is null (the compositor does not wait for the main thread's frame), its interval is fixed at 1/60 s whatever the house rate, and a BeginFrame sent while the previous one is unacknowledged is dropped. A `<video>` chooses its frame for `[frame_time + interval, frame_time + 2·interval]`, so with a 16.7 ms window and a jittered frame time a 25 or 50 fps video can show a steady repeat/skip pattern on 50 Hz. `internal`, the default since the M6 lab measurements (docs/performance.md: no held frames, no content repeats or skips and no frames dropped by Chromium on 25p and 50p video, where `external` drops 12–15 % at 50p), is the model of OBS, CasparCG and gstcefsrc plus a phase lock they do not have:
  - `external_begin_frame_enabled = false`, `windowless_frame_rate` = the house rate; Chromium's own BeginFrame source runs with the right interval, exact frame times and real deadlines, and the tick sends no BeginFrames.
  - **Phase lock.** CEF sets the compositor's vsync timebase to `base::TimeTicks::Now()` whenever `SetWindowlessFrameRate()` runs (`CefRenderWidgetHostViewOSR::SetFrameRate`), and viz's delay-based BeginFrame source ticks at timebase + n·interval. So the UI thread calls it at T(k+1) + φ (`BROWSER_FRAME_CLOCK_PHASE_MS`, default 0; the task is posted about 3 ms early and spins to the time; a task that runs more than 0.3 ms late does nothing and is tried at the next grain) and every later BeginFrame lands at T(n) + φ. Chromium's clock is `CLOCK_MONOTONIC`, which runs at the rate of `CLOCK_TAI` on Linux (adjtimex slews both; only steps separate them): the phase error is the anchor's own error plus the change of TAI − `CLOCK_MONOTONIC` since then, read every grain (the tightest of three reads). It is **modelled, not measured**: nothing reads when Chromium's BeginFrames actually run, so a compositor that moved its timebase on its own is not seen. Beyond 1 ms on 3 grains in a row (one reading can be a preemption between the clock reads) the clock is anchored again; it is also anchored after the browser is created and after every page load (a new renderer view starts its own timebase). Metrics `frame_clock_phase_error_seconds`, `frame_clock_locks_total{reason}`; the trace has an `anchor` event.
  - Paints are mapped to grains by arrival, through the same frame pipeline: each tick commits the oldest of up to two converted frames, or repeats the last (counted as today). A paint's BeginFrame time is the newest T(n) + φ before it (`paint_latency_seconds`, the trace).
  - Only integer rates: Chromium's frame rate is an `int` and its period whole microseconds. 1080p59.94 and 1080p29.97 keep external BeginFrames and log `frame_clock_fallback`.
  - What changes against `external`: there is no longer exactly one BeginFrame per grain by construction, but in practice there is (both clocks run at the same rate); `requestAnimationFrame` still runs once per house period. `nextVisibleIndex` (interaction) counts from Chromium's newest BeginFrame.
- 59.94/29.97 use the MXL rational rate; index arithmetic is MXL's (128-bit rounding as in the multiviewer).

### 2.5 Latency budget (1080p50, targets)

| Step | Budget |
| --- | --- |
| BeginFrame posted → `OnPaint` (GPU mode, typical graphics page) | ≤ 12 ms (p95) |
| `OnPaint` copy (8.3 MB) | ≤ 1 ms |
| Conversion BGRA → v210 + key (AVX2) | ≤ 2 ms on an i9-9900K |
| Commit into MXL | ≤ 1 ms |
| Operator click → visible in a grain | ≤ 150 ms on the lab network, including the WebSocket and one period |

## 3. Technology and build

- C++20, CMake ≥ 3.24, Ninja, GCC ≥ 12. Warnings `-Wall -Wextra`; a clean build is the lint signal.
- **CEF pin: `144.0.21+g4f5b28c+chromium-144.0.7559.248`**, Linux x64 "minimal" binary distribution from `cef-builds.spotifycdn.com`, checked against its published SHA-1 and a SHA-256 recorded in `IMPLEMENTATION_PLAN.md`. Why this version:
  1. It is the version Strom runs in containers on the lab hosts (LeeO86/strom `docker/gstcefsrc/Dockerfile`), with known workarounds (mallinfo shim, GPU-process flags, NSS CA import, cache cleanup). The siblings' experience applies directly.
  2. It is newer than CEF 124 (Chromium build 6367), whose accelerated-paint API reports dma-buf planes on Linux (`obs-browser` `browser-client.cpp` uses it behind `ENABLE_BROWSER_SHARED_TEXTURE`), so the later shared-texture stage needs no version jump.
  3. `external_begin_frame_enabled` and `SendExternalBeginFrame()` (no arguments) exist and are used by `obs-browser` (`BROWSER_EXTERNAL_BEGIN_FRAME_ENABLED`).
  - The pin is in exactly two places (`docker/Dockerfile` build arg and `.github/workflows/ci.yaml`, "keep in sync"). A CEF upgrade is its own pull request that passes the frame-accuracy, A/V, crash and soak tests (§17). Because pages are web content, CEF MUST be upgraded at least every three months for Chromium security fixes (§14).
  - The Spotify builds have no proprietary codecs: H.264/AAC in a page's `<video>` does not play; VP8/VP9/AV1/Opus do. Documented in the README.
- **MXL** `dmf-mxl/mxl` at `218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7`, fetched by the full SHA (an abbreviated SHA broke FlowXer's release), `-DMXL_ENABLE_FABRICS_OFI=OFF`, built with vcpkg as in the multiviewer. Public C API only.
- **nmos-cpp** at `fe303849527394b03bdedc8f161f377fe458bb62`, as all siblings. No hand-built IS-04 JSON (the test player and the color corrector both failed the platform that way).
- Other libraries: libsamplerate (BSD-2-Clause, variable-ratio resampling), stb_image_write (JPEG preview, as the multiviewer), picojson, doctest. The HTTP and WebSocket server is the siblings' own small server (`src/ops/httpserver.*`).
- Web UI: Vue 3 + Vite, built into one HTML file and embedded in the binary (`cmake/EmbedFile.cmake`); no CDN.
- CPU target: the binary MUST run on x86-64-v2; AVX2 kernels live in their own translation units compiled with `-mavx2` and are chosen at runtime (bobi nodes have AVX2 only, the lab Xeon has AVX-512; Strom crashed with SIGILL after a CI build used AVX-512).
- Base images: `ubuntu:24.04` for build and runtime (CEF built for one Ubuntu release crashed on another in Strom).
- Layout: `src/{app,cef,config,convert,audio,mxlio,nmos,ops,ui,util}/`, `helper/`, `tests/{unit,integration,pages,tools,nmos}/`, `web/`, `deploy/`, `docker/`, `docs/`, `third_party/`.
- Licence: MIT (`LICENSE`), like seven of the nine siblings. `THIRD_PARTY_NOTICES.md` lists CEF (BSD-3-Clause), Chromium's third-party licences (`credits.html` from the CEF distribution, shipped in the image), the fonts, libsamplerate, stb.

## 4. Browser source

### 4.1 Source model

The source document (in `config.json`, §11) holds the page and its presentation:

| Field | Default | Meaning |
| --- | --- | --- |
| `url` | `https://templates.local/blank.html` | page to show |
| `background` | `transparent` | `transparent` or `#RRGGBB`; CEF `background_color` and the page background |
| `zoom` | `1.0` | page zoom factor (`SetZoomLevel(log(zoom)/log(1.2))`) |
| `device_scale_factor` | `1.0` | `GetScreenInfo`; the view rect is the raster divided by it |
| `css` | `""` | injected as a `<style>` element after every load (as obs-browser) |
| `js` | `""` | executed after every load |
| `user_agent_suffix` | `mxl-browser-source/<version>` | appended to Chromium's user agent |
| `reload_interval_s` | `0` | periodic reload, 0 = off |
| `audio` | `true` | capture the page's audio (false = silent flow) |
| `mode` | `page` | `page`: show `url`; `ograf`: show the built-in OGraf renderer with 8 layers (§4.6), `url` kept but not shown |
| `presets` | `[]` | named sets of the fields above, one click in the UI |

Changing the document through the UI or the API applies at once (navigation, injection, zoom) and is saved atomically. The raster size is the format's (§5.6); the page does not choose it.

### 4.2 Local templates

Files under `BROWSER_TEMPLATES_DIR` (default `/config/templates`) are served to the browser at `https://templates.local/…` by a CEF scheme handler (no network, no `file://`). The image ships `blank.html`, `bars.html` and the test pages of §17. `GET /api/v1/templates` lists the files. Upload through the UI is a later feature.

### 4.3 Page lifecycle

- Load: `OnLoadStart`, `OnLoadEnd` (inject CSS, then JS, then queued template calls), `OnLoadError` (state `error`, reason, `page_loads_total{result}`).
- While loading or in error, the output follows `BROWSER_ON_PAGE_ERROR`: `hold` (last frame, default), `transparent`, `black`, or `slate` (the built-in `error.html` with the reason).
- Navigation policy (§14.3) is checked in `OnBeforeBrowse` and for sub-resources in `OnBeforeResourceLoad`.
- Reload, stop, back, forward (`GoBack`/`GoForward`; `OnLoadingStateChange` gives `can_go_back`/`can_go_forward` in the page state), clear cache (`ExecuteDevToolsMethod("Network.clearBrowserCache")`, no open DevTools port needed) and clear cookies are API calls.

### 4.4 Template control (CasparCG style)

`POST /api/v1/template/{verb}` calls a function in the page's main frame with `CefFrame::ExecuteJavaScript`:

| Verb | Body | Call in the page |
| --- | --- | --- |
| `play` | – | `play()` |
| `stop` | – | `stop()` |
| `next` | – | `next()` |
| `update` | `{"data": <string or object>}` | `update(data)`; an object is passed as a JSON string, as CasparCG passes its template data string |
| `remove` | – | `remove()` if defined |
| `invoke` | `{"function": "name", "args": [...]}` | `name(...args)`; the name MUST match `^[A-Za-z_$][A-Za-z0-9_$.]*$` |

Calls before `OnLoadEnd` are queued and run after injection, in order (CasparCG does the same). Calls are fire-and-forget (HTTP 202); errors show up as console messages (`OnConsoleMessage`, `GET /api/v1/console`, `console_messages_total{level}`). A page MAY report results through `window.mxlBrowserSource.post(obj)` (a `CefMessageRouter` binding), which the function forwards as an `event` on `/api/v1/events`.

### 4.5 Popups, dialogs, downloads, permissions

| Event | Behaviour | Metric / event |
| --- | --- | --- |
| `window.open`, `target=_blank` (`OnBeforePopup`) | blocked (`BROWSER_POPUPS=block`, default) or opened in the same browser (`same_window`) if the URL passes the policy | `popups_blocked_total`, UI event |
| `alert` (`OnJSDialog`) | dismissed at once | `js_dialogs_total{type="alert"}`, UI event with the text |
| `confirm` | answered with `BROWSER_CONFIRM_DIALOGS` (`cancel` default, `accept`) | same |
| `prompt` | cancelled | same |
| `beforeunload` | leave allowed | same |
| downloads (`CanDownload`) | denied | `downloads_blocked_total` |
| camera, microphone, geolocation, notifications, clipboard read, MIDI (`OnRequestMediaAccessPermission`, `OnShowPermissionPrompt`) | denied | `permission_denied_total{type}` |
| file chooser (`OnFileDialog`) | cancelled | event |
| WebAuthn: passkeys, security keys, a phone by QR code | hidden (`BROWSER_WEBAUTHN=false`, default): no `PublicKeyCredential` | – |
| context menu | empty model | – |
| print | ignored | – |

No dialog ever waits for an operator: the output MUST NOT stall on a modal.

WebAuthn needs Chromium's own dialog (passkey picker, security key prompt, the QR code for a phone), which only the Chrome runtime shows, in a native window; windowless CEF (always Alloy style) cannot show it and the container has no authenticator. A request would wait until its timeout, and a sign-in page that offers a passkey (Microsoft Entra ID behind a corporate proxy) hangs. Hidden (`disable-blink-features=WebAuth`), sign-in pages that check for `PublicKeyCredential` offer their other methods: Authenticator push, a code, a password (Entra's "Sign-in options" then lack "Face, fingerprint, PIN or security key"). A page that calls `navigator.credentials` with `publicKey` without checking still waits until its own timeout. `BROWSER_WEBAUTHN=true` restores Chromium's default. A sign-in survives restarts only with `BROWSER_PROFILE=persistent`; a tenant that allows passkeys only cannot sign in here.

`permission_denied_total` counts only the requests Chromium passes to the handler. In CEF 144 geolocation, notifications, clipboard read and MIDI are already `denied` in the profile before any request, so Chromium refuses them itself and they are not counted. Camera and microphone reach the handler only when a capture device exists.

### 4.6 OGraf (1.3.0)

The function hosts EBU OGraf v1 graphics. [`docs/ograf.md`](docs/ograf.md) is the normative design (renderer, library, Server API, UI, security, tests); this section is the summary.

- **Mode:** the source field `mode` (§4.1). `page` is today's behaviour and stays the default. `ograf` shows the renderer page `https://ograf.local/renderer/`, served from the binary: 8 full-raster same-origin iframes, one per layer, layer 8 on top. One CEF browser and one page per process stay (§2.3), and one BeginFrame still drives every layer, so the timing model of §2.4 is unchanged. Leaving `ograf` while a layer holds a graphic answers 409 unless the request has `?force=true`. In mode `ograf` the template API (§4.4), `navigate`, `back` and `forward` answer 409; nothing switches the mode on its own.
- **Actions** go into the page as `Runtime.evaluate` with `awaitPromise` (the DevTools method of the renderer probe), so the API answers with the graphic's own result. A graphic that throws: 550; one that does not settle within `BROWSER_OGRAF_ACTION_TIMEOUT_MS`: 504; no renderer page: 409 (kept on purpose, `docs/ograf.md` §6 "Error codes").
- **Layer state** (`empty`, `loading`, `ready`, `on`, `stopped`, `error`, the step, the merged data) is kept by the function and saved in `<state>/ograf-layers.json`. After a renderer crash or hang (§13) every layer is restored at its step without animation; after a process restart the layers come back loaded, not played.
- **Library:** `BROWSER_OGRAF_DIR` (default `<state>/ograf`). `POST /api/v1/ograf/graphics` takes a ZIP (streamed to disk, up to `BROWSER_OGRAF_UPLOAD_MAX_MB`, 4× unpacked, 10 000 entries, no symlinks or `..`), validates every manifest against the embedded v1 schemas (JSON Schema 2020-12, jsoncons) and accepts or refuses the ZIP as a whole. The same `id` replaces a graphic; a layer keeps the old package until it is cleared. Packages are served to the renderer at `https://ograf.local/packages/…` without network.
- **Network:** in mode `ograf` the renderer and graphics may load only from `ograf.local` (`BROWSER_OGRAF_NETWORK=local`, default); `any` applies the URL policy of §14.3, a host list allows those hosts on top. Refused requests count as `navigation_blocked_total{reason="ograf_local"}`. `renderCharacteristics.accessToPublicInternet` follows the setting.
- **Server API:** OGraf Server API v1 at `/ograf/v1` on `WEB_PORT`: renderer `main`, render targets `{"layer": 1…8}`, graphics list, manifest, thumbnail and delete, load, play, stop, update, custom actions and clear. Same token rule as `/api/v1`. CORS only for `BROWSER_OGRAF_CORS_ORIGINS`. Interop checked against `server-api.yaml` and SuperFlyTV's `ograf-server` controller (`docs/ograf.md` §6).
- **UI:** the Graphics tab (preview, layers, schema form with the GDD types, custom actions, library) and the widget `ograf` (§10.6).
- **Security:** graphics are code with the power of `/api/v1/source/execute` (§14): upload and delete sit behind the same token and are logged with the client address.

## 5. Video pipeline

### 5.1 Paint path

v1 uses `OnPaint` (CPU BGRA buffer), also in GPU mode, where Chromium rasterises and composites on the GPU and reads the frame back. Decision and reasons:

- Linux shared textures arrive as dma-buf planes with DRM modifiers. Importing them into CUDA needs EGL interop (`EGLImage` → `cuGraphicsEGLRegisterImage`), and `obs-browser` already needs a workaround for invalid modifiers under X11. That path is not proven on NVIDIA A4000/L4 with this CEF version and becomes stage 3 after a spike (S5).
- The siblings' fastest proven conversion is on the CPU (color corrector: whole v210 path in AVX2, 0.7 ms per 1080p frame on a CI runner, bit-exact). The paint already is in CPU memory, so CUDA would add an upload and a download over PCIe (the A16 lab GPUs have only a x4 link).
- 1080p50 BGRA is 415 MB/s of readback, well within the budget; 2160p50 (1.66 GB/s plus conversion) is the reason the shared-texture path exists as stage 3.

### 5.2 Colour conversion

- Input: 8-bit BGRA, **premultiplied** alpha as delivered by CEF **(spike S2 confirms)**, sRGB-encoded R'G'B' treated as BT.709 R'G'B' (no linearisation, as broadcast graphics systems do).
- Fill:
  - `key_mode=off`: the page composited over `background` (premultiplied values over black when transparent).
  - `key_mode=v210a` or `fill_key`: **straight** fill by default (`BROWSER_FILL=straight`: c = min(255, round(c·255/a)) for a > 0, 0 for a = 0), `premultiplied` selectable (shaped fill). Straight is the convention of the test player and the multiviewer.
- Matrix BT.709, limited range, 10 bit: Y' = 0.2126 R' + 0.7152 G' + 0.0722 B'; Cb = (B' − Y')/1.8556; Cr = (R' − Y')/1.5748; Y10 = 64 + 876·Y', C10 = 512 + 896·C, rounded half away from zero, clamped to 4…1019 (v210 reserves 0–3 and 1020–1023).
- 4:2:2: chroma co-sited with the even pixel, low-pass `[1 2 1]/4` over the full-resolution chroma (edges clamped), computed in fixed point.
- The scalar reference (`src/convert/reference.cpp`) defines every rounding; the AVX2 kernels MUST produce identical bytes (unit tests on rasters 6…3840 px wide, all key modes, random and edge values), as in the color corrector.
- Colorimetry in the flow definition: `BT709`, transfer `SDR`, limited range.

### 5.3 v210 and key formats

- v210: 6 pixels per 16 bytes, row stride `ceil(width/48)·128` bytes (the webrtc-monitor read 1280-wide sources with the wrong stride until 1.0.1).
- `v210a`: the v210 fill plane followed by a 10-bit alpha plane, three samples per 32-bit word, `ceil(width/3)·4` bytes per line, full range 0…1023 (A10 = round(a·1023/255)), straight; flow `media_type` `video/v210a` with component `{"name":"A","bit_depth":10}`. The layout is the one mxl-decklink writes and mxl-multiviewer reads.
- `fill_key`: two `video/v210` flows. The key flow carries alpha as luma, legal range (Y10 = round(64 + 876·a/255), Cb = Cr = 512). Fill and key are written with the same grain index in the same tick.
- tmpfs cost (200 ms history, 1080p50): v210 53 MB, v210a 85 MB, fill_key 106 MB.

### 5.4 Frame repeat and hold

The last converted grain buffers are kept. A repeat copies them into the new grain; nothing is converted again. During `hold` (§4.3, §13) the output keeps that frame; `transparent`, `black` and `slate` replace it.

### 5.5 Render modes (GPU and software)

`BROWSER_RENDER=auto|gpu|software` (default `auto`):

- `gpu`: Chromium with ANGLE on the NVIDIA GPU. CEF 144 rejects `--use-gl=egl` (Strom). Spike S1 chose ANGLE on EGL without X: `--ozone-platform=headless --use-gl=angle --use-angle=gl-egl --enable-gpu-rasterization --ignore-gpu-blocklist`, with the glvnd vendor file `10_nvidia.json` in the image (the container toolkit injects the library but not the file; without it EGL silently falls back to llvmpipe). ANGLE on Vulkan rendered, but answered 29 of 1000 BeginFrames with no or two paints.
- `software`: `--disable-gpu --disable-gpu-compositing --use-gl=disabled` (with `--disable-gpu` alone Chromium still starts a GPU process that probes the driver and crashed in Strom). Documented fallback, not normal operation: it costs CPU per animated page and is the mode for hosts without a GPU and for CI.
- `auto`: `gpu` when a GPU is visible (`/dev/nvidia*` and `libcuda`/`libEGL_nvidia` load), else `software` with the warning `render_software_fallback` and the metric `render_mode{mode="software"} 1`.
- The process MUST report the mode Chromium really uses, not only the requested one. `SystemInfo.getInfo` belongs to the browser target, which `ExecuteDevToolsMethod` does not reach; after the first load the process asks the page instead (`Runtime.evaluate` of WebGL's unmasked renderer string): no WebGL, SwiftShader or llvmpipe is `software`, anything else `gpu`. GPU requested and software found is `render_degraded`, after the same answer three times 5 s apart (a WebGL context can fail while the GPU process is still starting).
- Target hardware: NVIDIA RTX A4000 (small platform) and L4 (fat platform); the lab's A16 is the interim test GPU.

### 5.6 Formats

`BROWSER_FORMAT` (default `1080p50`): `720p50`, `1080p25`, `1080p29.97`, `1080p50`, `1080p59.94` in v1. A format change needs a restart and gives new flow ids (§8).

- **1080i50 (v1.1):** MXL interlaced grains are fields (the flow declares `grain_rate` 25/1 with `interlaced_tff` and the SDK doubles it, as the test player found). The source renders one BeginFrame per field (50 per second, so motion is truly interlaced), takes the even lines of frame 2n for the top field and the odd lines of frame 2n+1 for the bottom field, and MAY apply a vertical `[1 2 1]/4` filter (`BROWSER_INTERLACE_FILTER`, against twitter on thin graphics). Key the same way. Interlaced video and its ANC follow the shared MXL interlaced convention: https://github.com/LeeO86/mxl-multiviewer/blob/main/docs/mxl-interlaced.md
- **2160p50 (stage 3):** after the shared-texture path and a CUDA conversion are measured on an L4; until then 2160p is refused with exit 78.

## 6. Audio pipeline

- `CefAudioHandler::GetAudioParameters` asks for 48 kHz, the channel layout of `BROWSER_AUDIO_CHANNELS` (2 = stereo default, 8 = 7.1; 16 asks for 7.1 too, because CEF has no discrete layout with a channel count, so channels 9–16 stay silent; 0 = no audio flow, the stream is captured as stereo and dropped) and 10 ms buffers (1.3.0; before, always stereo). `OnAudioStreamStarted`, `OnAudioStreamPacket` (planar float, `pts` in ms), `OnAudioStreamStopped`, `OnAudioStreamError`. `SetAudioMuted` is not used: in windowless mode the handler receives the audio instead of a device. Autoplay without a gesture is allowed (`--autoplay-policy=no-user-gesture-required`).
- Chromium's audio clock is not PTP: packets arrive at Chromium's rate, which drifts against TAI. Packets go into a FIFO; the tick thread takes exactly the samples for its grain interval through a **variable-ratio resampler** (libsamplerate, `SRC_SINC_MEDIUM_QUALITY`). A PI controller holds the FIFO fill at `BROWSER_AUDIO_BUFFER_MS` (default 60 ms) by adjusting the ratio within ±500 ppm. Metrics: `audio_drift_ppm` (the controller's ratio), `audio_buffer_seconds` (fill), `audio_underruns_total` (the FIFO ran dry), `audio_underrun_seconds_total` (silence inserted for it), `audio_overruns_total` (samples dropped), `audio_resets_total` (fill above three times the target → cut back to the target).
- **Timeline (1.3.0).** Chromium's loopback stream skips ahead when its thread is late (`services/audio/loopback_stream.cc`): the skipped audio is never delivered, and the packets' `pts` (capture time in whole milliseconds; CEF 144 gives wall time, not `CLOCK_MONOTONIC` as spike S4 found, which does not matter for the differences used here) jump. The audio thread compares each packet's `pts` with the end of the previous one; a jump of more than 2 ms (and at most 500 ms) puts exactly the lost length of silence into the FIFO before the packet (snapped to whole packets when it is within 2 ms of a multiple). The gap is as long as the loss, the FIFO keeps its fill and sync, and the loss is counted: `audio_gaps_total`, `audio_gap_seconds_total`. A new stream starts a new timeline.
- **Underrun (1.3.0).** When the FIFO runs dry the rest of the tick is silence and the output resumes as soon as the FIFO holds one grain plus a packet (about 31 ms at 50 Hz), not the whole target as in 1.2.0 (which turned every underrun into at least 60 ms of silence and threw the controller's state away). The silence played is a debt: audio that arrives late for it is dropped (only down to the target, `audio_realigned_seconds_total`), so a late burst leaves a hole as long as the lateness and the latency returns to the target. A debt that is not repaid within 2 s was a loss; the controller then brings the fill back, at up to ±2000 ppm while it is more than 20 ms off (±500 ppm otherwise). The resampler's state is kept.
- **Late bursts and their cause (1.3.0, M7).** Chromium sometimes delivered the page's audio late in bursts: nothing for 80–360 ms, then everything held, 10 packets at a time (the capture's shared-memory ring), with its original, continuous `pts` — late, not lost. The capture thread in the browser process that calls `OnAudioStreamPacket` (`AudioInputDevice`) was blocked in the ext4 journal (`do_get_write_access`, `__lock_buffer`) in every such stall: it records histograms into Chromium's persistent histogram file (`<cache>/BrowserMetrics/*.pma`, a shared file mapping), and the first write to a page that writeback has cleaned waits for the journal commit, which takes that long while other processes write to the host's disk. CPU load does not cause it (lab, `docs/performance.md` M7); `--disable-features=PersistentHistograms` does not remove the mapping in CEF 144. So at start the function makes `<cache>/BrowserMetrics` a link to `/dev/shm/mxl-browser-source-metrics-<NMOS_SEED>-<uid>` (a tmpfs; one 4 MiB `.pma` file, measured) unless the cache already is on a tmpfs (`browser_metrics_on_tmpfs`, with `ok` and the failing step in `error`; a directory of another user is left alone and Chromium keeps the file in the cache); Chromium's disk caches stay in the cache directory.
- **Adaptive target (1.3.0, M7).** A fixed 60 ms target turns each late burst that remains (any other stall of the capture path) into a hole. With `BROWSER_AUDIO_BUFFER_MAX_MS` (default 300) above `BROWSER_AUDIO_BUFFER_MS`, every frame of silence an underrun plays raises the target by the same amount, up to the maximum, so the late audio is kept instead of dropped (the debt is only dropped down to the raised target) and the next stall of that size is absorbed. After 10 s without an underrun the target falls back towards the base at 1 ms/s; the controller gets that rate as feed-forward (1000 ppm, inaudible) and may use ±2000 ppm while the target is raised, so the fill follows it. The video delay follows (below), so lip sync holds: the video holds while the audio plays the silence that raised the target, and skips one frame per grain period of decay (at 1080p50 one every 20 s). When the audio the silence stood for turns out to be lost, not late (the 2 s debt expires, or a `pts` jump too long to fill), and the fill is clearly below the target (by more than a grain and a packet), the target drops to the fill (not below the base) at once, so the video delay follows the real latency instead of waiting for the controller (`audio_target_lowered_total`). While no stream plays (or a started one has no audio yet), the raised target goes back to the base 10 s after the last underrun, and the video delay with it, one grain per tick. A value at or below `BROWSER_AUDIO_BUFFER_MS` keeps the 60 ms target fixed (the M6 behaviour). The first stall of a burst still makes a hole: only a larger fixed target would absorb that, at its latency all the time. Metrics `audio_target_seconds`, `audio_target_raises_total`, `video_delay_grains`; `/api/v1/status` `audio.target_ms` and `audio.video_delay_grains`.
- **Stream start and stop (1.3.0).** CEF starts the capture when the page becomes audible and stops it 2 s after it became inaudible (`AlloyBrowserHostImpl::OnAudioStateChanged`), so pauses, buffering and ads stop and restart the stream. A stream starts at the target exactly: the first tick with audio puts the missing part of the target as silence before it, or drops what a burst brought beyond the target; nothing of its beginning is cut (1.2.0 waited for the target and then dropped up to a grain plus a packet of the oldest audio, the stream's first milliseconds). When the stream stops, what the FIFO still holds is played out before the silence (1.2.0 cut it). `OnAudioStreamError` no longer stops the flow's audio: CEF stops the stream itself after every error but a socket error, after which packets keep coming (1.2.0 silenced the flow until the next stream). `audio_stream_events_total{event="started"|"stopped"|"error"}`.
- Output: MXL continuous flow, `audio/float32`, 48 kHz, the configured channel count, planar, written by sample index derived from TAI (`mxlFlowWriterOpenSamples`/`CommitSamples`; two fragments on a ring wrap). 1080p50 writes 960 samples per tick; 59.94 alternates by the exact sample index of T(k).
- Channel mapping: page channels beyond the flow's count are dropped, missing ones are silent (the multiviewer's rule). A stereo page into an 8-channel flow fills channels 1–2.
- **Silence:** with no stream (no audio element, stream stopped, page loading or crashed, `audio=false`) the flow carries zeros at the same cadence; the flow never stops while the sender is enabled.
- **A/V alignment:** video reaches MXL one period (`BROWSER_FRAME_LEAD`) after the page state; audio after the FIFO target plus Chromium's buffer. The video is delayed by whole grains (`BROWSER_VIDEO_DELAY_GRAINS`, default `auto` = round((audio latency − video latency)/P), ≥ 0; audio latency = FIFO target + 60 ms measured for Chromium, video latency = `BROWSER_FRAME_LEAD` periods, one more in GPU mode) and audio is trimmed by `BROWSER_AV_OFFSET_MS` (default 0, positive delays audio). With the adaptive target the video delay is that base plus round((target − base target)/P) grains (P in frames of the nominal grain, 48000·den/num: 800.8 at 59.94, not the tick's 800 or 801), moved up by at most one grain per tick (a repeat) and down by at most one grain per 25 ticks (a skip; 0.5 s at 50p), so a target that falls in one step gives single skipped frames, never a run; the delay ring and the buffer pool are sized for round up((`BROWSER_AUDIO_BUFFER_MAX_MS` − `BROWSER_AUDIO_BUFFER_MS`)/P) grains more (1080p50 v210a, 300 ms: 12 sets of 8.3 MB, about 100 MB; 1080p25: 6 sets). Target: |offset| ≤ 1 frame, measured with the A/V test page (§17). Spike S4: packets are 480 frames (10 ms) and their `pts` follows `CLOCK_MONOTONIC` exactly, so a stream starts from an empty FIFO that fills to the target before samples are taken (silence until then); the packet `pts` is not needed to place samples (1.3.0: it is used to find upstream losses, above).

## 7. Interaction and preview

### 7.1 Model

- Interaction is **off** by default. An operator enables it per UI session ("Interact" toggle). At most one session controls the page; others observe. A session can take control explicitly (`take: true`); the previous controller is told.
- Control ends on toggle off, on disconnect, or after `BROWSER_INTERACT_TIMEOUT_S` (default 120) without input. The UI shows a red "INTERACT — ON AIR" frame while it controls the page.
- Input from a session without control is rejected with an `error` message and counted.
- Coordinates are normalised (0…1 of the preview image) and scaled to view pixels: x_view = x · width / device_scale_factor (the same for y). The preview has the raster's aspect ratio, so no letterbox math is needed.
- Injection on the UI thread: `SendMouseMoveEvent`, `SendMouseClickEvent` (button, up/down, click count), `SendMouseWheelEvent` (pixel deltas), `SendKeyEvent`, `SetFocus`, `ImeSetComposition`, `ImeCommitText`, `ImeFinishComposingText`, `ImeCancelComposition`.
- The mouse behaves like a real one: a button down focuses the page first (`SetFocus(true)`); the server keeps the buttons that are down, and every down, move and up carries them (`EVENTFLAG_LEFT_MOUSE_BUTTON` …), because Chromium ends a drag, such as a text selection, at the first move without them. `clicks` 2 and 3 select a word and a line. A `leave`, or the end of control (toggle off, take-over, disconnect, timeout), with a button still down sends its up first.
- Keys follow obs-browser: a key press is `KEYEVENT_RAWKEYDOWN` (with `windows_key_code` from a table of DOM `code` → Windows virtual key, and modifiers), then `KEYEVENT_CHAR` with `character` when the key produces text and no Ctrl/Meta is held, then `KEYEVENT_KEYUP`. Shortcuts (Ctrl+A, Ctrl+C, Ctrl+V, Ctrl+Z) are key events with modifiers; Chromium's editing commands handle them. Clipboard paste uses the container's clipboard, which is empty: text is sent with `text` messages instead. Text and IME commit become `CHAR` events or `ImeCommitText`.
- The UI captures keyboard events while it controls the page and calls `preventDefault()`. Shortcuts the operator's own browser reserves (for example Ctrl+W) cannot be captured; the UI documents this.
- `OnCursorChange` is forwarded so the preview shows the page's cursor.

### 7.2 WebSocket protocol

Endpoint `GET /api/v1/interact` (WebSocket) on `WEB_PORT`. Text frames are JSON; binary frames carry preview images.

Client → server (JSON Schema, draft 2020-12; the same schema as a file: `docs/interact.schema.json`):

```json
{
  "oneOf": [
    {"type": "object", "required": ["type"], "properties": {
      "type": {"const": "hello"}, "client": {"type": "string"}, "protocol": {"const": 1}}},
    {"type": "object", "required": ["type", "enable"], "properties": {
      "type": {"const": "interact"}, "enable": {"type": "boolean"}, "take": {"type": "boolean"}}},
    {"type": "object", "required": ["type", "action", "x", "y"], "properties": {
      "type": {"const": "pointer"},
      "action": {"enum": ["move", "down", "up", "leave"]},
      "x": {"type": "number", "minimum": 0, "maximum": 1},
      "y": {"type": "number", "minimum": 0, "maximum": 1},
      "button": {"enum": ["left", "middle", "right"]},
      "clicks": {"type": "integer", "minimum": 1, "maximum": 3},
      "modifiers": {"$ref": "#/$defs/modifiers"}, "seq": {"type": "integer"}}},
    {"type": "object", "required": ["type", "x", "y", "dx", "dy"], "properties": {
      "type": {"const": "wheel"}, "x": {"type": "number"}, "y": {"type": "number"},
      "dx": {"type": "number"}, "dy": {"type": "number", "description": "pixels, DOM sign: positive scrolls down (dx: right)"},
      "modifiers": {"$ref": "#/$defs/modifiers"}, "seq": {"type": "integer"}}},
    {"type": "object", "required": ["type", "action", "code"], "properties": {
      "type": {"const": "key"}, "action": {"enum": ["down", "up"]},
      "code": {"type": "string", "description": "KeyboardEvent.code, e.g. KeyA"},
      "key": {"type": "string", "description": "KeyboardEvent.key, e.g. a"},
      "repeat": {"type": "boolean"}, "modifiers": {"$ref": "#/$defs/modifiers"}, "seq": {"type": "integer"}}},
    {"type": "object", "required": ["type", "text"], "properties": {
      "type": {"const": "text"}, "text": {"type": "string", "maxLength": 4096}}},
    {"type": "object", "required": ["type", "action"], "properties": {
      "type": {"const": "ime"}, "action": {"enum": ["composition", "commit", "finish", "cancel"]},
      "text": {"type": "string"}, "selection": {"type": "array", "items": {"type": "integer"}, "maxItems": 2}}},
    {"type": "object", "required": ["type", "focused"], "properties": {
      "type": {"const": "focus"}, "focused": {"type": "boolean"}}},
    {"type": "object", "required": ["type"], "properties": {
      "type": {"const": "preview"},
      "fps": {"type": "integer", "minimum": 1, "maximum": 25, "description": "omitted: back to BROWSER_PREVIEW_FPS"},
      "width": {"type": "integer", "minimum": 160, "maximum": 1920}}},
    {"type": "object", "required": ["type"], "description": "one per preview frame received, never more; after the first, the server keeps at most 2 previews unacknowledged", "properties": {
      "type": {"const": "preview_ack"}}}
  ],
  "$defs": {"modifiers": {"type": "array", "items": {"enum": ["shift", "ctrl", "alt", "meta", "capslock"]}, "uniqueItems": true}}
}
```

Server → client:

| `type` | Fields | When |
| --- | --- | --- |
| `state` | `interact` {`enabled`, `controller`: `self`/`other`/`none`, `expires_in_s`}, `page` {`url`, `title`, `loading`, `error`, `can_go_back`, `can_go_forward`}, `render` {`mode`, `format`} | on connect and on change |
| `ack` | `seq`, `grain` (first grain index that can show the effect) | after each input with `seq`, for latency measurement |
| `cursor` | `cursor` (CSS cursor name) | `OnCursorChange` |
| `dialog` | `kind`, `message`, `result` | §4.5 |
| `console` | `level`, `message`, `source`, `line` | page console (rate-limited) |
| `error` | `code`, `message` | rejected input, policy violations |
| binary | 8-byte little-endian grain index, then a JPEG | preview frames |

Limits: 200 input messages per second per session, 64 KiB per message; beyond that the server drops messages and counts them (`preview_ack` does not count and is never dropped). Malformed messages get an `error` and are ignored.

### 7.3 Preview

The siblings preview with low-rate JPEG (multiviewer `/preview.jpg` at 5 fps and 480 px, test player thumbnail encoded on request). The browser source keeps that mechanism and adds a push path for interaction:

- `GET /api/v1/preview.jpg`: the newest frame, converted after the request arrives (each request gets a ticket and is answered with a preview made for it or a later one; 1.1.0 answered with the previous request's picture), encoded once per preview.
- Preview frames over the interaction WebSocket (each a preview made after it was due, waited for up to 100 ms like `preview.jpg`; a session never gets the same picture twice, 1.3.4) at `BROWSER_PREVIEW_FPS` (default 10, up to 25 while the session controls the page) and `BROWSER_PREVIEW_WIDTH` (default 960). A session asks for its rate with `preview` (a watcher can only lower it); the UI asks for 25 when its session gets control and for the default (`preview` without `fps`) when it loses it. The server also drops a session to at most `BROWSER_PREVIEW_FPS` when it loses control (toggle off, take-over, timeout), so only the controller can have more.
- A client that stops reading never slows the others. Preview frames are sent without waiting: when a client's socket is full, its frame is dropped (the next one is newer; `preview_frames_dropped_total`), and a frame that has started goes out whole before anything else. Text messages (state, acks, errors, events) keep their order and are never dropped: what does not fit waits in a per-client outbox that the connection's own thread drains, so no sender ever waits for a client (state, cursor and console broadcasts come from the CEF UI thread, where a wait could trip the hang timeout). A client whose outbox holds more than 4 MiB or whose oldest message has waited 5 s, or that takes no preview frame for 5 s, is closed, which ends its control; such a close is logged (`websocket_stuck_close` with the client, the interaction session (0 on `/api/v1/events`), the reason, the outbox bytes and the age of the oldest waiting message, `oldest_ms`) and counted (`websocket_stuck_closes_total{reason}`). The kernel keeps at most 32 KiB of a WebSocket unsent (`TCP_NOTSENT_LOWAT`; 64 KiB in 1.3.4), so on a slow path previews are dropped early instead of waiting seconds in the send buffer. This holds for `/api/v1/events` too.
- Preview flow control (after 1.3.4): the kernel limit does not help when a proxy sits on the path, because the proxy reads at once and holds the previews in its own buffers (lab, 2 Mbit/s behind a buffering proxy: 10 s old previews with 1.3.4). A client that answers each preview frame with `preview_ack` therefore has at most 2 previews unanswered; while it has 2, a new picture skips it (counted in `preview_frames_dropped_total`; an unchanged picture is not counted), so the newest picture goes out as soon as an answer comes back. Every preview counts from the first one on, also those sent before the first `preview_ack`: what a proxy buffered then is answered (drained) before new ones go out. An answer counts as reading: a session is closed as `preview_not_taken` only when new pictures were skipped for 5 s without an answer. A client that never sends `preview_ack` is not limited (as before). The web UI and the widgets answer every frame as it arrives. An extra `preview_ack` (for no frame) is ignored when no preview is unanswered; otherwise it is taken for a preview still on the way and lets one more through until the client has caught up (lab: an extra ack before the first frame, while a preview was already on the way, raised the age at 2 Mbit/s from 230 to 390 ms). Polling a JPEG adds a round trip per frame; a push keeps the click-to-picture time short. WebRTC is not used: full-rate monitoring is mxl-webrtc-monitor's job (route the video flow to it).
- The preview is made from the BGRA frame (downscaled box filter, composited over a checkerboard in the UI when transparent), so it costs nothing when no client watches.

## 8. NMOS

### 8.1 Node and resources

nmos-cpp at the pinned commit, as in the multiviewer.

- Node: label `NMOS_LABEL` (default `MXL Browser Source`), tags from `NMOS_TAGS`, `href` and `api.endpoints` on `NMOS_HOST_ADDRESS:NMOS_PORT`.
- Device `urn:x-nmos:device:generic`, label `NMOS_LABEL`, tags `NMOS_TAGS`, and the control `urn:x-nmos:control:sr-ctrl/v1.1` with href `http://NMOS_HOST_ADDRESS:NMOS_PORT/x-nmos/connection/v1.1/`. The platform finds a sender's Connection API only through this control (the color corrector 1.0.1 lacked it and could not be connected).
- Sources, flows and senders (transport `urn:x-nmos:transport:mxl`, BCP-007-03):

| Output | Exists when | Flow | Sender label | Group hint |
| --- | --- | --- | --- | --- |
| Video | always | `video/v210` (`video/v210a` in `v210a`) | `<BROWSER_LABEL> Video` | `<BROWSER_LABEL>:Video` |
| Key | `key_mode=fill_key` | `video/v210` (alpha as luma) | `<BROWSER_LABEL> Key` | `<BROWSER_LABEL>:Key` |
| Audio | `BROWSER_AUDIO_CHANNELS > 0` | `audio/float32`, 48 kHz | `<BROWSER_LABEL> Audio` | `<BROWSER_LABEL>:Audio` |

`BROWSER_LABEL` defaults to `Browser`. Sender labels are unique within the node because the platform connects by label. No receivers in v1.

- Ids (UUIDv5, namespace = UUIDv5(nil, `mxl-browser-source`), name = `NMOS_SEED` + `/` + item):

| Item | Name suffix |
| --- | --- |
| node | `node` |
| device | `device` |
| sources | `source/video`, `source/key`, `source/audio` |
| flows | `flow/video/<format>/<key_mode>`, `flow/key/<format>`, `flow/audio/<channels>` |
| senders | `sender/video`, `sender/key`, `sender/audio` |
| default output domain id | `domain` |

A format or key-mode change gives new flow ids (MXL flow definitions differ); senders keep theirs.

### 8.2 IS-05

- Senders report the active `mxl_domain_id` and `mxl_flow_id` (BCP-007-03); the constraints enumerate exactly those values.
- `master_enable: false` stops the writing of that sender's flow and removes the flow from the domain, also while readers hold it. `true` creates it again with the same id and writes from the current index; the first grain is there within 1 s. The other flows are not held up or created again (one lock per output, a separate thread for the disk work). IS-05 `/active`, IS-04 `subscription.active` (which follows only `master_enable`), `sender_enabled`, the UI and the disk say the same. A sender that is off is not a fault: `/readyz` stays 200. Each change is logged (`sender_enabled`, `sender_disabled`) with the sender and the address of the client, also when it was scheduled. Senders start enabled.
- `mxl_domain_id` and `mxl_flow_id` accept the own value, `"auto"` and `null` (both mean the own value). Any other id gets 400, also when it is only staged, scheduled or sent in bulk, and the staged and active documents stay as they were.
- The enable state is in the `senders` object of `config.json` and is restored on start: a sender that was off stays off, and a flow that a killed process left of it is removed (not in a directory whose other id was taken over because `MXL_OUTPUT_DOMAIN_ID` is not set: nothing is cleaned up there, §9). Only IS-05 changes it; the import of a configuration does not. A scheduled activation that has not happened yet is lost at a restart.

### 8.3 Registry

Static registry (`NMOS_REGISTRY_ADDRESS`, `NMOS_REGISTRY_PORT`), Query API (`NMOS_QUERY_ADDRESS`, `NMOS_QUERY_PORT`, default registry address and port + 1), `NMOS_DNS_SD=false` by default (nmos-cpp `pri`/`highest_pri` = `INT_MAX`; no Avahi or D-Bus needed). VideoIPath does not use mDNS and never sees MXL resources; the registry URL is always configured. Readiness requires the node to be visible on the Query API.

nmos-cpp swallows listener errors (`server.cpp` `open_listeners`): after the node starts, the process MUST check that it owns a socket listening on `NMOS_PORT` (`/proc/net/tcp{,6}` and `/proc/self/fd`, as the ST 2110 and SRT gateways do) and exit 75 otherwise.

## 9. Domains and MXL I/O

- `MXL_DOMAIN_SCAN_PATH` (default `/Volumes/mxl`) is the MXL root. **It MUST be a tmpfs:** at start the process checks it with `statfs` (`TMPFS_MAGIC`). If it is missing or not a tmpfs, the process logs `mxl_root_not_tmpfs` with the path and the fix ("mount a tmpfs at … or set BROWSER_REQUIRE_TMPFS=false for tests") and exits 78. `BROWSER_REQUIRE_TMPFS=false` is for CI and unit tests only.
- Own domain: `MXL_OUTPUT_DOMAIN_DIR` (default `<scan path>/browser-source-<seed>`) with `MXL_OUTPUT_DOMAIN_ID` (default the UUIDv5 above). Created with `domain_def.json` and `options.json` (`urn:x-mxl:option:history_duration/v1.0` = `MXL_HISTORY_DURATION_NS`, default 200 ms) only when missing; never rewritten. An existing `domain_def.json` with another id is never changed. When `MXL_OUTPUT_DOMAIN_ID` is set, the process exits 78 and writes nothing into the directory; otherwise it logs `domain_id_mismatch`, and NMOS announces that id (test player 1.0.2). Ids are compared as UUIDs: capital letters make no difference. The process never writes into another domain or a mirror (`x-mxl-fabrics-agent.mirror`).
- Writers: one per flow, opened at start and kept; flow definitions carry label, group hint and colorimetry. `mxlGarbageCollectFlows` at start and before removed flows are created again, only when the directory has the own domain id. The audio writer announces one grain period as its commit size.
- Flows removed from outside (another process deleted a flow or the whole domain directory): MXL reports no error to the writer, so the function compares the flow's data file with the one it opened once per second and creates what is missing again, with the same ids (`mxl_flows_removed`, `mxl_flows_recreated`, `mxl_flows_recreated_total`). Flows that are still there are not touched. `/readyz` is 503 while a flow is missing. A directory that came back with another domain id is not written to; that is logged and tried again. When a second instance with the same ids was faster, its flow is opened and never deleted.
- MXL keeps one file descriptor per grain: the process raises `RLIMIT_NOFILE` soft to hard at start (test player, SRT gateway and fabrics agent all hit Docker's 1024).
- `MXL_CLEANUP_ON_EXIT=true` removes the own domain on SIGTERM (after the writers are closed). The id is read again first: a directory with another id, a mirror, or one with another domain inside stays (`domain_cleanup_refused`), and so does one another process still writes a flow in (`domain_cleanup_skipped`: two instances with the same settings overlap); default `false`, the platform sets `true` for productions.

## 10. Web UI and HTTP API

### 10.1 Ports and paths

| Port | Setting | Default | Serves |
| --- | --- | --- | --- |
| web | `WEB_PORT` | 8160 | UI `/`, REST `/api/v1/…`, WebSockets, `/livez`, `/readyz`, `/statusz`, `/metrics`, `/devtools/…` |
| NMOS | `NMOS_PORT` | 3312 | `/x-nmos/node/v1.3`, `/x-nmos/connection/v1.1` |
| NMOS WebSocket | `NMOS_PORT`+1 | 3313 | reserved for nmos-cpp |
| DevTools (internal) | `BROWSER_DEVTOOLS_PORT` | 9222 | bound to 127.0.0.1 only, never exposed |

The ports were reserved with the platform (`SPECIFICATION.md` §12.2: "browser-source 8160, 3312/3313 (planned)"). Two instances on one host work with distinct values; a port that cannot be bound exits 75.

### 10.2 Pages

- **Source:** large preview with back, forward and reload, Interact toggle with the on-air frame, URL field with go/reload/stop, clear cache, presets, background, zoom and device scale, CSS and JS editors, page state, console messages, dialog events.
- **Template:** play/stop/next/remove, an `update` data editor (JSON or text), invoke.
- **Settings:** the settings table of §11 with "restart required" markers, export and import buttons.
- **Status:** render mode, grains/repeats/late paints, paint latency, audio meters and drift, NMOS ids and sender states, DevTools switch (when allowed).

The UI MUST work inside an iframe (no `X-Frame-Options: DENY`): the platform's production designer embeds function UIs.

### 10.3 REST

| Method | Path | Purpose |
| --- | --- | --- |
| GET | `/api/v1/info` | version, CEF/Chromium version, MXL revision, nmos-cpp pin, render mode, format |
| GET | `/api/v1/status` | page, render, grains, audio, interaction, NMOS |
| GET, PUT, PATCH | `/api/v1/source` | source document (§4.1); applies at once |
| POST | `/api/v1/source/navigate` | `{"url": …}` |
| POST | `/api/v1/source/reload` | `{"ignore_cache": false}` |
| POST | `/api/v1/source/stop` | stop loading |
| POST | `/api/v1/source/back`, `/api/v1/source/forward` | the page's history (`can_go_back`, `can_go_forward` in the page state) |
| POST | `/api/v1/source/clear-cache` | HTTP cache; `{"cookies": true}` also clears cookies |
| POST | `/api/v1/source/execute` | `{"js": …}` run JavaScript in the page (logged with the caller address) |
| GET, POST, DELETE | `/api/v1/presets[/{name}]` | presets; `POST /api/v1/presets/{name}/apply` |
| POST | `/api/v1/template/{verb}` | §4.4 |
| GET | `/api/v1/templates` | local template files |
| GET | `/api/v1/console` | last 200 console messages |
| GET | `/api/v1/debug/frame-trace` | the frame loop's newest events (about 40 s at 50 Hz), §2.4 |
| GET | `/api/v1/debug/audio-trace` | the audio path's newest packets and grains (about 100 s), §6 |
| POST | `/api/v1/debug/audio-hold?ms=` | with `BROWSER_DEVTOOLS=true` only: hold the page's audio for 1–1000 ms and deliver it at once (a late burst, §6) |
| GET | `/api/v1/preview.jpg` | §7.3 |
| GET | `/api/v1/nmos` | node, device, flow and sender ids, enable states |
| GET, PUT | `/api/v1/config` | settings (§11); `null` removes a key from the file |
| GET | `/api/v1/config/env` | effective settings as `KEY=value` |
| GET | `/api/v1/config/export` | one document: settings, source, presets, sender enable states |
| POST | `/api/v1/config/import` | the same document; returns `restart_required` keys |
| GET | `/api/v1/events` | WebSocket: state, meters, dialogs, page events (4 Hz) |
| GET | `/api/v1/interact` | WebSocket: §7.2 |
| GET | `/devtools/…` | §10.4 |
| POST | `/api/v1/ograf/graphics` | upload an OGraf ZIP (§4.6) |
| GET | `/api/v1/ograf/layers` | the 8 OGraf layer states (also on `/api/v1/events`) |
| GET, POST, PUT, DELETE | `/ograf/v1/…` | OGraf Server API v1 (§4.6, `docs/ograf.md` §6); same token rule |
| GET | `/widgets`, `/widget/interaction`, `/widget/ograf` | §10.6 (outside `/api/v1`, no token) |

With `BROWSER_API_TOKEN` set, every `/api/v1/…` and `/devtools/…` request needs `Authorization: Bearer <token>` (the UI asks once). Empty (default) means no token: on the platform the ingress has no authentication and the decision is the platform's.

### 10.4 DevTools

- Off by default (`BROWSER_DEVTOOLS=false`). When on, CEF's `remote_debugging_port` listens on 127.0.0.1:`BROWSER_DEVTOOLS_PORT` only, with `--remote-allow-origins` set to the function's own origin.
- The function proxies `/devtools/json/list`, `/devtools/json/version`, the DevTools frontend and the page WebSocket under `/devtools/`, rewriting `webSocketDebuggerUrl` and `devtoolsFrontendUrl` to the proxied path, so DevTools works through the ingress without exposing the port.
- DevTools gives full control of the page and its network. While a DevTools session is connected, the UI shows a banner, the metric `devtools_sessions` is 1, and each connect is logged with the client address. Turning DevTools on or off needs a restart (CEF settings are fixed at `CefInitialize`).

### 10.5 Ops

- `/livez`: the process and the CEF message loop answer (a UI-thread task completes within 2 s), and the media threads move. When the tick thread or the converter thread has not moved for 10 s, the answer is 503 with `thread` (`tick`, `converter`), and `media_thread_stalled` is logged once.
- `/readyz`: 200 when the browser exists, the writers are open and, with a registry configured, the node was on the Query API at least once since the start. A registry lost later does not change the code; `nmos_registered` in the body and the metric show it. `timing_trusted` in the body is false when CLOCK_TAI − CLOCK_REALTIME is not 37 s (logged at start as `timing_untrusted`; the function starts anyway). A page that fails to load does not make the function unready (the output holds); a CEF that cannot start does.
- `/statusz`: human-readable summary.
- `/metrics`: §12.

### 10.6 Widgets (1.2.0, operator screens)

The contract of mxl-webrtc-monitor 1.3.0, mxl-replay 1.4.0 and mxl-color-corrector 1.1.0.

- `GET /widgets` answers `[{id, title, params, min_size: {w, h}, version}]` (`params` a JSON schema of the
  query). It carries `Access-Control-Allow-Origin` for an `Origin` that `WIDGET_FRAME_ANCESTORS` lists (or
  `*`), and `Vary: Origin`; GET only (405 otherwise). No token: it names no secret.
- `interaction` (`min_size` 640×400, no parameter: one process is one browser source, §2.3): the Source
  tab's interaction window: the preview, back, forward and reload, the Interact toggle with take-over and the
  on-air frame, and with control the mouse, wheel, keys, text and IME of §7.1.
- `GET /widget/interaction[?theme=dark|light|transparent]` is the UI page with only that widget, no app
  chrome. It uses the instance's own origin only: REST, `/api/v1/events` and `/api/v1/interact` on
  `WEB_PORT`. The page itself needs no token; with `BROWSER_API_TOKEN` set it asks for the token like the
  app and keeps it for the browser tab. A bad `theme` answers 400, an unknown widget 404; other query
  parameters are ignored. These routes carry `Content-Security-Policy: frame-ancestors
  <WIDGET_FRAME_ANCESTORS>` and no `X-Frame-Options`.
- `ograf` (1.3.0, `min_size` 640×480, parameter `layers`: a comma list of 1…8, anything else answers 400,
  default all): the Graphics tab's preview, layers and form for the listed layers (the first one selected), without
  the library (upload, delete) and the mode switch. `GET /widget/ograf[?theme=…&layers=1,2]`; same rules as
  `interaction`.
- The page posts `{type: "widget-ready"}` once it shows the preview, and `{type: "widget-size", w, h}` then
  and on every resize, to `window.parent`.
- No preview contract (`PREVIEW_*`): the preview is the JPEG push of §7.3, not WebRTC or HLS.

## 11. Configuration

Precedence: environment > `BROWSER_CONFIG_FILE` (default `/config/config.json`) > defaults. An empty value means not set: the next layer counts. Unknown environment variables are ignored (CI exports `NMOS_CPP_REF`, which once made the multiviewer exit 78). An invalid value exits 78 with the key and the reason; values are never logged when a key is marked secret.

The file is one JSON document, written atomically by the UI and the API (`tmp` + `fsync` + `rename`; a failed write keeps the old file, logs `config_save_failed` and answers 507, `docs/api.md`) and readable by hand:

```json
{
  "version": 1,
  "settings": {
    "BROWSER_FORMAT": "1080p50",
    "BROWSER_KEY_MODE": "v210a",
    "BROWSER_AUDIO_CHANNELS": "2",
    "BROWSER_PREVIEW_FPS": "10"
  },
  "source": {
    "url": "https://templates.local/lower-third/index.html",
    "background": "transparent",
    "zoom": 1.0,
    "device_scale_factor": 1.0,
    "css": "body { margin: 0; }",
    "js": "",
    "reload_interval_s": 0,
    "audio": true
  },
  "presets": [
    {"name": "Bars", "url": "https://templates.local/bars.html", "background": "#000000"},
    {"name": "Scoreboard", "url": "https://graphics.example.com/scoreboard/", "css": "", "js": ""}
  ],
  "senders": {"video": true, "key": true, "audio": true}
}
```

`settings` holds strings with the environment names; `source`, `presets` and `senders` are the live documents. Changes through the UI or the API to `source`, `presets` and `senders` apply at once; changes to settings marked "Restart" apply on the next start and are reported as `restart_required`. **A hand edit of the file is read only at start: restart the service after editing it.** Export and import (`/api/v1/config/export`, `/import`, buttons in the UI) use the same document; `BROWSER_API_TOKEN` is never exported, and `senders` is not imported (§8.2).

| Key | Default | Restart | Meaning |
| --- | --- | --- | --- |
| `WEB_PORT` | 8160 | yes | web port |
| `WIDGET_FRAME_ANCESTORS` | `'self'` | yes | CSP `frame-ancestors` of the widget pages (§10.6); `;`, `,` or control characters exit 78 |
| `NMOS_PORT` | 3312 | yes | NMOS APIs; `NMOS_PORT`+1 reserved |
| `NMOS_SEED` | hostname | yes | seed of all UUIDv5 ids |
| `NMOS_LABEL` | `MXL Browser Source` | yes | node and device label |
| `NMOS_TAGS` | `{}` | yes | JSON tags on node and device |
| `NMOS_REGISTRY_ADDRESS` / `_PORT` | empty / 3210 | yes | static registry (platform: 8010) |
| `NMOS_QUERY_ADDRESS` / `_PORT` | registry / registry+1 | yes | Query API for readiness |
| `NMOS_DNS_SD` | `false` | yes | DNS-SD browse and advertisement |
| `NMOS_HOST_ADDRESS` | first non-loopback IPv4 | yes | the only address ever announced (IP literal) |
| `MXL_DOMAIN_SCAN_PATH` | `/Volumes/mxl` | yes | MXL root, must be tmpfs |
| `MXL_OUTPUT_DOMAIN_DIR` | `<root>/browser-source-<seed>` | yes | own domain |
| `MXL_OUTPUT_DOMAIN_ID` | UUIDv5 `domain` | yes | own domain id |
| `MXL_HISTORY_DURATION_NS` | 200000000 | yes | ring history, written once |
| `MXL_CLEANUP_ON_EXIT` | `false` | no | remove the own domain on SIGTERM |
| `SHUTDOWN_TIMEOUT_S` | 10 | no | SIGTERM budget |
| `LOG_LEVEL` / `LOG_FORMAT` | `info` / `json` | no | logging (JSON lines to stderr) |
| `BROWSER_STATE_DIR` | `/config` | yes | all state: config, state, templates, profile. Second name `STATE_DIR` (environment only); both set and different exits 78 |
| `BROWSER_CONFIG_FILE` | `<state>/config.json` | yes | the document above |
| `BROWSER_LABEL` | `Browser` | yes | sender label prefix and group hint |
| `BROWSER_FORMAT` | `1080p50` | yes | §5.6 |
| `BROWSER_KEY_MODE` | `off` | yes | `off` (or `none`: YAML reads a bare `off` as false), `v210a`, `fill_key` |
| `BROWSER_FILL` | `straight` | yes | `straight` or `premultiplied` fill with a key |
| `BROWSER_AUDIO_CHANNELS` | 2 | yes | 0, 2, 8, 16 |
| `BROWSER_AUDIO_BUFFER_MS` | 60 | yes | FIFO target |
| `BROWSER_AUDIO_BUFFER_MAX_MS` | 300 | yes | adaptive FIFO target: underruns raise the target up to this and the video delay follows (§6); at or below `BROWSER_AUDIO_BUFFER_MS` the target is fixed |
| `BROWSER_AV_OFFSET_MS` | 0 | no | audio trim, positive delays audio |
| `BROWSER_VIDEO_DELAY_GRAINS` | `auto` | yes | §6 |
| `BROWSER_FRAME_LEAD` | 1 | yes | video latency in periods that `BROWSER_VIDEO_DELAY_GRAINS=auto` assumes (1–2), before the frame pipeline's period |
| `BROWSER_FRAME_PIPELINE` | 1 | yes | 1: up to two converted frames wait and the oldest is committed, so a late paint is shown one tick later instead of held (one period more latency, counted by `BROWSER_VIDEO_DELAY_GRAINS=auto`); 0: the newest paint only (1.2.0) (§2.4) |
| `BROWSER_FRAME_CLOCK` | `internal` | yes | `internal`: Chromium's own frame clock at the house rate, phase-locked to TAI (§2.4); 1080p59.94 and 29.97 fall back to `external` (`frame_clock_fallback`); `external`: one `SendExternalBeginFrame` per grain (1.2.0) |
| `BROWSER_FRAME_CLOCK_PHASE_MS` | 0 | yes | internal frame clock: Chromium's BeginFrames this many ms after each grain start (0 to less than the period) |
| `BROWSER_REALTIME` | `true` | yes | tick (`SCHED_FIFO` 10) and converter threads (9) real-time when `RLIMIT_RTPRIO` ≥ 10 (or an effective `CAP_SYS_NICE`) allows it (§2.2); `false`: normal priority |
| `BROWSER_CONVERT_THREADS` | 4 | yes | threads converting one frame in bands of rows (1–16) |
| `BROWSER_RENDER` | `auto` | yes | `auto`, `gpu`, `software` |
| `BROWSER_ON_PAGE_ERROR` | `hold` | no | `hold`, `transparent`, `black`, `slate` |
| `BROWSER_HANG_TIMEOUT_MS` | 3000 | no | the renderer does not answer a liveness probe for this long → hang (§13) |
| `BROWSER_MAX_RESIDENT_MB` | 0 | no | CEF processes' memory warning threshold, 0 = off (§13) |
| `BROWSER_POPUPS` | `block` | no | `block`, `same_window` |
| `BROWSER_CONFIRM_DIALOGS` | `cancel` | no | `cancel`, `accept` |
| `BROWSER_URL_ALLOW` / `_DENY` | empty / §14.3 | no | URL policy lists |
| `BROWSER_PREVIEW_FPS` / `_WIDTH` | 10 / 960 | no | preview |
| `BROWSER_PREVIEW_QUALITY` | 75 | yes | JPEG quality of the previews (10–100); lower makes them smaller on a slow path |
| `BROWSER_INTERACT_TIMEOUT_S` | 120 | no | control ends after this idle time |
| `BROWSER_DEVTOOLS` | `false` | yes | DevTools proxy |
| `BROWSER_DEVTOOLS_PORT` | 9222 | yes | internal DevTools port (loopback) |
| `BROWSER_API_TOKEN` | empty | yes | optional bearer token (secret). Second name `API_TOKEN` (environment only); both set and different exits 78, without the values in the message |
| `BROWSER_PROFILE` | `ephemeral` | yes | `ephemeral` (cache in `/tmp`, cleared at start) or `persistent` (`<state>/profile`, cookies and logins survive); in both, Chromium's histogram file lives in `/dev/shm` (§6) |
| `BROWSER_WEBGPU` | `false` | yes | `true` offers WebGPU (Dawn on Vulkan) to pages; `false` adds `disable-features=WebGPUService,WebGPUBlobCache`, so `navigator.gpu.requestAdapter()` answers null without starting Dawn (the image has no Vulkan driver; a Dawn probe crashed a helper in the M4 soak). It does not stop every probe: the 8 h soak had one "stack smashing detected" in a short-lived helper at the first load of a WebGPU-probing graphic (harmless there, not fixed) |
| `BROWSER_SERVICE_WORKERS` | `false` | yes | `true` lets pages register service workers; requests of service and shared workers follow the URL policy (use with a NetworkPolicy egress fence); `false` hides `navigator.serviceWorker` and refuses every request of a service or shared worker (§14.3) |
| `BROWSER_WEBAUTHN` | `false` | yes | `true` offers WebAuthn (passkeys) to pages; `false` hides it so sign-in pages fall back to other methods (§4.5) |
| `BROWSER_TEMPLATES_DIR` | `<state>/templates` | yes | §4.2 |
| `BROWSER_OGRAF_DIR` | `<state>/ograf` | yes | OGraf library (§4.6) |
| `BROWSER_OGRAF_UPLOAD_MAX_MB` | 256 | yes | largest OGraf ZIP (1–4096; unpacked at most 4×) |
| `BROWSER_OGRAF_ACTION_TIMEOUT_MS` | 10000 | yes | wait for a graphic's promise (100–600000), then 504 |
| `BROWSER_OGRAF_NETWORK` | `local` | yes | mode `ograf`: `local` (library only), `any` (§14.3), or a comma list of extra hosts |
| `BROWSER_OGRAF_CORS_ORIGINS` | empty | yes | origins (space or comma list) allowed to call `/ograf/v1` from a browser; `*` exits 78 |
| `BROWSER_FONTS_DIR` | `<state>/fonts` | yes | extra fonts, added to fontconfig at start |
| `BROWSER_CA_DIR` | `/etc/mxl-browser-source/ca` | yes | PEM files imported into the NSS database at start |
| `HTTPS_PROXY` / `HTTP_PROXY` / `NO_PROXY` | empty | yes | passed to Chromium as `--proxy-server` and `--proxy-bypass-list` |
| `BROWSER_REQUIRE_TMPFS` | `true` | yes | §9; `false` only for tests |
| `BROWSER_CHROMIUM_FLAGS_APPEND` | empty | yes | extra Chromium switches, comma separated (expert; appended, never replacing the function's own). Since 1.3.0 `--disable-features`, `--enable-features`, `--disable-blink-features` and `--enable-blink-features` are merged into the function's own list (Chromium reads only the last of each), and an entry without `--` right after one of them continues its list (`--disable-features=A,B`) |

## 12. Metrics

Prefix `mxl_browser_source_`. Durations in seconds with millisecond buckets.

| Metric | Type | Labels |
| --- | --- | --- |
| `info` | gauge | `version`, `cef`, `chromium`, `mxl_revision`, `format`, `key_mode` |
| `render_mode` | gauge | `mode` (`gpu`, `software`) |
| `render_degraded` | gauge | – (1 when GPU mode was requested but Chromium composites in software) |
| `grains_total` | counter | `flow` (`video`, `key`; grain periods of the tick, also while the sender is off: see `sender_enabled`) |
| `repeated_grains_total` | counter | `reason` (`late`, `hold`) |
| `missed_grains_total` | counter | – |
| `begin_frames_total` | counter | – |
| `late_paints_total` | counter | – (paints more than one period after their BeginFrame) |
| `paint_latency_seconds` | histogram | – (BeginFrame posted → `OnPaint`, for the newest BeginFrame dispatched before the paint) |
| `begin_frame_dispatch_seconds` | histogram | – (BeginFrame posted by the tick → sent on the UI thread) |
| `paint_copy_seconds` | histogram | – (`OnPaint` copy into the frame store) |
| `convert_wait_seconds` | histogram | – (paint copied → conversion starts) |
| `convert_seconds` | histogram | – |
| `frame_ready_seconds` | histogram | – (BeginFrame posted → grain buffers ready) |
| `commit_lateness_seconds` | histogram | – (commit time − T(k)) |
| `audio_samples_total` | counter | – |
| `audio_underruns_total`, `audio_overruns_total`, `audio_resets_total` | counter | – |
| `audio_underrun_seconds_total`, `audio_realigned_seconds_total` | counter | – (silence inserted after the FIFO ran dry; late audio dropped for it, §6) |
| `audio_gaps_total`, `audio_gap_seconds_total` | counter | – (upstream losses found in the packet times, and the silence put in their place, §6) |
| `audio_stream_events_total` | counter | `event` (`started`, `stopped`, `error`) |
| `frame_clock` | gauge | `mode` (`external`, `internal`) |
| `frame_clock_phase_error_seconds` | gauge | – (internal clock: where Chromium's BeginFrames should fall against T(n) + φ; modelled from the anchor and the TAI − monotonic offset, not measured) |
| `frame_clock_locks_total` | counter | `reason` (`start`, `load`, `drift`) |
| `frame_clock_late_anchors_total` | counter | – (the UI thread came too late for an anchor; tried again. Not counted while the browser does not exist yet) |
| `audio_drift_ppm` | gauge | – |
| `audio_buffer_seconds` | gauge | – |
| `audio_target_seconds` | gauge | – (the FIFO target now; above the base after underruns, §6) |
| `audio_target_raises_total` | counter | – (underrun grains that raised the adaptive target) |
| `audio_target_lowered_total` | counter | – (the late audio was lost: the target fell to the fill) |
| `audio_fifo_overflows_total`, `audio_fifo_overflow_seconds_total` | counter | – (packets that did not fit into the FIFO, and their audio; the FIFO holds three times the largest target plus 100 ms, so 0) |
| `video_delay_grains` | gauge | – (the video delay now, §6) |
| `audio_peak_dbfs` | gauge | `channel` |
| `page_state` | gauge | `state` (`loading`, `loaded`, `error`, `crashed`, `hung`) |
| `page_loads_total` | counter | `result` (`ok`, `error`, `blocked`) |
| `page_load_seconds` | histogram | – |
| `renderer_crashes_total` | counter | `reason` |
| `gpu_process_crashes_total` | counter | – (starts of Chromium's GPU process after the first one; CEF does not report its end) |
| `page_hangs_total` | counter | – |
| `js_dialogs_total` | counter | `type` |
| `popups_blocked_total`, `downloads_blocked_total` | counter | – |
| `permission_denied_total` | counter | `type` |
| `navigation_blocked_total` | counter | `reason` (`scheme`, `link_local`, `loopback`, `kubernetes`, `registry`, `own_port`, `denied`, `not_allowed`, `ograf_local`, `service_worker`) |
| `console_messages_total` | counter | `level` |
| `interact_sessions` | gauge | – (controlling sessions, 0 or 1) |
| `interaction_events_total` | counter | `type`, `result` (`ok`, `rejected`, `dropped`) |
| `preview_frames_total` | counter | – (preview frames sent; until 1.3.1 also those a blocked client never took) |
| `mxl_flows_recreated_total` | counter | – (output flows created again after they were removed from outside, §9) |
| `preview_frames_dropped_total` | counter | – (preview frames dropped because the client's socket was full or, with `preview_ack`, 2 previews were unanswered, §7.3) |
| `websocket_stuck_closes_total` | counter | `reason` (`outbox_size`, `outbox_age`, `preview_not_taken`; WebSockets closed because the client did not read, §7.3; 1.3.4) |
| `devtools_sessions` | gauge | – |
| `sender_enabled` | gauge | `sender` (0: switched off by IS-05, no flow on the disk, §8.2) |
| `nmos_registered` | gauge | – (on the Query API now) |
| `timing_trusted` | gauge | – (1: CLOCK_TAI − CLOCK_REALTIME is 37 s) |
| `realtime_active` | gauge | – (1: the tick thread runs `SCHED_FIFO`, §2.2) |
| `ograf_actions_total` | counter | `action` (`load`, `play`, `stop`, `update`, `custom`, `clear`), `result` (`ok`, `error`, `timeout`) |
| `ograf_action_seconds` | histogram | `action` (until the graphic's promise settles) |
| `ograf_layers` | gauge | `state` (`empty`, `loading`, `ready`, `on`, `stopped`, `error`) |
| `ograf_graphics` | gauge | – (graphics in the library) |
| `ograf_uploads_total` | counter | `result` (`ok`, `rejected`) |
| `ograf_restores_total` | counter | `result` (layers restored after a renderer reload) |

Every counter is on `/metrics` from the start: the event counters are created at 0 with each label value the code can produce (`src/ops/counters.cpp`; `interaction_events_total` for each input type with `ok` and `rejected`, `interact`/`invalid` `rejected` and `any` `dropped`; `audio_stream_events_total` only with audio), and the counters read from the engine are set on every scrape. Before 1.3.3 an event counter had no series until its first event, so dashboards showed "no data" instead of 0.

Process CPU and memory come from the standard `process_*` metrics of the function plus the summed RSS (`cef_processes_resident_bytes`) and CPU time (`cef_processes_cpu_seconds_total`, including exited processes their parents reaped, so a renderer crash does not reset it) of the CEF processes below the function's process. Grafana dashboard: `deploy/grafana/mxl-browser-source.json` (grains and repeats, paint latency p50/p95, conversion time, audio drift and fill, page state, crashes, CPU and memory, interaction), copied into the platform's `dashboards/` by hand with the source commit.

## 13. Process lifecycle, failure and recovery

Startup order: parse and validate settings (78) → check the own domain is on a tmpfs: the MXL root, or a tmpfs at the domain directory as when a pod mounts only its domain (§15.3) (78) → state directory (75) → web and NMOS ports free (75; checked before anything is created, so a busy port leaves no domain behind) → own domain (78 if it cannot be created) → raise `RLIMIT_NOFILE` → import CA files into the NSS database, clear a stale cache and singleton locks (`ephemeral` profile) → `CefInitialize` (75 on failure) → create the browser → open MXL writers → bind web and NMOS ports and verify the NMOS listener (75) → start the tick thread → register the node → ready.

| Failure | Detection | Behaviour | Recovery |
| --- | --- | --- | --- |
| Renderer crash | `OnRenderProcessTerminated` | output holds the last frame (or per `BROWSER_ON_PAGE_ERROR`), audio silent, `renderer_crashes_total` | reload after 1 s, then 2, 5, 10, 30 s backoff; state `crashed` until loaded; after 5 crashes in 10 min state `error` and no automatic reload until an operator reloads |
| Page hang (JS loop) | the renderer's main thread does not answer a DevTools `Runtime.evaluate("1")` probe (sent every second while the page is loaded) within `BROWSER_HANG_TIMEOUT_MS`, or `OnRenderProcessUnresponsive`. Missing paints cannot tell: a static page paints nothing | hold; `page_hangs_total` | terminate the renderer (`OnRenderProcessUnresponsive` callback, else SIGKILL to the browser's renderer processes; close and recreate the browser only when none is found) and continue as a crash (`renderer_crashes_total{reason="hung"}`) |
| GPU process crash / GPU lost | `gpu_process_crashes_total` (Chromium starts the process again) | hold while Chromium restarts the GPU process | Chromium falls back to software compositing after repeated GPU crashes; the function reports the real mode (§5.5) and raises the alarm `render_degraded`; a restart of the pod returns to GPU mode |
| Page load error | `OnLoadError` | per `BROWSER_ON_PAGE_ERROR` | retry with backoff when the source document says so (`reload_interval_s` or an operator reload) |
| Memory growth | `cef_processes_resident_bytes` over `BROWSER_MAX_RESIDENT_MB` (default 0 = off) | warning event | optional automatic reload |
| CEF cannot start | `CefInitialize` fails | – | exit 75 |
| MXL writer error | commit fails | error event, counter | reopen the writer; exit 75 if the domain is gone |
| Registry unreachable | nmos-cpp | not ready | nmos-cpp retries |

The tick thread keeps committing grains through every failure above: downstream never sees a stalled flow while the process runs.

SIGTERM/SIGINT: stop accepting API calls → stop the tick thread after the current grain → close the writers → `CloseBrowser(true)`, `CefShutdown` (child processes that do not exit within 2 s are killed, never waited for) → remove the NMOS resources so nmos-cpp sends the DELETEs (node last) → remove the own domain when `MXL_CLEANUP_ON_EXIT=true` → exit 143. The whole sequence MUST finish within `SHUTDOWN_TIMEOUT_S`; the remaining steps are skipped at the deadline, and the exit code is still 143.

| Exit code | Meaning |
| --- | --- |
| 0 | `--help` or `--version` |
| 75 | a port, the state directory, CEF or MXL cannot start (`EX_TEMPFAIL`) |
| 78 | invalid configuration, MXL root not tmpfs, unsupported format (`EX_CONFIG`) |
| 143 | SIGTERM or SIGINT, also when the shutdown budget ran out |

## 14. Security

### 14.1 Threat model

The browser runs web content that the function does not control: a template from a graphics server, a scoreboard page, sometimes an internet page. A renderer exploit runs code as the container user. What it can reach decides the risk: the MXL root (other productions' flows), the state volume, the pod network (cluster services, the NMOS registry, the Kubernetes API), and the other CEF processes. The web UI and the API can navigate the browser anywhere and execute JavaScript; behind the platform ingress they have no authentication.

### 14.2 Chromium sandbox

- Options: (a) Chromium's namespace sandbox, which needs unprivileged user namespaces (`clone(CLONE_NEWUSER)`), blocked by the container runtime's default seccomp profile; (b) the setuid `chrome-sandbox`, which needs a setuid binary and `allowPrivilegeEscalation: true`; (c) `--no-sandbox` with the container as the boundary.
- **v1 uses (c)**, as Strom and FlowXer do, with compensating controls: uid/gid 1000, `runAsNonRoot`, `allowPrivilegeEscalation: false`, all capabilities dropped (`CAP_SYS_NICE` optional for the tick thread), seccomp `RuntimeDefault`, read-only root filesystem with writable `/tmp`, `/dev/shm` and `/config`, `automountServiceAccountToken: false`, no `hostIPC`, the URL policy (§14.3), a NetworkPolicy (§14.4), and only the own MXL domain mounted (§15.3).
- Residual risk: a renderer exploit is not contained by Chromium's own sandbox; it gets the container's rights. Accepted for the PoC with operator-chosen URLs and an up-to-date CEF (§3). Enabling (a) with a custom seccomp profile that allows user namespaces is an open question for the platform (§20).

### 14.3 URL policy

- Schemes: `http`, `https` and the local `https://templates.local/`. `file:`, `data:` (top-level), `javascript:` (top-level), `chrome:`, `devtools:`, `view-source:` and custom schemes are refused.
- Denied by default (`BROWSER_URL_DENY`): link-local `169.254.0.0/16` and `fe80::/10` (cloud metadata), loopback except the function's own template scheme, the Kubernetes API (`kubernetes.default.svc`, the service CIDR's first address), the NMOS registry address and the function's own ports. The platform adds its cluster CIDRs.
- `BROWSER_URL_ALLOW` (host globs and CIDRs) MAY restrict navigation to known graphics servers; when set, everything else is refused.
- Checked on navigation (`OnBeforeBrowse`), on redirects, and on sub-resource requests by host (`OnBeforeResourceLoad`). DNS-based bypasses are possible; the NetworkPolicy is the real fence.
- **Service and shared workers** (1.3.1). CEF gives the requests of a service or shared worker no browser, so they reach no `CefRequestHandler`; in 1.3.0 a page's service worker could fetch loopback, the function's own ports or hosts outside `BROWSER_URL_ALLOW` (lab: all three went through, `navigation_blocked_total` counted only the page's own attempts). Now:
  - `BROWSER_SERVICE_WORKERS=false` (default): renderers remove `navigator.serviceWorker` before the page's scripts run (pages and iframes, a cross-origin iframe in its own renderer too, see a browser without service workers; dedicated workers never had it), every request of a service or shared worker is refused (`reason="service_worker"`; a shared worker cannot fetch at all), and with `BROWSER_PROFILE=persistent` the registrations of workers registered while they were on (`<profile>/Default/Service Worker/Database` and `ScriptCache`) are removed at start; the Cache Storage there stays, pages use it without workers. Graphics and broadcast pages rarely need either; YouTube and the OGraf renderer work without (lab).
  - `true`: the browser's request context has a `CefRequestContextHandler` that applies the same policy to every request of a service or shared worker (`fetch()`, `importScripts()` and the fetches of a fetch event, also when the worker starts for a navigation; lab, CEF 144), counted with the usual reasons. CEF finds that handler through the worker's renderer process: a worker that outlives its page after a navigation to another site keeps running in the old renderer, and its requests reached no handler (lab: they went out). So a main-frame navigation that leaves an origin stops all service workers (DevTools `ServiceWorker.stopAllWorkers`; lab: the worker stopped at the navigation, nothing went out); a worker of the new origin starts again at its next event. Gaps of this mode: the worker's own script (same origin as the page that registered it, so allowed when the page was) and its update checks reach no handler, and a worker woken without a page would not be covered; the stop fires only on main-frame navigations, so the worker of a cross-origin iframe that outlives its iframe while the page stays may also fetch unchecked until it idles out (about 30 s, at most about 5 min). **Use `true` only with the NetworkPolicy egress fence (§14.4).**
  - The NetworkPolicy (§14.4) stays the real fence for both.

### 14.4 Network

Recommended NetworkPolicy (the platform decides): ingress to `WEB_PORT` only from the ingress controller, to `NMOS_PORT` only from the registry, the crosspoint and the platform's control namespace; egress to DNS, the NMOS registry (8010, 8011), the configured graphics servers or the outgoing proxy when internet pages are allowed, nothing else in the cluster.

### 14.5 Proxy and CA

- Internet access in the lab goes through a proxy with TLS interception. Chromium does not read `SSL_CERT_FILE`; it trusts certificates in its NSS database. At start the process imports every PEM in `BROWSER_CA_DIR` with `certutil -A -t "C,,"` into `$HOME/.pki/nssdb` (Strom). `HOME` is a writable directory (`/tmp/home`).
- `HTTPS_PROXY`/`NO_PROXY` become `--proxy-server` and `--proxy-bypass-list`. Pods on the platform get no proxy by default; a production that needs internet pages sets them.

### 14.6 Other rules

- DevTools off by default (§10.4); `/api/v1/source/execute` and template calls are logged with the client address.
- No secrets in logs; the API token is never returned or exported.
- Cookies and storage are ephemeral by default; `persistent` keeps them on the state volume, which an export does not include.

## 15. Container, deployment, CI

### 15.1 Image

- `ghcr.io/leeo86/mxl-browser-source`, public. Multi-stage `docker/Dockerfile`, repository root as context; every `ARG` used in a `FROM` is declared before the first `FROM` (a later declaration broke the multiviewer's build).
- Stages: `webui` (Node, `npm ci`, `npm run build`) → `cef` (download the pinned minimal distribution, verify the hashes, build `libcef_dll_wrapper`) → `build` (Ubuntu 24.04, MXL via vcpkg, nmos-cpp, the app and the helper; unit tests run here) → `runtime` (Ubuntu 24.04).
- Runtime packages: the NSS, ATK, DRM, GBM, xkbcommon, cups, pango, cairo and ALSA libraries CEF needs (FlowXer's list without Xvfb when spike S3 passes), `libnss3-tools` (certutil), `fontconfig` and fonts: `fonts-dejavu-core`, `fonts-liberation2` (metric-compatible Arial/Times/Courier), `fonts-noto-core`, `fonts-noto-cjk`, `fonts-noto-color-emoji`; `libavahi-compat-libdnssd1` and `libnss-mdns` for `NMOS_DNS_SD=true` (nmos-cpp resolves the `.local` names of DNS-SD services; nothing needs Avahi when it is off).
- uid 1000 (Ubuntu 24.04 already has user `ubuntu` with uid 1000; create one only if missing), `HOME=/tmp/home`, `USER 1000:1000`, `LD_PRELOAD` mallinfo shim, `ENTRYPOINT ["/usr/local/bin/mxl-browser-source"]`.
- Labels: `org.opencontainers.image.source/.revision/.licenses=MIT`, `io.dmf.mxl.revision=218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7` (the full commit, not a tag). The CEF version is in `/api/v1/info`, the `info` metric and the release notes.
- Size: Strom's CEF image is about 820 MB compressed. Image pulls on a platform may go through a registry mirror with a write-limited disk, so the image SHOULD stay lean (minimal CEF distribution, no GTK if spike S3 allows, no debug symbols); the README states the size of each release.
- **Corporate proxy builds:** build args `HTTP_PROXY`, `HTTPS_PROXY`, `NO_PROXY` (BuildKit's predefined proxy args, not kept in the image) and `EXTRA_CA_CERT_B64` (a base64 PEM, default empty). Every stage that downloads (apt, npm, vcpkg, CMake fetches, the CEF download) installs that CA first (`update-ca-certificates`, `NODE_EXTRA_CA_CERTS`, `CURL_CA_BUNDLE`); the runtime stage does not keep it.

### 15.2 Docker Compose (first-class)

- `docker/docker-compose.demo.yaml`: a single machine with an nmos-cpp registry, the browser source on a tmpfs MXL root, mxl-webrtc-monitor to watch the output, Prometheus and Grafana with the dashboard. One command to see a page as an MXL flow.
- `docker/docker-compose.host.yaml`: host network, `/Volumes/mxl` bind, the ports, the platform registry.
- `docker/docker-compose.gpu.yaml`: overlay with an NVIDIA device reservation and `NVIDIA_DRIVER_CAPABILITIES=compute,utility,graphics`.
- Every Compose service sets `shm_size: 1gb`, `tmpfs` for `/tmp`, and `ulimits.nofile`.

### 15.3 Kubernetes (first-class)

`deploy/mxl-browser-source.yaml` and `deploy/mxl-browser-source-gpu.yaml` (examples; the platform's Helm chart lives in the platform repo, not here): Deployment, Service, NetworkPolicy, and the ServiceMonitor on the port named `http`.

What the platform chart needs (input for the chart type, §21):

| Item | Value |
| --- | --- |
| Layer | production (L3): deployed per production with up/down, not a shared resource; no hardware |
| Network | pod network, `dnsPolicy: ClusterFirst` |
| Ports | `http` 8160 (ingress, `websocket: true`), `nmos` 3312, `nmos-ws` 3313 |
| Env | standard names via `mxl-common.nmosEnv` and `mxl-common.hostAddressEnv` (`NMOS_HOST_ADDRESS` from `status.podIP`), `MXL_CLEANUP_ON_EXIT=true`, `MXL_OUTPUT_DOMAIN_DIR`/`_ID` from the instance, `BROWSER_*` from the production values |
| Values | `format`, `keyMode`, `audioChannels`, `render` (`auto`/`gpu`/`software`), `url`, `label`, `devtools` (default false), `internet` (proxy + CA on/off) |
| Volumes | own MXL domain directory (hostPath `/Volumes/mxl/<instance>`, `DirectoryOrCreate`, tmpfs on the node) instead of the whole MXL root; `/config` PVC (`mxl-local`); `/dev/shm` emptyDir `medium: Memory`, `sizeLimit` 1Gi (2Gi for 2160p), counted in the memory limit; `/tmp` emptyDir; optional CA ConfigMap at `/etc/mxl-browser-source/ca` |
| GPU | optional: `runtimeClassName: nvidia`, toleration `nvidia.com/gpu`, limit `nvidia.com/gpu: 1` (a time slice), `NVIDIA_DRIVER_CAPABILITIES=compute,utility,graphics`, plus the Vulkan ICD if spike S1 chooses Vulkan; GPU memory estimate 512 MB until measured |
| Resources | requests 2 CPU / 2 GiB, limits 4 CPU / 4 GiB (estimate until measured; the CPU manager gives exclusive cores with integer requests = limits) |
| Probes | startup `/livez` up to 60 s (CEF start), liveness `/livez` every 10 s, readiness `/readyz` every 5 s |
| Termination | `terminationGracePeriodSeconds: 20` for `SHUTDOWN_TIMEOUT_S` 10 |
| Security | §14.2 settings, `automountServiceAccountToken: false` |
| Flows | 1080p50 v210 53 MB, v210a 85 MB, fill_key 106 MB, audio 2 ch 3.9 MB (200 ms) for the tmpfs budget |
| NMOS ports | senders `<label> Video`, `<label> Key` (fill_key), `<label> Audio` |
| Export | `/api/v1/config/export` → `config.json` |

`docs/single-node-rke2.md` describes a **test and debug** setup on one machine (not a platform mode): RKE2 server with the workload taint removed, NVIDIA driver, container toolkit, device plugin and `RuntimeClass nvidia` as on the platform (no GPU Operator), a tmpfs at `/Volumes/mxl`, an nmos-cpp registry Deployment, then the example manifests.

### 15.4 CI

- `.github/workflows/ci.yaml` on pushes to `main` and on pull requests: `docker buildx build --check`; build with the pinned MXL (cached `/opt/mxl`, key on `MXL_REF`), nmos-cpp and **CEF (the distribution cached with `actions/cache`, key on the CEF version and its SHA-256)**; unit tests; the integration tests of §17 in software mode on a real tmpfs, 720p25 where the runner is too slow for 1080p50; the AMWA run on pull requests.
- `.github/workflows/container.yaml` on `main`: `nightly-dev` (the "dev" tag for the newest build) and `git-<sha7>`. BuildKit cache `type=gha`.
- The same workflow on a tag `vX.Y.Z`: (1) `docker/release-check.sh`: the tag matches the version in `CMakeLists.txt`, the CHANGELOG has the section (`## X.Y.Z` or `## [X.Y.Z]`), the manifests in `deploy/` name the version, the CEF build with codecs is the same CEF version, and neither image exists (only the registry's answer "not found" counts); (2) the whole `ci.yaml`; (3) both images, normal and with H.264/H.265, pushed by digest without a tag and tested with `tests/integration/ci.sh`; (4) the tags `X.Y.Z` and `X.Y.Z-codecs`, only when both images passed; (5) the GitHub release with the CHANGELOG section, both digests and the two manifests. When a job fails for an outside reason, run the failed jobs again. A tag without `v` starts nothing and is refused when the workflow is started by hand on it.
- `.github/workflows/container-codecs.yaml` on a tag `codecs-X.Y.Z.N`: a repeat of the codecs image alone, for example with a new CEF build, as `X.Y.Z.N-codecs`, after the same tests. A tag `codecs-X.Y.Z` without N is refused before anything is built. It has no GitHub release.
- Tags are never moved, and there are no tags `X.Y`, `X`, `codecs` or `latest`.
- Package visibility is set to public once by hand (a workflow step that changed it failed with 404 in the color corrector).

## 16. Performance targets

Measured on the target GPUs (A4000, L4) and the lab A16, recorded in `docs/performance.md` with host, method and duration:

| Case | Target |
| --- | --- |
| 1080p50, static template page, GPU | ≤ 0.5 core; 0 repeats in 1 h |
| 1080p50, animated lower third (CSS + canvas), GPU | ≤ 1.5 cores; 0 repeats, 0 skipped BeginFrames in 1 h |
| 1080p50, same page, software | measured and documented (Strom: a canvas-heavy 1080p30 page took about 95 % of a core in software) |
| Conversion BGRA → v210 + v210a, 1080p | ≤ 2 ms per frame on an i9-9900K (AVX2) |
| Paint latency (BeginFrame → `OnPaint`), GPU | p95 ≤ 12 ms |
| Memory (all CEF processes), 1080p graphics page | ≤ 1.5 GiB, growth ≤ 50 MB per hour |
| Click → picture in a grain | ≤ 150 ms |
| A/V offset | ≤ 1 frame |
| Start → ready | ≤ 20 s |

## 17. Testing

- **Unit** (doctest, no CEF, no libmxl): settings parsing and precedence; UUIDv5 ids; URL policy; colour conversion scalar vs AVX2 byte for byte (widths 6…3840, all key modes, straight and premultiplied, random and edge values incl. alpha 0 and 255); v210 and v210a packing and strides; key-as-luma values; audio FIFO, resampler controller (simulated clocks with ±200 ppm drift converge, no underruns), channel mapping; tick scheduler with a fake clock (late paint → repeat, one outstanding BeginFrame, missed indexes filled); interaction message validation, coordinate scaling, DOM `code` → virtual key table; template verb validation.
- **Integration** (CI, CEF in software mode, real tmpfs, fake registry), test pages in `tests/pages/`:
  - `bars.html`: sampled pixels equal the BT.709 limited reference values (±1).
  - `transparency.html`: known alpha ramps → v210a and fill_key values (±1).
  - `counter.html` (**frame accuracy**): each rAF callback draws its frame counter as a binary bar code in the top lines; a reader tool (`tests/tools/grain_reader`) decodes every grain. Consecutive grains MUST show consecutive counters except where `repeated_grains_total` counted a repeat; the test reports both and fails on a mismatch between them (a repeat that was not counted, or a skip).
  - `slow.html`: blocks the main thread for 30 ms every second; repeats are counted, no grain is missed, the writer never stalls.
  - `avsync.html` (**A/V sync**): once per second a white flash and a 1 kHz tone burst start in the same rAF callback; the reader finds the flash grain and the tone onset in the audio flow; |offset| ≤ 2 frames in CI, ≤ 1 frame on hardware.
  - `tone.html`: a 1 kHz tone at −20 dBFS arrives on the configured channels; a silent page gives zeros at the same cadence.
  - `interact.html`: a WebSocket client clicks a button, types text (incl. non-ASCII and an IME commit) and scrolls; the page's reaction appears in a grain within 150 ms (lab) and the `ack` grain index is not later than the first grain showing it. It drags across a line of text, copies it with Ctrl+C, then double- and triple-clicks: the page reports each selection, and the highlight appears in a grain.
  - `dialogs.html`, `popup.html`, `download.html`, `permissions.html`: nothing blocks; events and counters as in §4.5.
  - `service-worker.html` and `tests/integration/sw_test.py` (§14.3): no `navigator.serviceWorker` by default, in a page, its iframe and a cross-origin iframe; off, a shared worker's fetch is refused and counted; with `BROWSER_SERVICE_WORKERS=true` (a second container) a worker's allowed fetch arrives, its fetch, import and fetch-event fetch to loopback and the own port are refused and counted.
  - `hang.html` and `kill -9` of the renderer process (`docker exec`): output holds, recovery within `BROWSER_HANG_TIMEOUT_MS` + 5 s and within 5 s after a crash, the process stays up.
  - Template API with a CasparCG-style template (`play`, `update`, `next`, `stop`).
  - IS-05 enable/disable of each sender; restart restores the enable states. `sender_test.py` (own containers, `fill_key`, 1 s of history): IS-05, IS-04, status, metric and disk agree after each switch; two readers hold a flow that goes off and on while a reader of another flow loses no grain; `null`, `auto`, foreign ids, staged, scheduled and bulk; restart, kill, new format and import with a sender off; a directory of another domain exits 78.
  - Lifecycle: start → ready (registered) → SIGTERM → exit 143, node gone from the Query API, own domain removed with `MXL_CLEANUP_ON_EXIT=true`, no CEF processes left.
  - Startup refusals: MXL root not tmpfs → 78 with the message; busy web or NMOS port → 75.
- **NMOS:** `tests/nmos/amwa.sh` runs IS-04-01, IS-05-01, IS-05-02 and BCP-007-03-01.
- **Hardware (lab, not CI):** 1 h soak per target GPU with `counter.html` and an animated lower third: 180 000 grains, 0 missed, 0 repeated; 10 min A/V run; CPU, GPU and memory per mode into `docs/performance.md`; routing through nmos-crosspoint into mxl-multiviewer and mxl-webrtc-monitor.

## 18. Lessons learned from the sibling repositories

Each rule is a requirement of this spec; the section in brackets is where it applies.

**Build, proxy, packaging**
1. A corporate proxy intercepts TLS: every build stage that downloads needs the CA; the proxy goes to the docker client (lab-build). (§15.1)
2. Chromium ignores `SSL_CERT_FILE`; import the CA into the NSS database (Strom). (§14.5)
3. Fetch pinned sources by the full 40-character SHA (FlowXer 7.14.24 failed with `MXL_REF=218ddaa`). (§3)
4. Declare `ARG`s used in `FROM` before the first `FROM` (multiviewer). Lint with `docker buildx build --check`. (§15.1, §15.4)
5. Ubuntu 24.04 already has uid 1000 (color corrector). (§15.1)
6. Never move tags, never publish `latest`, put the full MXL commit into `io.dmf.mxl.revision` (ST 2110 gateway re-pushed `git-151df45`; Strom labelled `v1.1.0`; test player's example used `:nightly-dev`). (§15.1, §15.4)
7. Build and run CEF on the same Ubuntu release; no AVX-512 in the whole binary (Strom SIGTRAP and SIGILL). (§3)
8. Pins in exactly two places with a "keep in sync" note. (§3)
9. Windows checkouts turn LF into CRLF: `.gitattributes` with `eol=lf`, `core.autocrlf=false`. (repository)

**MXL**

10. Pace on the TAI grain index; never add the UTC offset; count skipped indexes. (§2.4)
11. One file descriptor per grain: raise `RLIMIT_NOFILE` (test player exit 139 with 16 outputs, SRT NVDEC fallback, fabrics mirrors). (§9)
12. Create domain files once, never rewrite them, keep a different existing id (test player 1.0.2). (§9)
13. v210 stride is padded to 128 bytes per 48 pixels (webrtc-monitor 1.0.1). (§5.3)
14. A writer that does per-grain work it could do once misses real time silently (test player at 19 fps until frames were reused; multiviewer allocated 8 MB per grain). Allocate at start, convert once, repeat by copying. (§2.2, §5.4)
15. Write fill and key with the same grain index (test player, multiviewer). (§5.3)

**NMOS**

16. Use nmos-cpp; hand-built resources were rejected by the registry (test player) or lacked the IS-05 control (color corrector). (§8.1)
17. Register `sr-ctrl/v1.1` on the device; give every sender its own label. (§8.1)
18. nmos-cpp swallows listener errors: verify the listener and exit 75 (ST 2110 and SRT gateways). (§8.3)
19. DNS-SD off, static registry, IP literals only; VideoIPath does not use mDNS; never persist the announced address (SRT announced a stale pod IP). (§8.3, §11)
20. Ready only when registered. (§10.5)
21. Ignore unknown environment variables (multiviewer exited 78 on `NMOS_CPP_REF`). (§11)
22. Make IS-05 state survive a restart and match the active document (multiviewer 1.1.1). (§8.2)

**GPU and video**

23. Every GPU path needs a runtime fallback and must report what it really uses (webrtc-monitor NVENC presets on driver 595). (§5.5)
24. The A16 lab GPUs have a PCIe x4 link; host copies must come from page-locked memory and be done once (multiviewer, SRT gateway). (§5.1)
25. Do the cheap conversion before any framework and keep GStreamer out of the media path (webrtc-monitor preview; Strom's pooled-buffer meta bugs, strom#17 and #18). (§3, §5)
26. SIMD must match a scalar reference byte for byte, statistics included (color corrector). (§5.2)

**CEF (Strom, FlowXer)**

27. `mallinfo` shim against the 2 GiB `CHECK()` crash. (§2.3)
28. Software mode needs `--disable-gpu --disable-gpu-compositing --use-gl=disabled`. (§5.5)
29. CEF 144 rejects `--use-gl=egl`; GPU mode is ANGLE; ANGLE `gl-egl` under Xvfb fell back to llvmpipe. (§5.5)
30. GPU mode has a CPU floor per source; measure both modes per page type. (§16)
31. Clear a stale cache and singleton locks at start; keep the cache off the PVC. (§13)
32. A failure must never look like success (FlowXer's silent simulate fallback: "the API said on-air, nothing reached MXL"). (§5.5, §13)
33. Do not re-apply state in a loop holding a lock (FlowXer restarted inputs four times a second). (§2.2)

**CI**

34. Integration tests need a real tmpfs; use small formats on small runners; measure steady state before asserting latency (color corrector, SRT gateway). (§17)
35. Tests that use fewer buffers than a pool holds, or that turn errors into skips, hide bugs (Strom's GPU round-trip test). (§17)

## 19. Implementation order (suggested)

1. **Spikes** (results and chosen flags into `IMPLEMENTATION_PLAN.md`):
   - S1 GPU backend without X on A16 and on an A4000 or L4: ANGLE `gl-egl` on the EGL device vs ANGLE Vulkan vs software; how to read the real mode.
   - S2 BeginFrame semantics with CEF 144: `Invalidate` + `SendExternalBeginFrame` → exactly one `OnPaint`?; latency; premultiplied alpha; first frames after navigation.
   - S3 windowless CEF without an X server (`--ozone-platform=headless`), and the package set it needs.
   - S4 audio: `pts` base, packet cadence, drift against TAI over 1 h.
   - S5 (stage 3) dma-buf shared texture → CUDA on NVIDIA.
2. Skeleton from the siblings: settings, logging, HTTP server, nmos-cpp node, MXL domain and writers, tick thread with a test pattern (no CEF yet); lifecycle tests.
3. CEF host: initialise, browser, `OnPaint` → scalar conversion → writer; `counter.html` frame-accuracy test.
4. AVX2 conversion, key modes; colour and key tests.
5. Audio path; tone and A/V tests.
6. Web UI, preview, interaction WebSocket; interaction tests.
7. Template API, presets, policies (popups, dialogs, downloads, permissions, URLs), DevTools proxy.
8. GPU mode, failure handling, metrics, dashboard.
9. Container, CI, Compose, Kubernetes examples, single-node RKE2 notes; lab soak; G1–G14 table; release 1.0.0.

## 20. Open questions

Conflicts resolved in favour of the platform contract (agreed with the user on 2026-10-04):

1. **One HTTP port** with `/x-nmos`, `/admin` and `/metrics` was requested. The contract has `WEB_PORT` plus `NMOS_PORT` (NMOS WebSocket at `NMOS_PORT`+1), and `/admin/` is the NMOS registry's UI path on the platform. The UI is at `/` on the web port; NMOS stays on its own port.
2. **GPU via the GPU Operator** was requested. The platform uses the host driver, the container toolkit, the NVIDIA device plugin with time-slicing and `RuntimeClass nvidia`, no GPU Operator.
3. **`--use-gl=egl`** was requested. CEF 144 rejects it; GPU rendering is ANGLE (§5.5).
4. **Single-node RKE2** is not a platform mode (the platform always has a control VM and media agents). It is a documented test setup (§15.3); the everyday single-host path is Docker Compose on the lab host.
5. **`CLAUDE.md`** was requested; the siblings use `AGENTS.md`. Both exist: `CLAUDE.md` imports `AGENTS.md`, as in the ST 2110 gateway.
6. **`SPEC.md`** is the requested file name; the siblings use `SPECIFICATION.md`. To be renamed when implementation starts if the user agrees.

Open:

7. Chromium sandbox with a custom seccomp profile that allows user namespaces (§14.2): platform decision.
8. Internet pages in productions: proxy and CA in the chart, and the NetworkPolicy (§14.4): platform decision.
9. Token behind the platform ingress (§10.3).
10. Proprietary codecs (H.264/AAC in pages) need a custom CEF build; licence question.
11. Default fill for downstream keyers (FlowXer, multiviewer, decklink): straight as in the test player, or shaped.
12. Template upload through the UI, and a template library shared between productions.
13. CEF upgrade cadence and who approves it (§3).
14. MXL pin: `218ddaa` (most siblings) vs the `v1.1.0` tag (decklink, ST 2110 gateway, Strom); the platform warns on a mismatch.
15. Whether the platform's designer wants a "browser source" form with preset URLs per production.

## 21. What a platform needs to run it (not changed here)

- A catalogue entry with the ports (`8160`, `3312`, `3313`), an optional GPU with its memory, the config directory `/config`, the configuration export, a values schema, the senders per key mode, and default resources.
- A chart or template with the items of §15.3.
- The image version, the MXL commit, and the Grafana dashboard of this repository.
- Answers to §20 items 7–9 and 15.
- ResourceQuota including the `/dev/shm` memory; tmpfs budget with v210a; a pre-pull of the large image to the media nodes before a show.

## 22. v1 acceptance criteria

1. Guideline G1–G14 met, with the table in `IMPLEMENTATION_PLAN.md`; the device lists `sr-ctrl/v1.1`; sender labels unique.
2. Frame-locked output: 1 h at 1080p50 with `counter.html` and an animated lower third in GPU mode on an A4000 or L4 (A16 in the interim): 180 000 grains, 0 missed, 0 repeated, 0 skipped BeginFrames, consecutive counters.
3. Late paints: with `slow.html` every repeat is counted, no grain is missed, the flow never stalls.
4. Colour and key: bars, alpha ramps and semi-transparent pixels within ±1 code of the reference in `off`, `v210a` and `fill_key`; AVX2 identical to the scalar reference.
5. Audio: the tone page arrives on the configured channels; a silent page gives zeros at the same cadence; `audio_drift_ppm` is reported; no under- or overruns after warm-up in 1 h; A/V offset within 1 frame.
6. Interaction: click, type (incl. non-ASCII), IME commit, scroll and shortcuts work from the UI; click to picture ≤ 150 ms on the lab network; interaction is off by default, ends after the timeout, and an observer cannot inject input.
7. Template API: a CasparCG-style template plays, updates, steps and stops.
8. DevTools is off by default and, when on, reachable only through `/devtools/`.
9. Popups, dialogs, downloads and permission requests never block the output and are reported.
10. A renderer crash recovers within 5 s, a hung page within the hang timeout + 5 s, without restarting the process and without a gap in the flow.
11. Without a tmpfs MXL root the process exits 78 with a clear message; a busy web or NMOS port exits 75.
12. SIGTERM: exit 143 within `SHUTDOWN_TIMEOUT_S`, node deregistered, own domain removed with `MXL_CLEANUP_ON_EXIT=true`, no CEF processes left.
13. Routed with nmos-crosspoint into mxl-multiviewer and mxl-webrtc-monitor on the lab host.
14. Runs as uid 1000 with and without a GPU, with Docker Compose and on the single-node RKE2 test setup.
15. AMWA IS-04-01, IS-05-01, IS-05-02 and BCP-007-03-01 pass.
16. Images on GHCR (`git-<sha7>`, `nightly-dev`, `1.0.0`, `1.0`, `1`) with the labels of §15.1; CI green with the CEF download cached; GitHub release with notes and digest.

## 23. References

- CEF: `CefRenderHandler` (`OnPaint`, `OnAcceleratedPaint`), `CefBrowserHost` (`SendExternalBeginFrame`, `Invalidate`, `Send*Event`, `Ime*`, `ExecuteDevToolsMethod`), `CefAudioHandler`, `CefWindowInfo::external_begin_frame_enabled`, `CefBrowserSettings::windowless_frame_rate`; issues 2800 (BeginFrame without `OnPaint`) and 4166 (incomplete frame after `Invalidate` with external BeginFrame). <https://github.com/chromiumembedded/cef>, <https://cef-builds.spotifycdn.com/index.html>
- CasparCG HTML producer, `CasparCG/server` `src/modules/html/producer/html_producer.cpp`: windowless rendering, `windowless_frame_rate` = format rate (free-running, no external BeginFrame), `OnPaint` copy, shared texture on Windows only, `CefAudioHandler` with a resampler, popups blocked, JavaScript calls queued until the page has loaded; template functions `play`, `stop`, `next`, `update`, `remove`.
- OBS browser source, `obsproject/obs-browser` `browser-client.cpp` and `obs-browser-source.cpp`: input forwarding (`SendMouseClickEvent`, `SendMouseMoveEvent`, `SendMouseWheelEvent`, `SetFocus`, keys as `RAWKEYDOWN` + `CHAR` + `KEYUP`), `SendExternalBeginFrame` behind `BROWSER_EXTERNAL_BEGIN_FRAME_ENABLED`, `OnAcceleratedPaint` via dma-buf on Linux behind `ENABLE_BROWSER_SHARED_TEXTURE`, audio via `CefAudioHandler`, CSS injection, popups blocked, context menu cleared.
- **WPE WebKit**, evaluated and rejected for v1. WPE is WebKit's port for embedded and headless use (Igalia; GStreamer has a `wpesrc` element), with a smaller footprint than CEF and an LGPL licence. Rejected because: graphics templates are authored and tested in Chromium (CasparCG, OBS and most broadcast graphics systems embed Chromium), so WebKit rendering and JavaScript differences become on-air bugs; there is no equivalent of `SendExternalBeginFrame` to drive frames from house time; audio and frames are easiest to get through GStreamer, which the siblings keep out of the media path; its debugging is Web Inspector, not Chrome DevTools; and its GPU path relies on EGL/GBM dma-buf, which is best supported on Mesa, not on the NVIDIA GPUs of the platform. To be revisited if CEF's footprint or update burden becomes the blocker.
- Sibling repositories: mxl-multiviewer (spec structure, nmos-cpp, TAI pacing, page-locked uploads), mxl-test-player (writer, key modes, NMOS labels), mxl-webrtc-monitor (preview before frameworks, runtime fallback), mxl-color-corrector (AVX2 bit-exact path), mxl-st2110-gateway and mxl-srt-gateway (listener check), LeeO86/strom (CEF in containers: `docs/HTML_RENDER.md`, `docs/archive/CEF_SIGILL_CRASH.md`), Firesh0ot/FlowXer (CEF keyer packaging, URL checks).
- MXL `dmf-mxl/mxl`; AMWA IS-04, IS-05, BCP-002-01, BCP-004-01, BCP-007-03; ITU-R BT.709.
