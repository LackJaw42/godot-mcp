## What changed

- Antigravity CLI joins Codex, Claude Code, Cursor and VS Code.
- **Start server** registers selected clients and waits. Open your client manually in the project folder. Already open? Reload the MCP configuration.
- The panel shows **Waiting** until a client connects. You can register a client before installing it.

## Which file should I download?

- **Windows or Linux x86-64** — Choose the matching desktop ZIP for Godot 4.8. It includes the server and native bridge.
- **Store ZIP** — Includes both native bridges. Install the companion server from the matching desktop ZIP as described in the bundled README.
- **Source ZIP** — For developers building the plugin.

Stop the server and close Godot before updating. Extract the desktop ZIP next to `project.godot`. Enable Godot MCP in the project's plugin settings. Use trusted clients only. New sessions have edit and run access.

Before exporting your game, exclude `addons/godot_mcp/*` in your export preset.
