# Runtime diagnostics

**English** | [简体中文](diagnostics.zh-CN.md)

On Windows, macOS and Linux, open **Preferences → Plug-ins → ReaWebAPI → Diagnostics**. Click **Apply** or **OK** to update running windows. You can close Preferences while reproducing an issue.

## Choose a mode

| Mode | What runs |
| --- | --- |
| **Off** | Stops automatic diagnostic reports, health probes, diagnostic timing and new log records. Previously queued writes can finish. Existing files stay on disk. |
| **Basic (errors)** | Default. Persists ERROR events for all Apps and the Runtime. **Include warnings** adds WARN. There are no periodic health probes. Each window keeps up to 16 recent in-memory entries, including explicit JavaScript logs. |
| **Debug** | Filters events by target and category, including errors. Allows INFO and DEBUG and keeps up to 200 matching in-memory entries per window. Selected categories determine which probes and timings run. |

Normal request deadlines, resource limits, device and stream state, and error returns remain available in all modes. Explicit calls such as `reaper.debug.log()` can still print to the REAPER console in Off. **Open log folder** opens or creates the log directory.

## Capture one App or JSFX instance

1. Open the App or FX editor, select **Debug**, then click **Refresh** if the window opened after Preferences.
2. Choose **Target**. For example, to trace just one copy of a meter, pick its **JSFX #** entry using its track or chain and FX index. The **App** entry covers every copy with that App ID.
3. Select at least one category. To investigate a freeze, start with **WebView**, **JavaScript** and **Performance**. Add **JSFX** for native-channel and binding events.
4. Choose **Stop** and click **Apply**. **5 min**, **15 min** and **30 min** return to Basic on the first host tick after expiry. With **Manual**, return to Basic or Off and apply when finished.
5. Reproduce the issue, click **Open log folder**, and inspect the latest records for the affected window or FX.

| Target | Scope |
| --- | --- |
| **All apps and Runtime** | All windows and events without an assigned App, including early platform initialization. |
| **App** | Every instance with that exact ID. Use **+ App** to append other running Apps. |
| **App IDs below (comma-separated)** | Type IDs to capture startup before opening a window. Get an ID from `await reaper.app.getId()` or `(await reaper.lifecycle.ready).webRuntime.appId` in its DevTools console. Use distinct IDs of 1–240 lowercase ASCII letters, digits or hyphens, without spaces. The list allows 4,095 characters including commas. |
| **Window #** | One Runtime window. |
| **JSFX #** | One live FX instance, including its cached editor. Probes pause while the editor is parked. |

**Refresh** preserves the selected identity. If the window or FX has disappeared, choose another target. Window and FX numbers are local to this Runtime session. Timed captures and single-window or single-FX captures restart in **Basic**. Manual App and Runtime captures persist across restarts in `ReaWebAPI.ini`.

When upgrading legacy settings, disabled switches map to Basic. App-only debugging with a valid `TargetAppId` selects that App. Legacy `RuntimeDebug=1` takes precedence and selects all targets with the JavaScript category unchecked. Enable that category explicitly to include JavaScript logs.

## Select the right categories

| Category | INI bit | Coverage |
| --- | ---: | --- |
| WebView | 1 | Creation, navigation, bridge liveness, lifecycle, isolation and process failures |
| JavaScript | 2 | Page log levels and increases in browser error counters |
| Native API | 4 | Native and general API calls, host-message channels |
| JSFX | 8 | Instance binding, editor attachment, parking, native sessions and invalidation |
| Audio | 16 | Audio, meter, peak and loudness API events |
| Video | 32 | Video API events |
| Streams | 64 | Stream and realtime API events |
| Performance | 128 | Native request timing, slow completions, stalled requests and host timer gaps |

The `Categories` value in `[Diagnostics]` is the sum of the selected bits (255 for all). Only WebView, JavaScript and Performance require periodic page reports. For example, JSFX alone traces FX events without a heartbeat. Select WebView to log probe results, and Performance alongside the relevant API category to include call durations.

## Read a snapshot

