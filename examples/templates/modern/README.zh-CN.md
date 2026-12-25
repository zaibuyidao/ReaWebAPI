# TypeScript 模板

[English](README.md) | **简体中文**

配合当前 ReaWebAPI 扩展使用的 Vite 与 TypeScript 模板，开发环境需要 Node.js 22.12+。

仓库源码中的模板从 `../../../runtime/` 读取类型声明；SDK 安装包中的模板仍放在声明文件旁边，包内类型配置使用 `../`。运行 `npm ci` 和 `npm run dev`，再在 REAPER 中运行 `reawebapi-modern-dev.lua`。生成正式构建时，运行 `npm run build`，通过 `reawebapi-modern.lua` 启动。分发时包含 `reawebapi-modern.lua` 和 `dist/`。

样式和界面在 `index.html` 中，TypeScript 入口为 `src/main.ts`。构建生成的 `dist/index.html` 内含 CSS 和编译后的 JavaScript。请保留同目录的 `data.json`，用于演示 fetch。

在 `index.html` 中编辑 `application-name` 和 `reawebapi-version`。构建会保留 `dist/.reawebapi/`，发布时排除该目录。构建不再清空 `dist/`，发布前检查旧资源。

音量按钮通过当前工程的轨道引用修改选中轨道，记录一步撤销，并回读轨道名和实际音量。Read transport 按钮通过 runtime 服务一次读取播放位置、状态和速度。保存按钮将数据写入应用文件基准目录下的 `snapshot.json`。

资源路径和开发配置见 [Web 运行环境](../../../docs/frontend.zh-CN.md)。
