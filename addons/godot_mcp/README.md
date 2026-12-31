# Godot MCP

Use an MCP client to work with scenes, scripts and running games in Godot 4.8. Supports standard-precision Windows and Linux x86-64 builds.

## Installation

For a complete install, extract the [desktop ZIP for your operating system](https://github.com/LackJaw42/godot-mcp/releases/tag/v0.6.0) next to `project.godot` with the editor closed. Reopen the project, wait for import and enable **Godot MCP** under **Project → Project Settings → Addons → Plugins**.

### Store installation

The Store ZIP includes both native bridges and requires the matching local server. Close the editor, download the [v0.6.0 desktop ZIP](https://github.com/LackJaw42/godot-mcp/releases/tag/v0.6.0) for your system and copy **only** the following file into the same path in your project.

- Windows — `addons/godot_mcp/bin/godot-mcp.exe`
- Linux — `addons/godot_mcp/bin/godot-mcp`

Reopen the project and enable the plugin. Linux restores the server's executable permission at startup.

## First connection

In the **Godot MCP** bottom panel, select a trusted client and click **Start server**. **Waiting** means the project registration is ready. Start the client manually from the folder containing `project.godot` or reload its MCP settings. Approve the connection in your client if prompted.

| Client | Command | Temporary project file |
| --- | --- | --- |
| Antigravity CLI | `agy` | `.agents/mcp_config.json` |
| Claude Code | `claude` | `.mcp.json` |
| Codex | `codex` | `.codex/config.toml` |
| Cursor | `cursor .` | `.cursor/mcp.json` |
| VS Code | `code .` | `.vscode/mcp.json` |

When the badge turns green, ask “What nodes are in my current scene?” Try a small change in a test project, then undo it in Godot.

## Access and cleanup

- **Edit and run** is the default. A connected client can change files and run code as your user. Use trusted projects and clients, and keep backups.
- **Read only** allows inspection of project content, logs and screenshots. Project getters and resource loaders can still run project code. **Paused** blocks requests. A client may send project context to its AI provider.
- **Disconnect** ends one session. Uncheck a client to revoke its access and prevent reconnection. Changes already in progress may finish.
- **Stop server** ends all sessions and the managed game. It restores the previous project files or removes temporary ones. Stop before committing or sharing. If you edited a registration file while connected, review it for stale `godot` entries and activation values. Global client settings are untouched.
- **Before exporting**, stop the server and add `addons/godot_mcp/*` to the preset's exclusion filter. Check that the exported game contains no plugin files or bridge references.

## Troubleshooting

- **Waiting** — Run the client as the same user in the project folder. Reload its MCP settings after each server restart and check sign-in or trust prompts. Antigravity requires a CLI version with workspace MCP support.
- **Error** — Hover over the badge for details. Check write access, valid JSON without comments or trailing commas, and conflicts with an existing `godot` entry. Uncheck and reselect the client to retry.
- **Missing bridge or server** — Verify the installed platform and files. On Linux use a current C++ runtime with GLIBCXX_3.4.31 or newer. Close Godot before replacing native files.
