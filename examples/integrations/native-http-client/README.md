# Native Application + HTTP Client

[中文协议](../../../docs/external-native-protocol.zh-CN.md) · [Protocol](../../../docs/external-native-protocol.md)

无界面 C++17 示例。无需浏览器、WebView、Lua 或 WebSocket。在 **Preferences → Plug-ins → ReaWebAPI → External Clients** 勾选 **Enable External Client Server** 和 **Enable HTTP API**，点击 **Apply**。在可信的终端会话中通过环境变量 `REAWEB_TOKEN` 提供复制的 Token。该 Token 可访问宿主文件和动作，勿提交或记录。

This headless C++17 client requires a running REAPER instance. Enable the server and HTTP API in External Clients. Apply and copy the token into the `REAWEB_TOKEN` environment variable for this process. Protect the token as a credential with file and action access. The client only reads project state.

## Build · 编译

Use CMake 3.18+ and the header-only forms of [cpp-httplib](https://github.com/yhirose/cpp-httplib) and [nlohmann/json](https://github.com/nlohmann/json). Run in this directory. If the headers are on the compiler’s search path, omit the two `-D` options. The example does not download dependencies.

需 CMake 3.18+ 及上述两个仅头文件的库。在本目录执行，分别指定含 `httplib.h` 和 `nlohmann/json.hpp` 的目录。已安装在标准位置时可省略两个 `-D` 参数。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DHTTPLIB_INCLUDE_DIR=/path/to/cpp-httplib -DNLOHMANN_INCLUDE_DIR=/path/to/json/include
cmake --build build --config Release
```

## Run · 运行

PowerShell 7.1+ on Windows, using the Visual Studio generator

```powershell
$env:REAWEB_TOKEN = Read-Host -MaskInput "External Clients token"
try { .\build\Release\reaweb_http_client.exe 127.0.0.1 9123 } finally { Remove-Item Env:REAWEB_TOKEN }
```

Bash on macOS or Linux, using a single-configuration generator

```bash
read -rs -p 'External Clients token ' REAWEB_TOKEN
export REAWEB_TOKEN
./build/reaweb_http_client 127.0.0.1 9123
unset REAWEB_TOKEN
```

```json
{"firstTrackVolume":0.5,"tracks":8,"version":"7.86/x64"}
```

The optional positional arguments default to `127.0.0.1` and `9123`. For a second machine, enable LAN access and pass the REAPER host’s private IPv4 address. HTTP is unencrypted. Only use a trusted network.

[main.cpp](main.cpp) creates a session, calls `GetAppVersion` and `CountTracks`, then passes a `GetTrack` handle to `GetMediaTrackInfo_Value` in a separate request. It checks HTTP and RPC errors, prints one JSON line, and closes the session on success or failure. `firstTrackVolume` is linear gain and is omitted for an empty project. Exit code 0 indicates success.

两个位置参数可省略，默认值如上。跨机使用时开启局域网并指定 REAPER 主机私网 IPv4。HTTP 为明文，仅用于可信网络。示例创建会话，跨请求复用首轨句柄，输出一行 JSON 后关闭会话。`firstTrackVolume` 为线性增益，空工程省略该字段。成功退出码为 0。
