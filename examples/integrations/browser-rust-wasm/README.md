# Browser + Rust + WASM

[中文协议](../../../docs/external-native-protocol.zh-CN.md) · [Protocol](../../../docs/external-native-protocol.md)

## 快速使用

1. 在 REAPER 的 **Preferences → Plug-ins → ReaWebAPI → External Clients** 勾选 **Enable External Client Server**，点击 **Apply** 和 **Copy**。本例使用 WebSocket，无需开启 Enable HTTP API。
2. 在本目录运行下方静态服务器命令。浏览器打开 [http://127.0.0.1:8080/](http://127.0.0.1:8080/)。静态服务器只提供页面及 WASM 文件，REAPER 默认端口为 9123。
3. 输入 REAPER 主机 IPv4、端口和 Token，点击 **Connect**。每 500 ms 刷新轨道数、状态和位置。播放、暂停和停止会直接操作当前工程，请在测试工程中试用。点击 **Disconnect** 结束。
4. 局域网使用时只在 REAPER 上额外开启 **Allow LAN access**。在客户端本地提供本目录并输入 REAPER 主机的私网 IPv4。仅在可信设备和网络使用，WebSocket 明文传输且 Token 具有宿主文件和动作权限。

```sh
python -m http.server 8080 --bind 127.0.0.1
```

## Run

In External Clients, enable the server, apply, and copy the token. Serve this directory with the command above. Open the local URL, enter the REAPER IPv4 address, port and token, and click **Connect**. The static server on 8080 is independent of the WebSocket on 9123. The HTTP API may remain disabled. For another computer enable LAN access on REAPER, serve this folder locally on the client and use the REAPER computer’s private address. Use only a trusted network. Credentials travel in cleartext and grant file and action access.

The page shows track count, state and position every 500 ms. Try Play, Pause and Stop on a rehearsal project. The commands affect the active project immediately. Disconnect closes the socket.

## Rebuild · 重新编译

The included `reaweb_remote.wasm` runs as shipped. Rust in [src/lib.rs](src/lib.rs) builds the `native.batch` snapshot and `native.call` transport requests. The [JavaScript block in index.html](index.html) handles authentication, copies the imported UTF-8 buffer synchronously, sends WebSocket messages and renders responses. No npm packages or Rust crates are required.

目录内附可直接加载的 WASM。修改 Rust 源码后可在本目录执行以下命令。`browser.send(ptr,len)` 在函数返回前复制消息。浏览器负责认证、WebSocket、界面和错误处理，Rust 生成实际 SDK 请求。

```sh
rustup target add wasm32-unknown-unknown
rustc --edition=2021 --target wasm32-unknown-unknown --crate-type cdylib -C opt-level=s -C panic=abort -C strip=symbols src/lib.rs -o reaweb_remote.wasm
```

Alternatively run `cargo build --release --target wasm32-unknown-unknown` and copy `target/wasm32-unknown-unknown/release/reaweb_remote.wasm` beside `index.html`. Reload after rebuilding. 若使用 Cargo，编译后将上述产物复制到 `index.html` 同级再刷新。
