# External Clients · SDK 与 HTTP 协议 v1

[English](external-native-protocol.md) · [连接、Service、事件和二进制流](external-clients.zh-CN.md) · [SDK 参数与资源约定](native-api.zh-CN.md)

从 v0.3.10.20 起，外部程序可通过 WebSocket 或 HTTP 直接调用 ReaWebAPI 的 C++ Native API Bridge。两个入口使用相同的 SDK 注册表、参数转换、主线程调度和资源管理。程序不需要 REAPER 窗口中的网页、Lua 转发脚本、OSC 或 Python 环境。REAPER 进程及扩展需要运行。

## 开启与授权

打开 **Preferences → Plug-ins → ReaWebAPI → External Clients**，按需勾选后点击 **Apply**。首次启用后用 **Copy** 获取 Token。以下选项均默认关闭。

| 选项 | `ReaWebAPI.ini` 的 `[ExternalClients]` 键 | 作用 |
| --- | --- | --- |
| Enable External Client Server | `Enabled=1` | 在 `127.0.0.1` 启用 WebSocket，`Port` 默认 `9123` |
| Enable HTTP API | `AllowHTTP=1` | 在同一端口启用 HTTP 路径，保留 WebSocket |
| Allow LAN access | `AllowLAN=1` | 将已启用的协议扩展到私有及链路本地 IPv4 网卡 |

**仅向可信程序提供 Token。** 通过认证的客户端均可调用 `native.*`，包括修改工程、调用动作、读写宿主文件及执行 Native 脚本。`ws://` 和 `http://` 均为明文，请勿向公网转发，勿在 URL、日志、网页源码或可公开访问的配置中保存凭据。仅在需要时开启局域网。Regenerate 会更换 Token 并断开全部会话。

## 快速调用

浏览器使用 `ws://127.0.0.1:9123/`。每条消息为一段 UTF-8 JSON 文本。先发送认证并等待成功，再发送第 2 条请求。示例中的轨道数仅作演示。

```json
{"type":"request","id":1,"method":"auth.authenticate","params":{"token":"<64 位小写十六进制 Token>","protocolVersion":1}}
{"type":"response","id":1,"result":{"authenticated":true,"protocolVersion":1}}
{"type":"request","id":2,"method":"native.call","params":{"name":"CountTracks","args":[0]}}
{"type":"response","id":2,"result":8}
```

原生程序只需 HTTP/1.1 客户端。下例假设调用进程已从可信位置读取环境变量 `REAWEB_TOKEN`。可用 `GET /api/v1/capabilities` 查看可用方法。

```sh
curl --http1.1 -sS http://127.0.0.1:9123/api/v1/rpc \
  -H "Authorization: Bearer $REAWEB_TOKEN" \
  -H "Content-Type: application/json" \
  -d '{"type":"request","id":2,"method":"native.call","params":{"name":"CountTracks","args":[0]}}'
```

请求固定包含 `type:"request"`、`id`、`method`、`params`。`id` 取 1 至 9007199254740991，同一会话未完成的请求之间不可重复。无参数时传 `{}`。响应 `type:"response"` 原样带回 `id`，包含 `result` 或 `error`，成功的 `result` 可能是 `null`、`false` 或 `0`。WebSocket 响应可能乱序，按 `id` 匹配。独立的 `type:"event"` 按 `subscriptionId` 匹配。

## HTTP 路由

每个请求均须携带 `Authorization: Bearer <Token>`。使用 IPv4 字面地址，`Host` 须与连接目标及端口一致。发往 `/api/v1/rpc` 的请求体使用 `Content-Type: application/json` 和以字节计的 `Content-Length`。其余路径不发送正文。每次响应后关闭 TCP 连接。无跨域 CORS 接口、分块上传、压缩请求体、`Expect: 100-continue` 或流水线支持。请按表中路径原样访问。

| HTTP 请求 | 会话头 `X-ReaWeb-Session` | 成功响应 |
| --- | --- | --- |
| `GET /api/v1/info` | 可选 | 等价 `system.getInfo`，响应信封的 `id` 为 1 |
| `GET /api/v1/capabilities` | 可选 | 等价 `system.getCapabilities`，`id` 为 1 |
| `POST /api/v1/rpc` | 可选 | 单条 JSON 请求与响应，同 WebSocket。HTTP 使用 Bearer 认证，不能调用 `auth.authenticate` |
| `POST /api/v1/session` | 不传 | `{"session":"…","idleSeconds":120,"protocolVersion":1}` |
| `GET /api/v1/events` | 必填 | `{"events":[…]}`，按队列顺序一次取走当前通知，可能为空 |
| `DELETE /api/v1/session` | 必填 | `{"closed":true}`，释放该会话 |

