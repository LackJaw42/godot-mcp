# Godot MCP

Connect your AI client to the open Godot editor. Inspect a scene, edit nodes with undo, run a game and capture its output. The bottom panel shows which clients have access.

**Requires Godot 4.8** (standard precision) on Windows or Linux x86-64 and a compatible Streamable HTTP MCP client. Everything runs inside the native GDExtension — no standalone executable, Go, Python or Node.js required.

## Install

1. Install **Godot MCP** from the Godot Asset Store, or download **[`godot-mcp-0.7.0.zip`](https://github.com/LackJaw42/godot-mcp/releases/download/v0.7.0/godot-mcp-0.7.0.zip)** and extract it next to `project.godot` with the editor closed. Check for `addons/godot_mcp/plugin.cfg`.
2. Reopen the project, wait for import, then enable **Godot MCP** in **Project → Project Settings → Addons → Plugins**.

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
