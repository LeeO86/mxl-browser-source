# Conformance with the media function contract

State: version 1.5.0 and the changes under "Unreleased" in the CHANGELOG, contract version 1.0 (27 December 2026). "Lab" means checked by hand with this code on one A16 GPU host. Requirements for the platform (PLT) are not listed.

The function writes flows and has no MXL inputs.

Gaps: NET-8, HLT-4, STA-2, EXP-1, PRV-1 to PRV-7, WID-8, WID-9, WID-11, RES-6, RT-1, RT-3, RT-5, REL-8, REL-9 (and so CON-1).

## 1. Conformance

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| CON-1 | gap | All MUST rules that apply are met except the ones marked "gap" below |
| CON-2 | met | This table |
| CON-3 | met | This table: the reason is in the row |
| CON-4 | met | This file |

## 2. Configuration

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| CFG-1 | met | `src/config/config.cpp` (`knownKeys()`), `BROWSER_CONFIG_FILE` |
| CFG-2 | met | `load()`; `tests/unit/test_config.cpp` |
| CFG-3 | met | `tests/unit/test_config.cpp` |
| CFG-4 | met | Lab: `BROWSER_FORMAT=999p` → exit 78; `tests/unit/test_config.cpp` |
| CFG-5 | met | SPEC §11, `GET /api/v1/config` |
| CFG-6 | met | `STATE_DIR` and `API_TOKEN` are second names of `BROWSER_STATE_DIR` and `BROWSER_API_TOKEN`; different values exit 78 (`tests/unit/test_config.cpp`). The OGraf library is `BROWSER_OGRAF_DIR` |
| CFG-7 | met | `BROWSER_API_TOKEN` is marked secret and is not in the export (SPEC §11) |
| CFG-8 | met | Lab: runs on an internal network; `HTTPS_PROXY` and `NO_PROXY` (SPEC §14.5). `HTTP_PROXY` is not read |
| CFG-9 | met | Environment before `config.json` for every setting: `load()`, `tests/unit/test_config.cpp` |

## 3. MXL

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| MXL-1 | not applicable | No inputs; `MXL_DOMAIN_SCAN_PATH` sets the root |
| MXL-2 | met | `prepareDomain()`; `tests/unit/test_setup.cpp` |
| MXL-3 | met | Lab: error `domain_id_mismatch`, file unchanged |
| MXL-4 | met | Only `MXL_OUTPUT_DOMAIN_DIR` is written. When `MXL_OUTPUT_DOMAIN_ID` is set and the directory has another id, the start ends with 78 and nothing is written (`tests/integration/sender_test.py`). Without that setting the id in the directory is taken over |
| MXL-5 | met | `prepareDomain()` writes the files only when they are missing |
| MXL-6 | met | No `hostIPC` in `deploy/`; lab: separate containers |
| MXL-7 | met | `video/v210`, `video/v210a`, `audio/float32` |
| MXL-8 | met | `src/nmos/ids.cpp`: format, key mode and channel count are part of the flow ids; lab: 1080p50 → 720p50 gives a new video flow id, node and sender ids stay |
| MXL-9 | met | `MXL_HISTORY_DURATION_NS`, default 200 ms |
| MXL-10 | met | README settings (`BROWSER_KEY_MODE`, `BROWSER_AUDIO_CHANNELS`), SPEC §5, §6 and §9 |
| MXL-11 | met | `MxlOutputs` (`src/app/mxladapters.hpp`): the hint is one grain period (960 samples at 50p, 801 at 59.94p), which is what one tick commits. A flow that already exists keeps the hint it was created with |
| MXL-12 | not applicable | No inputs. The writer side: `tests/integration/flows_test.py` |
| MXL-13 | not applicable | No inputs |
| MXL-14 | not applicable | No inputs |
| MXL-15 | met | `MXL_REF` in `docker/Dockerfile` is a commit |
| MXL-16 | met | Label `io.dmf.mxl.revision`; the common commit is up to the platform |
| MXL-17 | met | The commit has not changed in this version; a change gets its own CHANGELOG line |
| MXL-18 | met | Dead flows are cleaned up only with the own domain id; a flow or a domain another process writes in is never removed (`MxlOutputs::release()`, `hasActiveWriter()`); `tests/integration/overlap_test.py`, lab: a flow directory in a domain with another id stayed |

