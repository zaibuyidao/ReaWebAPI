# Web runtime checks

**English** | [简体中文](README.zh-CN.md)

A browser capability check App for the current ReaWebAPI release. Keep the directory together and run `reawebapi-web-runtime.lua` in REAPER.

Edit the page, styles and main script in `index.html`. The files in `workers/` and `modules/` test loading Workers by URL and importing a module with a Unicode filename.

The page checks modules, local JSON loading, storage, Canvas and Workers. Reopen it to verify persistent visit counters. Keep the original, copy the whole folder and open the copy to verify that its visit counters start fresh. Cookies follow the engine's custom-scheme support. Drag native files or text into the drop area to check system integration. Keep the window visible during animation checks.

The results distinguish required and optional browser capabilities. Platform behavior and storage paths are documented in the [Web runtime guide](../../../docs/frontend.md).
