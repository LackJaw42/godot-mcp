## What changed

- Embedded the Streamable HTTP MCP server directly inside the native GDExtension (`bridge.so` / `bridge.dll`) — no standalone `godot-mcp` / `godot-mcp.exe` executable is required anymore.
- Single self-contained addon ZIP works out of the box on both Windows and Linux x86-64 and meets Godot Asset Store requirements.
- Supports Antigravity CLI, Codex, Claude Code, Cursor and VS Code over localhost Streamable HTTP with per-client bearer tokens.

## Which file should I download?

- **Addon ZIP (`godot-mcp-0.7.0.zip`)** — Self-contained plugin for Godot 4.8 on Windows and Linux x86-64. Extract next to `project.godot` and enable **Godot MCP** in plugin settings.
- **Source ZIP** — For developers building the plugin from source.

Stop the server and close Godot before updating. Use trusted clients only. New sessions have edit and run access.

Before exporting your game, exclude `addons/godot_mcp/*` in your export preset.