## 4. Time

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| TIM-1 | met | `MxlClock` in `src/app/mxladapters.hpp` |
| TIM-2 | met | The tick thread writes by TAI. Chromium's frame clock is locked to it (SPEC §2.4), and the page's audio is resampled to it (SPEC §6) |
| TIM-3 | met | `src/util/taiclock.hpp`; log `timing_untrusted`, `/readyz` and metric `timing_trusted`. The offset 37 s is fixed in the code. The wrong-offset case is not tested |
| TIM-4 | met | One tick writes video, key and audio of a grain; `avsync.html` (README, lab results) |
| TIM-5 | met | No input flows. The delay from the page to the output: SPEC §2.4 and §6, metric `video_delay_grains` |

## 5. NMOS

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| NMOS-1 | met | `src/nmos/node.cpp`; AMWA IS-04-01, IS-05-01, IS-05-02 in CI (`tests/nmos/amwa.sh`) |
| NMOS-2 | met | AMWA BCP-007-03-01 in CI |
| NMOS-3 | met | `src/nmos/ids.cpp`, `tests/unit/test_ids.cpp`; lab: same ids after SIGKILL and start |
| NMOS-4 | met | Fixed names of the senders (`video`, `key`, `audio`) |
| NMOS-5 | met | `tests/unit/test_ids.cpp` |
| NMOS-6 | met | Node and device label |
| NMOS-7 | met | Lab: `NMOS_TAGS` on node and device |
| NMOS-8 | met | `labelAndGroup()` in `src/nmos/node.cpp` |
| NMOS-9 | met | `<BROWSER_LABEL> Video`, `Key`, `Audio`: README settings, SPEC §8 |
| NMOS-10 | met | One sender per essence and label |
| NMOS-11 | not applicable | Labels are settings; users cannot change them while it runs |
| NMOS-12 | met | The senders follow from `BROWSER_FORMAT`, `BROWSER_KEY_MODE` and `BROWSER_AUDIO_CHANNELS` |
| NMOS-13 | met | SPEC §11 |
| NMOS-14 | met | `NMOS_DNS_SD` defaults to `false` |
| NMOS-15 | met | Lab: registry killed and started empty, the node was back after 5 s, the function stayed ready |
| NMOS-16 | met | Lab: node and control addresses are the address from `NMOS_HOST_ADDRESS` |
| NMOS-17 | met | `tests/unit/test_config.cpp`: loopback and 0.0.0.0 are refused |
| NMOS-18 | not applicable | No public browser URLs are announced |
| NMOS-19 | met | Lab: `/active` and IS-04 have the ids of the written flows, also after a PATCH with `auto` and after a format change with a restart |
| NMOS-20 | met | `sr-ctrl` on the device; no receivers |
| NMOS-21 | not applicable | No receivers. For senders, `false` removes the flow and `true` creates it again with the same id (`tests/integration/sender_test.py`) |
| NMOS-22 | met | Lab: IS-04 and IS-05 compared after every kind of PATCH |
| NMOS-23 | not applicable | No receivers |
| NMOS-24 | not applicable | No receivers. The state of the senders survives a restart and a kill (`sender_test.py`) |
| NMOS-25 | met | It sends nothing to other nodes |
| NMOS-26 | met | `tests/integration/sender_test.py`: a foreign flow or domain id answers 400 (immediate, staged, scheduled, bulk) and staged and active stay; `master_enable: false` removes the flow |
| NMOS-27 | met | The APIs start with the function; not measured separately |

## 6. Network

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| NET-1 | met | `WEB_PORT`, `NMOS_PORT` (+1 for the NMOS WebSocket), `BROWSER_DEVTOOLS_PORT` |
| NET-2 | met | Lab: three instances with other ports on the host network |
| NET-3 | met | Lab: web port taken → exit 75 |
| NET-4 | met | `deploy/`: pod network; lab: internal bridge network |
| NET-5 | met | DevTools is off by default |
| NET-6 | met | The DevTools port listens on 127.0.0.1 (SPEC §10.4) |
| NET-7 | met | One HTML file, own origin only (REST and WebSockets); 1.4.0 was measured behind a buffering proxy. Not tested under a sub-path |
| NET-8 | gap | SHOULD: an OGraf ZIP is uploaded in one request (`BROWSER_OGRAF_UPLOAD_MAX_MB`), not in chunks |

## 7. Health

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| HLT-1 | met | A task on the CEF thread must finish within 2 s, and the tick and converter threads must move within 10 s (`tests/unit/test_engine.cpp`); no external systems |
| HLT-2 | met | `Application::ready()`; lab: 503 before the registration, 200 after it, 200 with `nmos_registered: false` after the registry was killed. Limit: the node is looked up in the Query API, so after a kill the record of the previous run can count for the moment before this run registers |
| HLT-3 | met | The page does not have to load |
| HLT-4 | gap | The web port keeps answering with 1200 idle connections, and a client that does not read is dropped (lab, `tests/integration/interact_test.py`). But `NMOS_PORT` (nmos-cpp) has no connection limit and shares the file descriptors: 1200 idle connections there stop `/livez` until they close (limit of 1024 open files). Not measured on a fully loaded host |
| HLT-5 | met | The start takes seconds; HTTP answers after CEF has started. The startup probe in `deploy/` allows 60 s |
| HLT-6 | met | README; lab: 75, 78, 143 |

