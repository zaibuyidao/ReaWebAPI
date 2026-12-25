# External Clients

[English](external-clients.md)

External Client 是 ReaWebAPI 原生扩展中的可选接入功能，支持 Windows、macOS 和 Linux。Service、Monitor、Stream 和主线程调度仍由 ReaWebAPI 主体管理。现有 WebView 和 Lua Backend 接口可独立使用。

## SDK 与 HTTP

[完整通信协议、SDK 调用和 HTTP 会话](external-native-protocol.zh-CN.md) · [Browser + Rust + WASM](../examples/integrations/browser-rust-wasm/README.md) · [Native Application + HTTP Client](../examples/integrations/native-http-client/README.md)

从 v0.3.10.20 起，启用服务器并通过 Token 认证后，即可通过 WebSocket 使用 `native.*` 调用 C++ SDK Bridge。使用 HTTP 客户端时再勾选 **Enable HTTP API**，两种协议共用端口和 Token。

## 配置

在 **Preferences → Plug-ins → ReaWebAPI → External Clients** 中勾选 **Enable External Client Server** 并点击 **Apply**。服务和 **Allow LAN access** 默认均关闭。单独启用服务时仅监听 `127.0.0.1`，默认端口为 `9123`。设置即时生效，无需重启 REAPER。

首次启用生成 256 位随机 Access Token，保存到 REAPER 资源目录 `ReaWebAPI.ini` 的 `[ExternalClients]` 节。**Copy** 复制 Token。**Regenerate** 立即保存新 Token 并断开全部 External Session。**Restore defaults** 在应用时同时关闭服务、局域网接入和 HTTP，恢复端口 `9123`，保留已有 Token。

连接地址为 `ws://127.0.0.1:9123`。Token 授予当前暴露原生操作的访问权限，应作为凭据保存。通过 `auth.authenticate` 发送 Token，不将其放入控制连接 URL。连接不需要 WebView、Lua Backend 或 JavaScript SDK。最多同时连接 16 个客户端，必须在五秒内认证。

## 局域网接入

从 v0.3.10.20 起，可在启用服务后勾选 **Allow LAN access**（`[ExternalClients]` 下的 `AllowLAN=1`），然后点击 **Apply**。

1. 将 REAPER 主机和客户端接入同一个可信网络。例如主机地址为 `192.168.1.10` 时，客户端连接 `ws://192.168.1.10:9123`，端口按实际设置填写。请使用 IP 地址，主机名不受支持。
2. 客户端按下方协议在五秒内用同一 Token 认证。可直接在另一台设备上打开[示例](../examples/integrations/external-client/README.md)，填写 **REAPER host**、端口和 Token。
3. 如防火墙阻止连接，仅对可信子网放行配置的 TCP 端口。控制和二进制流分别建立 WebSocket 连接，局域网使用同一端口。请直接使用 `stream.open` 返回的端点。流连接必须来自同一客户端 IP，且使用同一主机地址。

开启时会绑定主机当前启用的私有或链路本地 IPv4 地址（`10.0.0.0/8`、`172.16.0.0/12`、`192.168.0.0/16`、`169.254.0.0/16`），也可能包括虚拟网卡和 VPN。仅接受来自这些地址范围的局域网连接。更换网络或主机 IP 后，关闭局域网接入并应用，再重新开启。关闭局域网接入会释放远端会话及其数据流，保留本机连接。

**只在可信网络使用。** `ws://` 明文传输 Token 和数据，请勿将端口转发到公网。怀疑 Token 泄露时使用 **Regenerate**。本机 WebView 的流监听和 Origin 校验保持原样。

关闭服务会释放 External Clients 模块的监听线程和会话。打包时如需移除模块和设置区，配置 CMake 时指定 `-DREAWEB_EXTERNAL_CLIENTS=OFF`。默认构建包含该模块。

## 协议版本 1

下方认证消息用于 WebSocket。HTTP 的每次请求都需携带 Bearer Token，两种协议共用 RPC 信封和方法。

```json
{"type":"request","id":1,"method":"auth.authenticate","params":{"token":"<access-token>","protocolVersion":1}}
```

