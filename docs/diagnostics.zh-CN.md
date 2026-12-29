# Runtime 诊断

[English](diagnostics.md) | **简体中文**

在 Windows、macOS 和 Linux 上，打开 **Preferences → Plug-ins → ReaWebAPI → Diagnostics**。点击 **Apply** 或 **OK** 后，运行中的窗口立即采用新设置。复现问题期间可以关闭偏好设置窗口。

## 选择诊断模式

| 模式 | 行为 |
| --- | --- |
| **Off** | 停止自动诊断上报、健康探测、诊断计时和新增日志。切换前已排队的记录可以写完，已有文件会保留。 |
| **Basic (errors)** | 默认模式。所有 App 和 Runtime 仅将 ERROR 写入文件，勾选 **Include warnings** 可同时记录 WARN。不发送周期性探测。每个窗口最多保留 16 条近期内存日志，其中包括 JavaScript 主动输出的日志。 |
| **Debug** | 按选定的目标和类别过滤事件，过滤范围也包括错误。可记录 INFO 和 DEBUG，每个窗口最多保留 200 条匹配的内存日志。探测和计时项目取决于所选类别。 |

所有模式均保留正常请求超时、资源限制、设备和数据流状态，以及必要的错误返回。Off 下，App 显式调用 `reaper.debug.log()` 等方法仍可向 REAPER 控制台输出。**Open log folder** 可以打开或创建日志目录。

## 诊断指定 App 或 JSFX 实例

1. 打开目标 App 或 FX 编辑器，将模式设为 **Debug**。如果先打开了偏好设置，点击 **Refresh** 更新目标列表。
2. 在 **Target** 里选择目标。例如只排查某个电平表实例时，根据所在轨道或 FX 链、FX 索引，选择对应的 **JSFX #** 项。选择 **App** 项会覆盖同一 App ID 的所有实例。
3. 至少勾选一个类别。排查页面卡顿时可先勾选 **WebView**、**JavaScript** 和 **Performance**。需要检查原生通道和实例绑定时，再勾选 **JSFX**。
4. 在 **Stop** 中选择时长，点击 **Apply**。选 **5 min**、**15 min** 或 **30 min**，到期后的首次宿主定时回调会将模式切回 Basic。选 **Manual**，请在排查结束后手动切回 Basic 或 Off 并应用。
5. 复现问题后点击 **Open log folder**，根据窗口或 FX 实例查看最近的记录。

| 目标 | 覆盖范围 |
| --- | --- |
| **All apps and Runtime** | 全部窗口和暂时无法归属 App 的事件，包括早期平台初始化。 |
| **App** | 精确匹配该 App ID 的所有实例。可通过 **+ App** 继续追加其他正在运行的 App。 |
| **App IDs below (comma-separated)** | 用英文逗号分隔 ID。需要捕获启动过程时，可在打开窗口前填好。要查询 ID，在对应页面的 DevTools 控制台执行 `await reaper.app.getId()` 或 `(await reaper.lifecycle.ready).webRuntime.appId`。每个 ID 限 1–240 个小写 ASCII 字母、数字或连字符，不允许空格和重复 ID。列表含逗号最多 4095 个字符。 |
| **Window #** | 一个 Runtime 窗口。 |
| **JSFX #** | 一个当前 Runtime 内的 FX 实例，包括其缓存的编辑器。暂存时暂停心跳探测。 |

点击 **Refresh** 后会保留原先选中的目标。如果窗口或 FX 已消失，请重新选择。窗口编号和 FX 实例编号只在本次 Runtime 会话中有效。定时诊断、单窗口和单 FX 诊断在重启后均回到 **Basic**。选择 Manual 并指定 App 或全局诊断时，设置会保存到 `ReaWebAPI.ini` 并跨重启生效。

升级时，旧版两个开关都关闭会采用 Basic。只有 App 调试开启且 `TargetAppId` 有效时，会选中对应 App。旧版 `RuntimeDebug=1` 优先，迁移为全局 Debug 并取消勾选 JavaScript。需要 JavaScript 日志时请手动勾选该类别。

## 选择诊断类别

| 类别 | INI 位值 | 记录内容 |
| --- | ---: | --- |
| WebView | 1 | 创建、导航、桥接存活状态、生命周期、跨源隔离及进程故障 |
| JavaScript | 2 | 页面日志等级和浏览器异常计数变化 |
| Native API | 4 | Native 调用、通用 API 及宿主消息通道 |
| JSFX | 8 | 实例绑定、编辑器关联和暂存、原生通道会话、绑定失效 |
| Audio | 16 | 音频、电平表、峰值及响度 API 事件 |
| Video | 32 | 视频 API 事件 |
| Streams | 64 | 数据流和实时控制 API 事件 |
| Performance | 128 | Native 请求计时、慢响应、长时间未完成的请求及宿主调度停顿 |

`[Diagnostics]` 下的 `Categories` 是各类别位值之和，全选为 255。WebView、JavaScript 和 Performance 中任一项开启时，才需要定期向页面探测。只勾选 JSFX 时，Runtime 会记录 FX 事件，无需心跳。要查看探测结果日志请勾选 WebView，要记录调用耗时请同时勾选相应的 API 类别和 Performance。

## 查看状态快照

