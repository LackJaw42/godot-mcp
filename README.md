# Godot MCP

Connect your AI client to the open Godot editor. Inspect a scene, edit nodes with undo, run a game and capture its output. The bottom panel shows which clients have access.

**Requires Godot 4.8** (standard precision) on Windows or Linux x86-64 and a compatible MCP client. The desktop ZIP includes the local server. You do not need Go or Node.js to run the plugin.

## Install

1. Download the **[Windows ZIP](https://github.com/LackJaw42/godot-mcp/releases/download/v0.6.0/godot-mcp-0.6.0-windows-x86_64.zip)** or **[Linux ZIP](https://github.com/LackJaw42/godot-mcp/releases/download/v0.6.0/godot-mcp-0.6.0-linux-x86_64.zip)**.
2. Close the project. Extract the ZIP next to `project.godot`. Check for `addons/godot_mcp/plugin.cfg`.
3. Reopen the project, wait for import, then enable **Godot MCP** in **Project → Project Settings → Addons → Plugins**.

Already installed the **Store** package? Follow the [companion server instructions](addons/godot_mcp/README.md#store-installation).

## Connect

1. Open **Godot MCP** in the bottom panel. Check a trusted client and click **Start server**.
2. When you see **Waiting**, open the client yourself in the project folder. If it is already open, reload its MCP configuration. Accept any trust prompts only for projects you trust.
3. When **Connected** turns green, try asking “Which nodes are in my current scene?”

| Client | Command from the project folder |
| --- | --- |
| Antigravity CLI | `agy` |
| Claude Code | `claude` |
| Codex | `codex` |
| Cursor | `cursor .` |
| VS Code | `code .` |

**New sessions can edit files and run code.** Use **Live sessions** to choose **Read only** or **Paused**. Uncheck a client to revoke access. Click **Stop server** before sharing or committing your project to remove temporary credentials.

For game exports, exclude `addons/godot_mcp/*` in the export preset. See [troubleshooting and permissions](addons/godot_mcp/README.md) or [building and testing](docs/ASSET_LIBRARY.md#development).

[MIT license](LICENSE) · [Releases](https://github.com/LackJaw42/godot-mcp/releases)