## 8. Shutdown

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| SHD-1 | met | `Application::shutdown()` and `run()`; `tests/integration/ci.sh` |
| SHD-2 | met | `removeDomain()` reads the id again; `tests/unit/test_setup.cpp` (another id, a mirror, a domain inside); lab: a domain with another id stayed |
| SHD-3 | met | The browser is closed with a limit of 2 s; a watchdog ends the process at `SHUTDOWN_TIMEOUT_S` |
| SHD-4 | met | Lab: 3.1 s with a registry that hangs, domain removed, exit 143 |
| SHD-5 | met | Lab: SIGKILL and start, same ids, new grains, domain removed at the next clean end |
| SHD-6 | met | `strategy: Recreate` in `deploy/` |

## 9. State

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| STA-1 | met | `BROWSER_STATE_DIR` |
| STA-2 | gap | The OGraf library is `BROWSER_OGRAF_DIR`, but by default it, the templates and the persistent browser profile are inside the state directory |
| STA-3 | met | `config.json` (SPEC §11), `ograf-layers.json` (`docs/ograf.md`) |
| STA-4 | met | Read at start; OGraf layers are loaded when the renderer page is there |
| STA-5 | met | `writeFileAtomic()` in `src/ograf/files.cpp`: write, sync, rename |
| STA-6 | met | The environment wins; the source document can hold the URL of a page, which is the operator's input |
| STA-7 | met | An unknown or broken document ends with exit 78 and the reason; the file is not changed. The `version` field itself is not checked |
| STA-8 | met | `BROWSER_OGRAF_DIR`; graphics are referenced by id |
| STA-9 | met | `tests/unit/test_ograf.cpp`: a layer whose graphic is gone shows an error |
| STA-10 | met | `<library>/tmp`, emptied at start (`src/ograf/library.cpp`) |
| STA-11 | met | Lab: full state volume: the old `config.json` stays, `config_save_failed` in the log, media goes on, and the API answers 507 (`tests/unit/test_config.cpp`, `test_ograf.cpp`, `test_httpserver.cpp`) |
| STA-12 | met | OGraf layers come back loaded, not played; the configured page is loaded |
| STA-13 | not applicable | No secrets are stored |

## 10. Export and import

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| EXP-1 | gap | The export has the settings, source, presets and sender states, but not the OGraf layer states and library |
| EXP-2 | met | `docs/api.md` |
| EXP-3 | met | The import replaces the document; it answers 409 while an OGraf layer holds a graphic and the mode would change (`docs/api.md`) |
| EXP-4 | met | The token is never exported |
| EXP-5 | met | The export has no media files; `docs/ograf.md` |

## 11. API and user interface

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| API-1 | met | `docs/api.md`, `docs/interact.schema.json`. No OpenAPI document (only recommended) |
| API-2 | met | `/api/v1/events`, `/api/v1/interact`; `tests/integration/interact_test.py` with a client that does not read |
| API-3 | met | The pages show the state of the server |
| API-4 | met | `API_TOKEN` or `BROWSER_API_TOKEN` (CFG-6) |
| API-5 | met | `/api/v1/info`, metric `info` |

## 12. Observability

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| OBS-1 | met | `/metrics` |
| OBS-2 | met | `mxl_browser_source_`; process CPU and memory use the standard `process_*` names |
| OBS-3 | met | No metric was renamed or removed |
| OBS-4 | met | Labels are fixed names (`src/ops/counters.cpp`) |
| OBS-5 | met | `info{version,…}` |
| OBS-6 | met | `timing_trusted` |
| OBS-7 | met | `realtime_active`; lab: 0 without and 1 with `--ulimit rtprio=10` |
| OBS-8 | met | `missed_grains_total`, `repeated_grains_total{reason}`, `late_paints_total`, `audio_underruns_total`, `mxl_write_failures_total` |
| OBS-9 | met | Text from counters under one lock that the tick thread does not wait for long; the effect was not measured on its own |
| OBS-10 | met | JSON to stderr with a level; write errors are logged at the first and then every 500th. Chromium's own messages are plain text |
| OBS-11 | met | `Metrics::render()` |

