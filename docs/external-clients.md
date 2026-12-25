# External Clients

[简体中文](external-clients.zh-CN.md)

External Clients are an optional entry point in the ReaWebAPI native extension on Windows, macOS and Linux. ReaWebAPI owns services, monitors, streams and main-thread dispatcher. Existing WebView and Lua Backend interfaces remain available independently.

## SDK and HTTP

[Full wire protocol, SDK calls and HTTP sessions](external-native-protocol.md) · [Browser + Rust + WASM](../examples/integrations/browser-rust-wasm/README.md) · [Native Application + HTTP Client](../examples/integrations/native-http-client/README.md)

Starting with v0.3.10.20, enable the server and authenticate with the token to use the C++ SDK Bridge through `native.*` over WebSocket. For HTTP clients, also select **Enable HTTP API**. Both protocols share a port and token.

## Configuration

In **Preferences → Plug-ins → ReaWebAPI → External Clients**, check **Enable External Client Server** and click **Apply**. The server and **Allow LAN access** are both off by default. Enabling the server alone binds only `127.0.0.1`, with port `9123` by default. Changes apply without restarting REAPER.

The first enable generates a 256-bit random access token. Settings use the `[ExternalClients]` section of `ReaWebAPI.ini` in the REAPER resource directory. **Copy** copies the token. **Regenerate** persists a new token and immediately disconnects all External Sessions. **Restore defaults** disables the server, LAN access and HTTP and restores port `9123` on Apply, retaining the token.

Connect to `ws://127.0.0.1:9123`. The token grants access to the exposed native operations and must be treated as a credential. Send it in `auth.authenticate`, never in the control URL. No WebView, Lua backend or JavaScript SDK is required. The server supports 16 concurrent connections and requires authentication within five seconds.

## LAN access

Starting with v0.3.10.20, enable the server, check **Allow LAN access** (`AllowLAN=1` under `[ExternalClients]`) and click **Apply**.

1. Connect the client and the REAPER computer to a trusted network. For example, if the computer’s address is `192.168.1.10`, connect to `ws://192.168.1.10:9123`. Use the configured port and a numeric IPv4 address. Hostnames are unsupported.
2. Authenticate with the same token within five seconds using the protocol below. To try the [demo](../examples/integrations/external-client/README.md) on another device, enter the **REAPER host**, port and token.
3. If the firewall blocks access, allow the configured TCP port only from the trusted subnet. Control and binary streams use separate WebSocket connections on that same LAN port. Use the endpoint returned by `stream.open` from the same client IP and with the same server address.

At activation, the server binds the computer’s active private and link-local IPv4 addresses (`10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`, `169.254.0.0/16`), which can include VPNs and virtual adapters. LAN peers must also use these ranges. After changing networks or host addresses, disable LAN access, apply and enable it again. Disabling LAN access closes remote sessions and streams while preserving loopback connections.

**Use a trusted network.** The `ws://` connection carries tokens and data in cleartext. Avoid public port forwarding. Use **Regenerate** if the token may have been exposed. The WebView stream listener and Origin checks remain local and unchanged.

Disabling the server releases the module’s network thread and sessions. To omit the entire module and its settings from a build, configure CMake with `-DREAWEB_EXTERNAL_CLIENTS=OFF`. The default build includes the module.

## Protocol version 1

The following authentication exchange applies to WebSocket. HTTP authenticates every request with a Bearer token. Both transports use the same RPC envelope and methods.

```json
{"type":"request","id":1,"method":"auth.authenticate","params":{"token":"<access-token>","protocolVersion":1}}
```

```json
{"type":"response","id":1,"result":{"authenticated":true,"protocolVersion":1}}
```

Wait for the authentication response before sending other methods. Authentication failure or unsupported protocol version returns an error and closes the connection. Unauthenticated methods return `AUTH_REQUIRED`.

Requests use positive JavaScript-safe integer IDs, unique among pending requests on that connection. Responses may arrive out of order. Each accepted request receives one response while the connection remains open. Malformed JSON, invalid IDs, duplicate pending IDs and transport queue overflow close the connection. JSON nesting is limited to 64 levels. The control channel accepts text messages, including fragmented messages, and WebSocket ping/pong.

```json
{"type":"response","id":2,"error":{"code":"INVALID_ARGUMENT","message":"Wrong argument count"}}
```

Authenticated calls to the retired methods `api.call` and `api.batch` return `UNKNOWN_METHOD`. For project queries, call `runtime.getProjectSummary` through `service.invoke`.

| Method | `params` | Result |
| --- | --- | --- |
| `auth.authenticate` | `{ token, protocolVersion: 1 }` | `{ authenticated: true, protocolVersion: 1 }` |
| `system.getInfo` | `{}` | Extension version, protocol version, REAPER version, project epoch |
| `system.getCapabilities` | `{}` | Methods, services, events, streams and limits |
| `service.invoke` | `{ service, method, payload? }` | Service result |
| `service.send` | `{ service, method, payload? }` | `{ accepted: true }` |
| `service.subscribe` | `{ service, event }` | `{ subscriptionId }` |
| `service.unsubscribe` | `{ subscriptionId }` | `true` |
| `events.subscribe` | `{ event }` | `{ subscriptionId }` |
| `events.unsubscribe` | `{ subscriptionId }` | `true` |
| `stream.open` | `{ name }` | `{ consumerId, endpoint, ticket, info }` |
| `stream.close` | `{ consumerId }` | `true` |
| [`native.*`](external-native-protocol.md) | Discovery, single and batch calls, scripts and resources | SDK results |

