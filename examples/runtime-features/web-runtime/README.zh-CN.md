# Web 运行能力检查

[English](README.md) | **简体中文**

配合当前 ReaWebAPI 扩展使用的浏览器能力检查示例。保留完整目录，在 REAPER 中运行 `reawebapi-web-runtime.lua`。

页面、样式和主脚本都在 `index.html` 中。`workers/` 和 `modules/` 下的文件用于验证通过 URL 加载 Worker 和导入文件名含中文及特殊字符的模块。

页面检查模块、本地 JSON 加载、存储、Canvas 和 Worker。重新打开可验证访问计数持久化，保留原目录，复制整个应用后打开副本，验证访问计数从头开始。Cookie 取决于浏览器的自定义协议支持。将系统文件或文本拖入指定区域可检查系统集成，动画检查期间保持窗口可见。

结果按必需和可选浏览器能力显示。平台行为和存储路径见 [Web 运行环境](../../../docs/frontend.zh-CN.md)。