## 13. Previews

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| PRV-1 to PRV-7 | gap | The preview is a JPEG picture over the WebSocket of the web port, because operating the page needs a short delay (SPEC §7.3, §10.6). `PREVIEW_PUBLISH_URL` and the other `PREVIEW_*` settings are not read. The full picture is the output flow, which a monitoring function can show |
| PRV-8 | met | The preview needs no media server |

## 14. Widgets

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| WID-1 | met | `tests/unit/test_widgets.cpp` |
| WID-2 | met | `src/ops/widgets.cpp`, `web/src/components/WidgetPage.vue` |
| WID-3 | met | `tests/unit/test_widgets.cpp`, `tests/unit/test_config.cpp` |
| WID-4 | met | `tests/unit/test_widgets.cpp` |
| WID-5 | met | `theme` and `layers`: `tests/unit/test_widgets.cpp` |
| WID-6 | met | `WidgetPage.vue` |
| WID-7 | met | `min_size` 640×400 and 640×480; not checked again for this version |
| WID-8 | gap | The size of the touch targets was not checked |
| WID-9 | gap | The widget reconnects by itself; that it clearly shows a lost connection was not checked |
| WID-10 | met | Input to the page needs the Interact switch first; upload and delete are not in the widget |
| WID-11 | gap | With `BROWSER_API_TOKEN` set the widget asks for the token |
| WID-12 | met | `interaction` and `ograf` are unchanged; `layers` is optional |

## 15. Tally

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| TAL-1 to TAL-7 | not applicable | The function takes no part in tally and passes no signal through |

## 16. Resources, real time, security

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| SEC-1 | met | uid 1000 in the image; lab: also with uid and gid 12345 |
| SEC-2 | met | Lab: `--cap-drop ALL --security-opt no-new-privileges` |
| SEC-3 | met | Lab: `--read-only` with a tmpfs at `/tmp` (512 MB) and 1 GB `/dev/shm`; both were enough there |
| SEC-4 | not applicable | It writes its own domain |
| SEC-5 | met | OGraf ZIPs go to the disk, not to memory; size limits and path checks: `tests/unit/test_ograf.cpp` |
| RES-1 | met | `docs/performance.md`, README (CPU type named) |
| RES-2 | met | It does not bind threads to CPUs |
| RES-3 | not applicable | No memory checks |
| RES-4 | met | AVX2 is detected at run time (`src/convert/avx2.cpp`) |
| RES-5 | met | Lab: runs on its own CPU set |
| RES-6 | gap | The memory numbers in `docs/performance.md` are those of the processes; the history of the flows is not added |
| RT-1 | gap | Optional, but on by default (`BROWSER_REALTIME=true`); without the permission it has no effect |
| RT-2 | met | Priorities 10 and 9 |
| RT-3 | gap | The binary has no file capability; the permission comes from `RLIMIT_RTPRIO` (README) |
| RT-4 | met | Lab: no limit, all capabilities dropped: runs, logs `tick_priority_normal`, `realtime_active` 0 |
| RT-5 | gap | The tick thread takes short locks that other threads also use (SPEC §2.2) |
| GPU-1 | met | Optional; `docs/performance.md` (GPU 0 memory about 700 MiB in the 1.3.0 runs) |
| GPU-2 | met | `render_mode`, `render_degraded` |
| GPU-3 | met | Lab: runs on a shared GPU; the GPU process killed twice: counted, 0 missed grains, the page went on. A full GPU memory was not tested |
| CLS-1 to CLS-6 | not applicable | A production function, not a gateway or replication agent |

## 17. Image, repository, release

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| REL-1 | met | `X.Y.Z` and `X.Y.Z-codecs` are never moved (`docker/tag-free.sh`), and there are no short tags |
| REL-2 | met | Versions since 1.0.0 |
| REL-3 | met | Labels of the image 1.4.0 checked |
| REL-4 | met | A version tag runs the whole CI (unit, integration, AMWA) before the images are built, and the integration tests again on both images before they get their tags |
| REL-5 | met | `tests/integration/ci.sh`, `tests/integration/nmos_test.py`, `tests/unit/test_ids.cpp` |
| REL-6 | met | README, SPEC, CHANGELOG, LICENSE, THIRD_PARTY_NOTICES, `deploy/` |
| REL-7 | met | Tracked files searched on 27 December 2026 |
| REL-8 | gap | The release job writes the CHANGELOG section, tag, commit, digest and MXL commit. What the platform has to change, rollback and hardware tests must be written into the CHANGELOG by hand |
| REL-9 | gap | No fixed step for this yet |
