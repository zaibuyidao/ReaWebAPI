# TypeScript starter

**English** | [简体中文](README.zh-CN.md)

A Vite and TypeScript template for the current ReaWebAPI release. Development requires Node.js 22.12+.

In the source repository, this template reads declarations from `../../../runtime/`. In the packaged SDK, keep this directory beside the declarations; its packaged type configuration uses `../`. Run `npm ci` and `npm run dev`, then launch `reawebapi-modern-dev.lua` in REAPER. For a production build, run `npm run build` and launch `reawebapi-modern.lua`. Distribute `reawebapi-modern.lua` together with `dist/`.

Edit the styles and markup in `index.html` and the TypeScript in `src/main.ts`. The production page `dist/index.html` includes both CSS and compiled JavaScript. Keep `dist/data.json` beside it for the fetch example.

Edit `application-name` and `reawebapi-version` in `index.html`. Local builds preserve `dist/.reawebapi/`. Exclude this folder from releases and check for obsolete assets because the build keeps existing output files.

The gain button uses a project-scoped track reference and records one Undo step. It displays the track name and reads back the applied volume. Read transport uses the runtime service to get playback position, state and tempo in one request. Save writes `snapshot.json` in the App's file base.

See the [Web runtime guide](../../../docs/frontend.md) for resource paths and development configuration.
