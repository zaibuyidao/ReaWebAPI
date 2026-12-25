# External Clients · SDK and HTTP protocol v1

[简体中文](external-native-protocol.zh-CN.md) · [Connections, services, events and binary streams](external-clients.md) · [SDK arguments and resources](native-api.md)

Starting in v0.3.10.20, external programs can call the C++ Native API Bridge over WebSocket or HTTP. Both transports use the same SDK registry, argument conversion, main-thread dispatch and resource management. REAPER and the extension must be running. Clients do not need an embedded web page, Lua relay, OSC or Python.

## Setup and trust

Open **Preferences → Plug-ins → ReaWebAPI → External Clients**, choose the options below, click **Apply**, then **Copy** the token. All switches default to off.

| Option | `ReaWebAPI.ini` under `[ExternalClients]` | Effect |
| --- | --- | --- |
| Enable External Client Server | `Enabled=1` | Enables WebSocket on `127.0.0.1`. `Port` defaults to `9123` |
| Enable HTTP API | `AllowHTTP=1` | Adds HTTP routes on the WebSocket port |
| Allow LAN access | `AllowLAN=1` | Extends enabled protocols to private and link-local IPv4 interfaces |

**Only share the token with trusted programs.** All authenticated clients can call `native.*` to change projects, invoke actions, access host files and execute Native scripts. Both `ws://` and `http://` send credentials and data in cleartext. Avoid public port forwarding. Keep tokens out of URLs, logs, client sources and public configuration. Enable LAN only on a trusted network. Regenerate rotates the token and disconnects all sessions.

## First request

Connect to `ws://127.0.0.1:9123/`. Each message is a UTF-8 JSON text. Send the authentication request, wait for success, then send request 2. The track count is illustrative.

```json
{"type":"request","id":1,"method":"auth.authenticate","params":{"token":"<64 lowercase hex digits>","protocolVersion":1}}
{"type":"response","id":1,"result":{"authenticated":true,"protocolVersion":1}}
{"type":"request","id":2,"method":"native.call","params":{"name":"CountTracks","args":[0]}}
{"type":"response","id":2,"result":8}
```

Native programs can use an HTTP/1.1 client directly. This example assumes a trusted environment variable `REAWEB_TOKEN`. Use `GET /api/v1/capabilities` to discover available methods.

```sh
curl --http1.1 -sS http://127.0.0.1:9123/api/v1/rpc \
  -H "Authorization: Bearer $REAWEB_TOKEN" \
  -H "Content-Type: application/json" \
  -d '{"type":"request","id":2,"method":"native.call","params":{"name":"CountTracks","args":[0]}}'
```

Each request contains `type:"request"`, `id`, `method` and `params`. Use an integer ID from 1 through 9007199254740991 unique among outstanding requests in this session. Send `{}` for empty parameters. A `type:"response"` carries the same ID and either `result` or `error`. Successful results can be `false`, `0` or `null`. Match out-of-order WebSocket responses by ID and independent `type:"event"` messages by `subscriptionId`.

## HTTP routes

Send `Authorization: Bearer <token>` on **every** request. Use a literal IPv4 address and a Host matching the server address and port. RPC requires `Content-Type: application/json` and a byte-counted `Content-Length`. Leave all other bodies empty. The server closes the TCP connection after each response. Use the exact paths below. There is no CORS interface, chunked upload, request compression, `Expect: 100-continue` or HTTP pipelining.

| Request | `X-ReaWeb-Session` | Success |
| --- | --- | --- |
| `GET /api/v1/info` | Optional | `system.getInfo` response envelope, ID 1 |
| `GET /api/v1/capabilities` | Optional | `system.getCapabilities` response envelope, ID 1 |
| `POST /api/v1/rpc` | Optional | One request and response as on WebSocket. HTTP uses Bearer authentication and rejects `auth.authenticate` |
| `POST /api/v1/session` | Omit | `{"session":"…","idleSeconds":120,"protocolVersion":1}` |
| `GET /api/v1/events` | Required | `{"events":[…]}` removes and returns all queued notifications in order. Can be empty |
| `DELETE /api/v1/session` | Required | `{"closed":true}` and releases the session |

