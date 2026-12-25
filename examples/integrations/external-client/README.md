# External Client Demo

For the full SDK see [Browser + Rust + WASM](../browser-rust-wasm/README.md), [Native Application + HTTP Client](../native-http-client/README.md) and the [wire protocol](../../../docs/external-native-protocol.md). A single WebSocket connection gives authenticated clients access to services, events, streams and SDK controls.

完整 SDK 接入请看 [Rust/WASM 浏览器示例](../browser-rust-wasm/README.md)、[原生 HTTP 客户端](../native-http-client/README.md)和[通信协议](../../../docs/external-native-protocol.zh-CN.md)。通过 WebSocket 认证后即可使用 Service、事件、流和 SDK 控制示例。

Open `index.html` in a browser. Enable **Preferences → Plug-ins → ReaWebAPI → External Clients** in REAPER, apply the settings and copy the token into the Demo.

Keep **REAPER host** at `127.0.0.1` on the same computer. For another device, enable **Allow LAN access** in ReaWebAPI v0.3.10.20 or later, apply, and open a copy of the demo folder on that device. Enter the REAPER computer’s private IPv4 address (e.g. `192.168.1.10`), port and token, then click **Connect**. Use a trusted network because `ws://` is unencrypted.

Every authenticated client can control playback, song selection, track gain, mute and FX parameters, and access host files and actions. Use a trusted rehearsal project. Click **Load or refresh controls** and choose regions or project tabs as songs. Refresh after external changes. The [SDK controls](../../../docs/external-clients.md#direct-sdk-controls) in the `sdk-controls` section of `index.html` use `native.call`, `native.batch` and `native.run` directly. HTTP is optional.

The browser connects over WebSocket. For clients migrating from the retired mirror, the project buttons invoke `runtime.getProjectSummary` to read the track count and playback state. The other buttons query capabilities, subscribe to events and open binary streams. A producer must register the stream name before **Open stream** can succeed. The token stays in memory.

Disconnect closes this session's subscriptions, pending invokes and stream consumers. Other clients and existing WebView apps remain connected.

认证后可操作播放、切歌、轨道音量、静音和 FX 参数，也能访问宿主文件和动作。建议在可信环境和排练工程中试用。点击 **Load or refresh controls**，选择 Region 或工程标签作为歌曲。工程发生外部变更后请刷新。示例 `index.html` 的 `sdk-controls` 区块直接使用 `native.call`、`native.batch` 和 `native.run`，无需开启 HTTP。详见[直接用 SDK 控制 REAPER](../../../docs/external-clients.zh-CN.md#直接用-sdk-控制-reaper)。

直接在浏览器打开 `index.html`。在 REAPER 的 **Preferences → Plug-ins → ReaWebAPI → External Clients** 中启用服务并应用设置，将 Token 复制到 Demo。

本机使用时，**REAPER host** 保持 `127.0.0.1`。跨设备使用时，在 ReaWebAPI v0.3.10.20 或更高版本中勾选 **Allow LAN access** 并应用。将整个示例目录复制到另一台设备，打开示例，填入 REAPER 主机的局域网 IPv4 地址（如 `192.168.1.10`）、端口和 Token，点击 **Connect**。`ws://` 不加密，请仅在可信网络使用。

工程查询按钮通过具名服务 `runtime.getProjectSummary` 读取轨道数和播放状态。Demo 使用浏览器标准 WebSocket，不需要构建、Lua 启动器、ReaWebAPI WebView 或 JavaScript Mirror。打开 Stream 前，必须有原生 Producer 注册对应名称。断开只释放当前 Session 的资源。