```json
{"type":"response","id":1,"result":{"authenticated":true,"protocolVersion":1}}
```

收到认证成功响应后，再发送其他方法。Token 错误或协议版本不支持时，返回错误并关闭连接。未认证的方法返回 `AUTH_REQUIRED`。

Request ID 使用正的 JavaScript 安全整数，在当前连接的待完成请求中保持唯一。响应可乱序返回，连接存续期间每个接受的请求对应一个响应。非法 JSON、非法 ID、重复待完成 ID 或传输队列超限会关闭连接。JSON 嵌套最多 64 层。控制通道支持文本分片和 WebSocket ping/pong。

```json
{"type":"response","id":2,"error":{"code":"INVALID_ARGUMENT","message":"Wrong argument count"}}
```

已认证客户端调用已下架的 `api.call` 或 `api.batch` 均返回 `UNKNOWN_METHOD`。读取工程信息请通过 `service.invoke` 调用 `runtime.getProjectSummary`。

| Method | `params` | 成功结果 |
| --- | --- | --- |
| `auth.authenticate` | `{ token, protocolVersion: 1 }` | `{ authenticated: true, protocolVersion: 1 }` |
| `system.getInfo` | `{}` | 扩展版本、协议版本、REAPER 版本、工程 epoch |
| `system.getCapabilities` | `{}` | 方法、Service、Event、Stream 和限制 |
| `service.invoke` | `{ service, method, payload? }` | Service 返回值 |
| `service.send` | `{ service, method, payload? }` | `{ accepted: true }` |
| `service.subscribe` | `{ service, event }` | `{ subscriptionId }` |
| `service.unsubscribe` | `{ subscriptionId }` | `true` |
| `events.subscribe` | `{ event }` | `{ subscriptionId }` |
| `events.unsubscribe` | `{ subscriptionId }` | `true` |
| `stream.open` | `{ name }` | `{ consumerId, endpoint, ticket, info }` |
| `stream.close` | `{ consumerId }` | `true` |
| [`native.*`](external-native-protocol.zh-CN.md) | 发现、查询、单次及批量调用、脚本、资源读写与释放 | 按 SDK 返回 |

参数对象拒绝未知字段。省略 Service payload 时使用 JSON `null`。未知或其他 Session 的订阅、Consumer ID 返回 `INVALID_ARGUMENT`。

## 直接用 SDK 控制 REAPER

**仅向可信程序提供 Token。** 任何通过认证的客户端都能修改工程、操作宿主文件、执行动作及 Native 脚本。

[浏览器示例](../examples/integrations/external-client/README.md)使用 `native.call`、`native.batch` 和 `native.run`。以下代码使用示例中认证后的 `call` 函数，将首轨音量设为线性增益 0.5 并解除静音。请在测试工程中试用。

```js
const {projectEpoch} = await call('system.getInfo');
const sdk = (name, ...args) => call('native.call', {name, args, projectEpoch});
const track = await sdk('GetTrack', 0, 0);
if (track) {
  await sdk('SetMediaTrackInfo_Value', track, 'D_VOL', 0.5);
  await sdk('SetMediaTrackInfo_Value', track, 'B_MUTE', 0);
}
```

| 示例操作 | SDK 调用与行为 |
| --- | --- |
| 播放、暂停、停止 | 先用 `GetPlayState` 判断状态，再调用 `OnPlayButton`、`OnPauseButton` 或 `OnStopButton`，避免重复暂停变成继续播放 |
| 按 Region 切歌 | 用 `CountProjectMarkers` 和 `EnumProjectMarkers3` 读取区域，按播放位置或编辑光标选曲。用 `SetEditCurPos2` 定位 |
| 按工程标签切歌 | `EnumProjects` 获取工程句柄，`SelectProjectInstance` 切换。播放时先停止旧工程，切换后恢复播放。录音时拒绝切换 |
| 轨道音量、静音 | `GetTrack` 获取句柄，`SetMediaTrackInfo_Value` 写入 `D_VOL` 或 `B_MUTE`。示例音量为 0–4，1 为 0 dB |
| FX 参数 | 使用 `TrackFX_GetFXGUID` 核对目标，`TrackFX_SetParamNormalized` 设置 0–1 的归一化值，`TrackFX_EndParamEdit` 结束编辑，随后读回 |

