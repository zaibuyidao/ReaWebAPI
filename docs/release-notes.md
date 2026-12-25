# ReaWebAPI

## Release Notes

- Demo pages now group CSS, HTML, JavaScript and the SVG logo in labeled sections of `index.html`. The Vite template embeds its compiled script at build time.
- [External Clients](external-clients.md) adds optional LAN and HTTP support. Token authentication grants direct access to the C++ Native API Bridge over WebSocket or HTTP, including file operations and actions. The SDK includes the [wire protocol](external-native-protocol.md), a Rust/WASM browser example and a headless C++ client.
- ReaWebAPI now manages installation IDs automatically. Copying a complete App folder creates an independent installation when the original binding is valid. Moves preserve the marker and the new portable window layout.
- Retired `app.json`. Put `application-name`, `reawebapi-version`, `author` and `description` in the main HTML header. Use `reaper.app.getInfo()` for one metadata snapshot.
- For ordinary Apps, pass `crossOriginIsolation`, `dawKeyboard` and `videoHighRefreshRate` to `ReaWeb_OpenEx` or `reaper.window.open`. Update launchers that previously relied on file settings before use.
- JSFX Web UI reads all three options from `JSFX_WebUI` in the [association JSON](jsfx-webui.md#launch-settings). No launcher is required. The SDK includes the `JSFXWebUIAssociation` type and updated examples.
- Moves preserve a valid main page. Ambiguous missing paths cannot focus another copy. JSFX editors follow an updated `entry` after reopening. The SDK preflight and Runtime agree on HTML names, and the offline manual includes the JSFX association example.
- Fixed a Linux startup timeout for isolated Apps and JSFX Web UI. ReaWebAPI now ignores duplicate WebKitGTK notifications for the same load and still asks the host to approve page reloads.
- For upgrades, launch the original installation in place before moving it. A unique matching legacy binding can retain its previous storage. Keep the existing App data and browser profile backed up.