不带会话头的 RPC 使用一次性会话。可直接读取数值，或在单个 `native.batch`、`native.run` 内取得并使用对象。跨请求复用句柄、工程 ID、Undo 或订阅时，先创建会话，将返回的 `session` 字符串放到后续请求的 `X-ReaWeb-Session` 中。始终附带 Bearer。串行请求，每个会话一次处理一条。局域网会话绑定服务地址和客户端 IP。空闲 120 秒后失效，用完主动 DELETE。

`events.subscribe`、`service.subscribe` 和 `stream.open` 需要持久会话。示例顺序为创建会话 → RPC `events.subscribe` 传 `{"event":"transport-state-changed"}` → 定期 GET events → RPC `events.unsubscribe` 传 `{"subscriptionId":"…"}` → DELETE 会话。WebSocket 客户端直接接收通知。两种协议都通过 `stream.open` 返回的独立 WebSocket 端点传输二进制数据，参见[事件、Service、流格式与确认](external-clients.zh-CN.md)。创建会话时无需建立 WebSocket。

## 完整 SDK 调用

`system.getCapabilities` 返回 `http`、`fullApi`、`methods`、`services`、`events`、`stream` 和 `limits`。认证成功后 `fullApi` 恒为 `true`，`methods` 包含下表方法。所有 `params` 均可附加整数 `projectEpoch`，取自 `system.getInfo`，在写入前检查目标工程是否已改变。拒绝未定义的参数字段。方法和 SDK 名称区分大小写。旧 `api.call` 和 `api.batch` 继续返回 `UNKNOWN_METHOD`。

| 方法 | `params` | `result` |
| --- | --- | --- |
| `native.list` | `{}` | 当前 Bridge 的全部 SDK 名称数组，此版本 879 项 |
| `native.has` | `{"name":"CountTracks"}` | 当前宿主可直接调用时为 `true`，未知名称为 `false` |
| `native.describe` | `{"name":"GetTrack"}` | SDK 元数据及可用性。检查 `available`、`runAvailable`、`reason`。已知入口可包含 `signature`、`parameters`、`returnType`、`requires`、`sdkLine` 等 |
| `native.call` | `{"name":"GetTrack","args":[0,0]}` | 单次 SDK 返回值。无参数可省略 `args` |
| `native.batch` | `{"calls":[{"name":"GetAppVersion"}]}` | 1 至 2048 次调用，按顺序返回数组 |
| `native.run` | `{"source":"return CountTracks(input);","input":0}` | QuickJS 同步函数体的 JSON 返回值，`input` 缺省为 `null` |
| `native.read` | `{"handle":"…"}` | 读取支持读取的注册或资源，如缓冲区字节数组 |
| `native.release` | `{"handle":"…"}` | 释放可释放的自有资源，成功返回 `null` |