组合逻辑位于示例 `index.html` 中的 `sdk-controls` 脚本区块。切换或重载工程后须刷新 `projectEpoch` 和对象句柄。服务列表来自原生 Service 注册表。详见 [SDK 调用与 HTTP 协议](external-native-protocol.zh-CN.md)。

## Service 与 Event

已注册的原生 Service 复用现有 Registry、ABI、1 MiB payload/result 限制、30 秒 invoke 超时、输入分发和取消规则。External 请求没有窗口，ABI 1 回调的 `window_id` 为 `0`。Invoke 响应返回所属 Session。正数 Window ID 定向事件仍只投递给对应 WebView，广播事件可到达订阅的 WebView 与 External Session。依赖真实窗口的 Service 可拒绝 External 请求。

Native Event 共用现有 Monitor source，保留 snapshot、`projectEpoch`、`revision`、`available`、合并和失效通知规则：

`track-selection-changed`、`track-state-changed`、`transport-state-changed`、`projects-state-changed`、`marker-list-changed`、`region-list-changed`、`current-region-changed`、`loop-points-changed`、`time-selection-changed`。

```json
{"type":"event","subscriptionId":"<opaque>","event":"transport-state-changed","data":{"available":true,"projectEpoch":1,"revision":2,"state":1,"playing":true,"paused":false,"recording":false,"position":8.5,"cursor":4,"rate":1,"loop":false,"tempo":120}}
```

新订阅推荐使用上述 9 个名称，旧名称仍可兼容使用。每项订阅有独立 ID，通知使用订阅时请求的名称。`track-selection-changed` 和 `trackSelectionChanged` 返回相同的 Native Monitor 数据，包括 `invalidated` 和 `available`。

订阅 `transport-state-changed` 时，能获取工程主速度时会返回 `tempo`（BPM）。旧名称 `transportChanged` 保留原有字段和通知行为。

Service Event 额外包含 `service`。Service 卸载时拒绝待完成 invoke，发送 `unloaded` 并移除相关订阅。收到 `projects-state-changed` 时，若有活动工程，`activeProject` 对应 `projects[]` 中的一项 ID。ID 仅在当前连接内可比对，重新加载工程或重连后须使用新快照中的 ID。每个 Session 最多 256 项订阅。

## 二进制 Stream 与生命周期

`stream.open` 为已注册 Producer 创建 Consumer。`endpoint` 是包含一次性 `ticket` 的完整 WebSocket URL，须在十秒内连接。Ticket 绑定 External Session 与目标 Stream，不依赖 WebView Origin。Access Token 与 Stream Ticket 是不同凭据。

数据使用现有 [Native Stream 二进制协议](native-streams.zh-CN.md)，消费 packet 后发送二进制字节 `0x01` 确认。控制连接不传输 Stream packet。原有 WebView Stream 保持 Origin 校验。共享 Stream Hub 最多允许所有调用方合计 64 个 Consumer。

断开、关闭服务、重新生成 Token 或卸载扩展时，清理对应 Session 的待完成 invoke、订阅、工程 ID 与 Consumer，不注销共享 Service，也不停止其他调用方使用的 Producer。调用方共享 REAPER 状态和原生资源限制。

控制请求和响应上限为 64 MiB。每连接最多 128 个待完成请求、256 条待发送消息，收发队列各有 64 MiB 预算。响应使用保守内存估算，深度嵌套的数据可能在序列化达到该大小前被拒绝。发送停滞超过 30 秒断开连接。主要原生限制和当前注册内容可通过 `system.getCapabilities` 查询。

## Demo

在浏览器打开[独立 Demo](../examples/integrations/external-client/README.md)，可验证认证、能力查询、通过 runtime 服务读取工程和播放状态、订阅事件和读取已有二进制流。