An RPC without a session header has a temporary session lasting one request. Use it for a scalar query or a single `native.batch` or `native.run` that obtains and consumes its own handles. For handles across requests, project IDs, Undo or subscriptions, create a session first. Supply the returned `session` string in `X-ReaWeb-Session` alongside the Bearer header. Serialize requests within that session. LAN sessions are bound to the server address and client IP. Sessions expire after 120 idle seconds. DELETE when finished.

`events.subscribe`, `service.subscribe` and `stream.open` require a persistent session. To monitor playback, create the session, use `events.subscribe` with `{"event":"transport-state-changed"}`, poll GET events, then use `events.unsubscribe` with `{"subscriptionId":"…"}` and DELETE the session. WebSockets receive notifications directly. Both transports use the dedicated WebSocket endpoint returned by `stream.open` for binary packets. See [service and event formats and stream acknowledgement](external-clients.md). Ordinary HTTP calls need no WebSocket connection.

## SDK methods

`system.getCapabilities` exposes `http`, `fullApi`, `methods`, `services`, `events`, `stream` and `limits`. After authentication, `fullApi` is always `true` and `methods` includes the operations below. All accept an optional integer `projectEpoch` inside `params`. Obtain it from `system.getInfo` to guard a write against a changed project. Unknown parameter fields are rejected. Names are case-sensitive. Retired `api.call` and `api.batch` continue to return `UNKNOWN_METHOD`.

| Method | `params` | `result` |
| --- | --- | --- |
| `native.list` | `{}` | Array of all SDK names in this build, 879 in this version |
| `native.has` | `{"name":"CountTracks"}` | Whether this host supports a direct call. Unknown names return `false` |
| `native.describe` | `{"name":"GetTrack"}` | Availability and metadata. Check `available`, `runAvailable` and `reason`. Known entries may include `signature`, `parameters`, `returnType`, `requires` and `sdkLine` |
| `native.call` | `{"name":"GetTrack","args":[0,0]}` | Single SDK result. Omit `args` for no arguments |
| `native.batch` | `{"calls":[{"name":"GetAppVersion"}]}` | Ordered results of 1 to 2048 SDK calls |
| `native.run` | `{"source":"return CountTracks(input);","input":0}` | JSON return value of a synchronous QuickJS function body. `input` defaults to `null` |
| `native.read` | `{"handle":"…"}` | Contents of a readable registration or resource, e.g. an array of buffer bytes |
| `native.release` | `{"handle":"…"}` | Releases an owned resource and returns `null` |