在 WebView 中查看 `(await reaper.debug.getDiagnostics()).bridgeHealth`，Lua 中可调用 `reaper.ReaWeb_GetDiagnostics(windowId)`。Demo 的诊断面板在打开或手动刷新时请求一次快照。这些查询在 Off 下仍可用，查询不会开启持续监测。JavaScript 端首次查询时可能检测 WebGL2 和本地 Worker 支持，每个文档复用检测结果。要求跨源隔离的页面也会主动检测能力，结果位于 `webRuntime`。详见[隔离诊断](frontend.zh-CN.md#app-级跨源隔离)。

活动窗口的 `bridgeHealth.categories` 为该窗口实际匹配的类别位值之和，`enabled` 表示是否启用周期探测，`performance` 表示是否计时。有类别匹配时，`enabled` 也可能为 `false`。`probePending`、`unresponsive` 是当前探测标志，其他页面字段来自最近一次有效报告。`nativeBridge` 在 Performance 监测期间统计 Native 请求。中间的 `started` 通知不会增加已完成的响应数。

快照中也包含宿主共享状态。Audio 类别会开启音频回调计数，Performance 类别会开启 JSFX 编辑器发现计时。即使仅指定一个日志目标，这些指标仍反映共享子系统的整体情况。

Runtime 最多保留最近 32 个关闭窗口的记录。匹配 Debug 的窗口可保留最终快照，直到诊断配置改变。其他窗口仅保留阶段、窗口 ID、App ID、文档代次和最近错误等简要信息。

业务只需获得 FX 身份时，若 `features.identity` 可用，可在 `connectJSFX()` 返回的连接上调用 `await host.getIdentity()`，直接获取 FX GUID 和绑定信息，省去完整快照采集。

## 解释诊断事件

受监测且可见、就绪的窗口一般每 5 秒收到一次探测。隐藏窗口、暂存中的 JSFX、导航及生命周期清理会暂停探测。启用监测和文档导航会重置浏览器计数。启用前已存在的请求从启用时开始计时，可能缺少方法名。

| 事件 | 含义 |
| --- | --- |
| `bridge.health` | 页面已应答。正常报告仅记录 DEBUG。 |
| `bridge.unresponsive` / `bridge.responsive` | 探测超过 15 秒未应答 / 应答恢复。页面或任一通信方向均可能受阻。 |
| `bridge.slow` | 探测往返耗时至少 1 秒。 |
| `bridge.probe.fail` | 探测发送失败，App 继续运行。 |
| `bridge.request.stalled` | 页面仍能应答，但最早未完成请求已等待至少 30 秒。模态窗口和异步操作可能正常等待这么久。 |
| `runtime.tick.delayed` | 宿主定时回调在至少 2 秒的间隔后恢复。可能由休眠、模态窗口或宿主停顿引起。Runtime 此时丢弃未完成探测。 |
| `api.slow` | 从原生端收到请求到准备回复耗时至少 500 ms，包含排队和异步工作。 |
| `javascript.health.warning` | 超时、队列拒绝、发送失败、脚本异常、Promise 拒绝、回调异常或数据流异常等计数增加。 |
| `webview.process.fail` | 平台报告 WebView 进程故障。 |
| `webRuntime.isolation.fail` | 桥接握手前跨源隔离失败。记录请求策略、文档代次及限定的浏览器结果。 |

一次无响应期间只发出一次超时警告，之后按逐渐延长的间隔最多重试三次。收到新的页面通信后可恢复探测。过期的回复会被忽略。慢探测、发送失败及 API 慢响应共用每窗口 30 秒冷却时间。宿主停顿采用 Runtime 级 30 秒冷却时间。长时间未完成的请求仅告警一次，直到报告低于阈值或监测重置。

可对照页面的 `pagePending`、`oldestAgeMs`、`oldestStarted`、`method` 和 `timeoutMethod`，以及原生端的 `pendingCalls`、`queuedCalls` 和 `outputPending`。结合播放状态判断 `activeStreams` 和 `streamPackets` 的变化，停止播放时包计数可能保持不变。`scriptLine` 和 `scriptColumn` 不包含源 URL。`api.fail` 可包含方法、服务和操作名。

探测复用宿主定时回调。REAPER UI 线程阻塞时无法发起新探测或提交新事件，排查持续卡死可能需要进程转储。FX 绑定失效和会话变化无法单独证明发生过编译。`lua.channel.begin/end` 表示实际观察到的宿主消息通道活动。窗口仍打开时，Runtime 无法可靠判断任意 Lua 脚本何时退出。

## 日志存储与上限

日志为 UTF-8 JSON Lines，位于 `<REAPER 资源目录>/ReaWebAPI/Diagnostics/`。`runtime.log` 记录 Runtime 事件，`app-<appId>.log` 包含该 App 及其关联的 Runtime 事件，因此同一 Runtime 事件可同时出现在两个文件中。单文件上限 2 MiB，保留三份编号备份。目录最多保留 64 个受管文件，必要时删除最旧文件。

可通过 UTC `time`、`level`、`scope`、`event`、`sessionId`、`appId`、`windowId`、`result` 和 `threadId` 关联记录。JSFX 记录可包含 `fxInstanceId`、`fxGuid`、`fxIndex`、`fxLocation`、`fxSessionId` 和 `activation`。Container 索引保留宿主编码。文件不保存自由文本、URL、参数、消息正文、认证令牌和音频样本。控制台和内存快照可能包含日志原文。

UI 线程向容量有限的队列提交结构化事件，后台线程按需启动并批量写入。音频回调不写诊断文件。队列为警告和错误预留容量，`queueDropped` 标记队列丢弃数量。每个 App、窗口、事件和等级的组合每秒最多记录 20 条，后续同组记录的 `suppressed` 表示被限流数量。写盘失败不影响 Runtime 运行，进程突然终止可能丢失队列中尚未写出的记录。