In a WebView, inspect `(await reaper.debug.getDiagnostics()).bridgeHealth`. Lua can read `reaper.ReaWeb_GetDiagnostics(windowId)`. The Demo panel requests a snapshot on opening or refresh. These requests work even in Off and do not start monitoring. The JavaScript call may first test WebGL2 and local Worker support once per document. Required cross-origin isolation also triggers capability testing. Results appear under `webRuntime`. See [isolation diagnostics](frontend.md#app-level-cross-origin-isolation).

For an active window, `bridgeHealth.categories` is its matched category mask, `enabled` indicates periodic monitoring, and `performance` indicates timing. A positive mask with `enabled: false` is valid. `probePending` and `unresponsive` describe the current probe. The remaining fields reflect the last accepted report. Native counters under `nativeBridge` are collected during Performance monitoring. An intermediate `started` notification does not count as a completed response.

The snapshot also includes shared host state. The Audio category enables audio callback counters, and Performance enables JSFX editor discovery timing. These measurements describe shared subsystems, even when logging is limited to one target.

The Runtime retains up to 32 recent closed-window records. A matching Debug window can retain its final snapshot until the diagnostic configuration changes. Other windows keep a short record with the stage, window ID, App ID, document generation and last error.

If an App only needs the FX identity, use `await host.getIdentity()` on the connection returned by `connectJSFX()` when `features.identity` is available. This returns the FX GUID and binding metadata without collecting a full snapshot.

## Interpret the events

Each ready, visible, monitored window normally receives one probe every five seconds. Hidden windows, parked editors, navigation and lifecycle cleanup pause probing. Browser counters reset on enable and navigation. Requests already in progress start aging from enable time and may lack a method name.

| Event | Meaning |
| --- | --- |
| `bridge.health` | The page replied. Healthy reports use DEBUG. |
| `bridge.unresponsive` / `bridge.responsive` | No reply for 15 seconds / reply resumed. The page or either communication direction may be blocked. |
| `bridge.slow` | Round trip took at least one second. |
| `bridge.probe.fail` | The probe could not be sent. The App stays open. |
| `bridge.request.stalled` | The page responded while the oldest pending request reached 30 seconds. Long dialogs or asynchronous operations may legitimately cross this threshold. |
| `runtime.tick.delayed` | The host timer resumed after a gap of at least two seconds. Sleep, a modal dialog or a host stall can cause this. The Runtime discards outstanding probes. |
| `api.slow` | At least 500 ms from native receipt to preparing the reply, including queueing and asynchronous work. |
| `javascript.health.warning` | Timeouts, queue rejections, send failures, script errors, rejected promises, callback errors or stream failures increased. |
| `webview.process.fail` | The platform reported a WebView process failure. |
| `webRuntime.isolation.fail` | A pre-handshake isolation failure. Includes the requested policy, document generation and selected browser results. |

A timed-out probe triggers one warning. The Runtime makes up to three retries with backoff and can resume after new page traffic. Stale replies are ignored. Slow probes, send failures and slow API completions share a 30-second cooldown per window. Host gaps have a 30-second Runtime cooldown. A stalled request warns once until its age drops below threshold or monitoring resets.

Compare `pagePending`, `oldestAgeMs`, `oldestStarted`, `method` and `timeoutMethod` with `pendingCalls`, `queuedCalls` and `outputPending`. Check `activeStreams` and changes in `streamPackets` against transport state. A stopped transport can leave packet counts unchanged. `scriptLine` and `scriptColumn` omit the source URL. `api.fail` can include the method, service and operation.

Probes reuse the host timer. A blocked REAPER UI thread cannot issue new probes or enqueue new events. A process dump may be needed to investigate a persistent hang. FX invalidation and session changes alone cannot establish a recompile. `lua.channel.begin/end` describe observed message-channel activity. The Runtime has no reliable signal for an arbitrary Lua script exiting while its window stays open.

## Log storage and limits

Logs are UTF-8 JSON Lines under `<REAPER resource path>/ReaWebAPI/Diagnostics/`. `runtime.log` holds Runtime events. `app-<appId>.log` includes the App and its associated Runtime events, so a single Runtime event can appear in both files. Each file has a 2 MiB limit and three numbered backups. The directory retains up to 64 managed files, removing the oldest as needed.

Use UTC `time`, `level`, `scope`, `event`, `sessionId`, `appId`, `windowId`, `result` and `threadId` to correlate records. JSFX records can include `fxInstanceId`, `fxGuid`, `fxIndex`, `fxLocation`, `fxSessionId` and `activation`. Container indices keep their host encoding. Diagnostic files exclude free-form text, URLs, arguments, message bodies, authentication tokens and audio samples. Console output and in-memory snapshots can contain message text.

The UI submits structured events to a bounded queue. A worker starts on demand and writes batches. Audio callbacks never write diagnostic files. Reserved capacity prioritizes warnings and errors. `queueDropped` reports queue loss. Each App/window/event/severity combination allows 20 entries per second, with `suppressed` on a later entry for that combination. Disk failures are isolated from the Runtime. Abrupt termination can lose queued records.