`native.list` follows the generated SDK registry without an extra external allowlist. For offline code generation, read `ReaWebAPI/native-api.json` in the SDK package and query host availability at runtime. Availability still depends on the host version, platform, object types, required SDK functions, window context and existing Bridge adapters. An external session has no WebView of its own to supply as `self`. Check `native.describe` before relying on a name, especially inside a script. See [Native API conventions](native-api.md) and [SDK validation records](https://github.com/zaibuyidao/ReaWebAPI/blob/main/docs/native-api/validation/comparison.md).

### Values, handles and batches

Use the C++ SDK name and argument order. Integer `0` selects the current project. Tracks are zero-based. Use `null` placeholders for output pointers and initial values for in/out pointers. Text capacities count UTF-8 bytes including the terminating NUL. Scalar results are direct, `void` gives `null`, output parameters generally give `{"returnValue":…,"out":{…}}`, and signed 64-bit values use `{"int64":"decimal"}`. The Native API guide covers specific overloads, buffers and resource methods.

`GetTrack` and similar calls return `{"handle":"…"}` or `null`. Pass the whole object as an SDK argument. For `native.read` and `native.release` use the object as `params`. For a resource method, use `native.call` with `name:"method"` and the resource object, method name and method arguments in `args`. `method`, `read` and `release` are Bridge helpers. Borrowed tracks need no release. Handles are scoped to one session and are distinct from project IDs in event notifications.

```json
{"type":"request","id":3,"method":"native.batch","params":{"calls":[{"name":"GetTrack","args":[0,0]},{"name":"GetMediaTrackInfo_Value","args":[{"$result":0},"D_VOL"]}]}}
{"type":"response","id":3,"result":[{"handle":"…"},0.5]}
```

This example requires a track. An entire positional argument `{"$result":0}` refers to an earlier result by zero-based index. Only top-level arguments are replaced. Batch structure, names and references are checked first. Execution stops at the first error. `error.details` may include `index`, `api`, `completed` and `cause`. **Completed writes remain in effect.** Use a script for conditional logic.

```json
{"type":"request","id":4,"method":"native.run","params":{"source":"const t = GetTrack(0, input.index); return t ? GetMediaTrackInfo_Value(t, 'D_VOL') : null;","input":{"index":0}}}
```

The Native script environment offers synchronous SDK functions without a DOM. Limits are 32768 source bytes, 256 KiB each for input and result, 2048 SDK calls and an 8 MiB QuickJS heap. The task compute budget is about 25 ms with the existing Bridge accounting for host interactions. REAPER runs SDK calls on its main thread. Modal dialogs can extend elapsed time. Prefer batches and subscriptions during shows and avoid blocking operations.

## Errors and recovery

```json
{"type":"response","id":5,"error":{"code":"PROJECT_CHANGED","message":"The current project changed"}}
```

Check `error.code` even for HTTP 200. HTTP errors use `{"error":{"code":"…","message":"…"}}` without a request ID. A disabled HTTP listener, mismatched Host, duplicate or oversized headers, or exhausted socket capacity may cause a direct disconnect.

| Status or code | Recovery |
| --- | --- |
| HTTP 400, 413, 415, 417 | Check JSON, ID, length, media type and headers. Allow about 8 KiB for headers and at most 64 MiB for a body |
| HTTP 401, `AUTH_REQUIRED`, `AUTH_FAILED`, `PROTOCOL_MISMATCH` | Check credentials and protocol. Authenticate WebSocket within 5 seconds |
| HTTP 404, 409, 410, 503 | Check route, recreate an invalid session, wait for an in-flight request on `SESSION_BUSY` or release unused sessions |
| `SESSION_REQUIRED` | Create a persistent HTTP session first |
| `UNKNOWN_METHOD`, `UNKNOWN_API`, `HOST_UNAVAILABLE`, `INVALID_ARGUMENT` | Inspect `methods` and `native.describe`. Check argument order and types |
| `PROJECT_CHANGED`, `INVALID_HANDLE`, `NATIVE_CANCELLED` | Refresh the project and reacquire objects |
| `UNDO_BUSY`, `RESOURCE_BUSY` | Wait for current work to finish. Pair Undo calls promptly in the same session and project |
| `REQUEST_EXPIRED`, `NATIVE_TIMEOUT`, `NATIVE_CALL_LIMIT`, `NATIVE_DATA_LIMIT`, `RESPONSE_LIMIT` | Split work and data. Check state before retrying a write after a timeout or disconnect |

Both transports share 16 control session slots. Each session supports up to 128 outstanding requests, 256 subscriptions, 256 outgoing messages and a 64 MiB queue budget in each direction. JSON nesting is limited to 64 levels. Requests waiting over 25 seconds expire. Ending a session releases its Native resources. Disabling HTTP removes HTTP sessions. Disabling LAN removes remote sessions. Reacquire handles after project reload, project switch, object deletion or session loss. After reconnect, authenticate again, resubscribe and reopen streams.

## Working examples

- [Browser + Rust + WASM](../examples/integrations/browser-rust-wasm/README.md) reads playback position and controls play, pause and stop over WebSocket.
- [Native Application + HTTP Client](../examples/integrations/native-http-client/README.md) uses C++17 to open an HTTP session, read the first track’s gain and close the session without a browser.