Parameter objects reject unknown fields. An omitted service payload is JSON `null`. Unknown or foreign subscription/consumer IDs return `INVALID_ARGUMENT`.

## Direct SDK controls

**Only share the token with trusted applications.** All authenticated clients can change projects, access host files, run actions and execute Native scripts.

The [browser demo](../examples/integrations/external-client/README.md) uses `native.call`, `native.batch` and `native.run`. This example uses its authenticated `call` function to set the first track’s linear gain to 0.5 and unmute it. Use a rehearsal project.

```js
const {projectEpoch} = await call('system.getInfo');
const sdk = (name, ...args) => call('native.call', {name, args, projectEpoch});
const track = await sdk('GetTrack', 0, 0);
if (track) {
  await sdk('SetMediaTrackInfo_Value', track, 'D_VOL', 0.5);
  await sdk('SetMediaTrackInfo_Value', track, 'B_MUTE', 0);
}
```

| Demo operation | SDK calls and behavior |
| --- | --- |
| Play, pause, stop | Check `GetPlayState` before invoking `OnPlayButton`, `OnPauseButton` or `OnStopButton` so a repeated pause never resumes playback |
| Navigate regions | Enumerate with `CountProjectMarkers` and `EnumProjectMarkers3`, choose relative to playback or the edit cursor and seek with `SetEditCurPos2` |
| Switch project tabs | Obtain project handles with `EnumProjects` and switch via `SelectProjectInstance`. Stop the previous project and resume playback if it was playing. Block switching during recording |
| Track gain and mute | Pass a `GetTrack` handle to `SetMediaTrackInfo_Value` with `D_VOL` or `B_MUTE`. The demo accepts linear gain from 0 to 4, with 1 at 0 dB |
| FX parameters | Verify the target with `TrackFX_GetFXGUID`, call `TrackFX_SetParamNormalized` with a value from 0 to 1 and `TrackFX_EndParamEdit`, then read the result back |

See the `sdk-controls` script in the demo’s `index.html`. Refresh `projectEpoch` and handles after switching or reloading projects. Only registered native services appear in service discovery. See the [SDK and HTTP protocol](external-native-protocol.md).

## Services and events

Registered native services share the existing registry and ABI, 1 MiB payload/result limit, 30-second invoke timeout, input dispatch and cancellation. ABI 1 callbacks receive `window_id == 0` for External requests because these callers have no window. Invoke replies route to the owning session. Existing positive Window ID event targets remain WebView-only. Broadcast service events reach subscribed WebViews and External Sessions. Services that require a real window can reject External requests.

Native Events share the existing monitor sources, snapshots, `projectEpoch`, `revision`, `available` and coalescing/invalidation behavior:

`track-selection-changed`, `track-state-changed`, `transport-state-changed`, `projects-state-changed`, `marker-list-changed`, `region-list-changed`, `current-region-changed`, `loop-points-changed`, `time-selection-changed`.

```json
{"type":"event","subscriptionId":"<opaque>","event":"transport-state-changed","data":{"available":true,"projectEpoch":1,"revision":2,"state":1,"playing":true,"paused":false,"recording":false,"position":8.5,"cursor":4,"rate":1,"loop":false,"tempo":120}}
```

Use the nine names above for new subscriptions. Their previous names are also accepted for compatibility. Each subscription has its own ID and notifications use the name requested at subscription time. `track-selection-changed` and `trackSelectionChanged` return the same Native Monitor payload, including `invalidated` and `available`.

Transport subscriptions to `transport-state-changed` include the master tempo in BPM when available. The legacy `transportChanged` subscription keeps its original fields and notifications.

Service events also include `service`. A service unload rejects pending invokes and emits `unloaded` before removing its subscriptions. For External `projects-state-changed` events, `activeProject` matches an ID in `projects[]` when a project is active. IDs are opaque and scoped to the connection. Project loads and reconnects invalidate prior IDs. Each session supports at most 256 subscriptions.

## Binary streams and lifecycle

`stream.open` attaches a consumer to an already registered producer. `endpoint` is the complete WebSocket URL, including the single-use `ticket`. Connect within ten seconds. The ticket is bound to the External Session and target stream and does not depend on a WebView Origin. Access tokens are not stream tickets.

Use the existing [Native Stream binary packet and acknowledgement protocol](native-streams.md). After consuming a packet, send binary byte `0x01`. The control connection never carries stream packets. WebView streams retain their existing Origin validation. The shared stream hub permits 64 attached consumers across all callers.

Disconnect, server disable, token regeneration and extension unload cancel the affected session's pending invokes, subscriptions, project IDs and consumers. They do not unregister shared services or stop producers used by other callers. REAPER state and native resource limits are shared across callers.

Control requests and responses are bounded to 64 MiB, with at most 128 pending requests and 256 queued outbound messages per connection. Each direction has a 64 MiB per-connection queue budget. Response accounting is conservative and may reject a heavily nested value before its serialized size reaches that limit. Slow outbound connections time out after 30 seconds. `system.getCapabilities` reports the principal native limits and current registrations.

## Demo

Open [the standalone Demo](../examples/integrations/external-client/README.md) in a browser. It covers authentication, discovery, project and transport queries through the runtime service, events and existing binary streams.