`native.list` 随现有 SDK 注册表生成，外部模块没有另设函数白名单。离线生成客户端绑定可读取 SDK 包中的 `ReaWebAPI/native-api.json`，运行时再查询宿主可用性。宿主版本、平台、对象类型、SDK 依赖、窗口上下文及 Bridge 的既有适配规则仍然适用。外部会话没有自己的 WebView，不能把 `self` 当作一个真实窗口。请用 `native.describe` 区分直接调用和脚本调用的可用性，不要依据名称存在就断定能执行。详见 [SDK 约定](native-api.zh-CN.md) 和 [SDK 验收记录](https://github.com/zaibuyidao/ReaWebAPI/blob/main/docs/native-api/validation/comparison.md)。

### 参数、句柄与批处理

采用 C++ SDK 的名称和参数顺序。当前工程用整数 `0`，轨道从 `0` 编号。输出指针用 `null` 占位，输入输出指针给初始值。字符串缓冲区的容量按 UTF-8 字节计，含终止符。标量直接返回，`void` 返回 `null`，带输出参数的结果通常为 `{"returnValue":…,"out":{…}}`，有符号 64 位整数使用 `{"int64":"十进制值"}`。具体重载、缓冲区及资源方法以 Native Bridge 文档为准。

`GetTrack` 等返回 `{"handle":"…"}` 或 `null`。把整个对象作为下一次 SDK 的参数。`native.read` 和 `native.release` 直接用该对象作为 `params`。资源方法使用 `native.call`，`name` 为 `method`，`args` 依次放资源对象、方法名和方法参数。`method`、`read`、`release` 是 Bridge 辅助函数。借用的轨道句柄不需要释放。句柄不可跨会话使用，也不可与工程事件中的会话 ID 混用。

```json
{"type":"request","id":3,"method":"native.batch","params":{"calls":[{"name":"GetTrack","args":[0,0]},{"name":"GetMediaTrackInfo_Value","args":[{"$result":0},"D_VOL"]}]}}
{"type":"response","id":3,"result":[{"handle":"…"},0.5]}
```

示例要求至少一条轨道。`{"$result":0}` 作为一个完整位置参数，引用从 0 开始的较早结果。仅替换顶层参数，不展开嵌套字段。批处理先验证调用结构、名称及引用，再依次调用。运行错误停止后续操作，`error.details` 可带 `index`、`api`、`completed` 和 `cause`。**已完成的写入不会自动回滚。** 需条件判断时可使用脚本。

```json
{"type":"request","id":4,"method":"native.run","params":{"source":"const t = GetTrack(0, input.index); return t ? GetMediaTrackInfo_Value(t, 'D_VOL') : null;","input":{"index":0}}}
```

脚本仅运行在 Native Bridge 环境，使用同步 SDK 函数，不依赖 DOM。源码上限 32768 字节，输入和结果各 256 KiB，最多 2048 次 SDK 调用，QuickJS 堆 8 MiB。任务计算预算约 25 ms，宿主交互沿用 Bridge 计时规则。SDK 在 REAPER 主线程执行，模态对话框等可能使实际响应时间更长。演出中请避开阻塞交互，优先批量读取和事件订阅。

## 错误与恢复

```json
{"type":"response","id":5,"error":{"code":"PROJECT_CHANGED","message":"The current project changed"}}
```

RPC 失败也可返回 HTTP 200，始终检查 `error.code`。HTTP 层错误返回 `{"error":{"code":"…","message":"…"}}`，无请求 ID。HTTP 未开启、Host 不匹配、重复请求头、超长请求头或连接耗尽时，连接可能直接关闭。

| 类别 | 处理 |
| --- | --- |
| HTTP 400、413、415、417 | 检查 JSON、ID、长度、媒体类型及请求头。请求头限约 8 KiB，正文上限 64 MiB |
| HTTP 401，`AUTH_REQUIRED`、`AUTH_FAILED`、`PROTOCOL_MISMATCH` | 核对 Token 和协议版本。WebSocket 须在 5 秒内认证 |
| HTTP 404、409、410、503 | 检查路径或重建失效会话，`SESSION_BUSY` 时等待上一次请求完成，达到连接上限时释放空闲连接 |
| `SESSION_REQUIRED` | 请先创建持久 HTTP 会话 |
| `UNKNOWN_METHOD`、`UNKNOWN_API`、`HOST_UNAVAILABLE`、`INVALID_ARGUMENT` | 核对 `methods` 和 `native.describe`，检查参数顺序与类型 |
| `PROJECT_CHANGED`、`INVALID_HANDLE`、`NATIVE_CANCELLED` | 重新查询工程与对象，丢弃旧句柄 |
| `UNDO_BUSY`、`RESOURCE_BUSY` | 等待当前操作结束。Undo 分组应在同一会话和工程内及时配对结束 |
| `REQUEST_EXPIRED`、`NATIVE_TIMEOUT`、`NATIVE_CALL_LIMIT`、`NATIVE_DATA_LIMIT`、`RESPONSE_LIMIT` | 缩短任务、拆分数据。超时或断线后先查状态，避免盲目重放写入 |

协议共享 16 个控制会话名额，单会话最多 128 个待完成请求、256 个订阅、256 条待发消息，收发队列各 64 MiB，JSON 嵌套最多 64 层。请求排队超过 25 秒将被拒绝。连接结束时释放所属 Native 资源。关闭 HTTP 只销毁 HTTP 会话，关闭 LAN 只影响远端。工程重载、切换、删除对象或连接结束后应重新获取相关句柄。重连后重新认证、订阅和打开流。

## 可运行示例

- [Browser + Rust + WASM](../examples/integrations/browser-rust-wasm/README.md) 使用 WebSocket 读取播放位置并控制播放、暂停和停止。
- [Native Application + HTTP Client](../examples/integrations/native-http-client/README.md) 使用 C++17 创建 HTTP 会话、读取首轨音量并关闭会话，无需浏览器。
