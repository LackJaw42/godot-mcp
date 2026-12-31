# Godot MCP

Connect local MCP clients to the current Godot project. The bottom panel controls a per-project Go server. A C++ GDExtension applies operations on the Godot main thread.

## Installation

1. Use standard-precision Godot 4.8 on Windows or Linux x86-64. Extract the ZIP for your platform at the project root, keeping `res://addons/godot_mcp/plugin.cfg` intact.
2. Open the project and let the initial import finish. If installing while the editor is open, restart it to load the native library.
3. Under **Project → Project Settings → Addons → Plugins**, enable **Godot MCP**.
4. In the **Godot MCP** bottom panel, check the installed AI clients you want and click **Start server**. The plugin remembers your selection per project. It registers each client for this project and grants **Edit and run** access when it connects.
5. When the badge says **Waiting**, open the client yourself in the project directory or reload its MCP configuration. Complete any sign-in, workspace trust or MCP activation prompts. Look for a green **Connected** badge.

## Dashboard

| Color | Server | AI client |
|---|---|---|
| Green | Running | A real MCP session has initialized with access |
| Amber | Starting | Configuring, waiting for a connection, connecting or paused |
| Gray | Stopped | Off, selected while stopped, or disconnected |
| Red | Startup or communication failure | Configuration or tool error. Check the message or hover over the badge. |

- Check another client while the server is running to register it. Other clients keep their sessions. Uncheck a client to revoke access and disconnect every session using that profile. Check it again to retry.
- Under **Live sessions**, change a session to **Read only** or **Paused** at any time. **Disconnect** ends just that session. New connections with a valid activation start with edit access. Uncheck the profile to block reconnections.
- A tool error stays red until the next successful call. A running server can have zero connected clients. **Waiting** means the registration is ready and the server will keep listening.

## Connecting manually

| AI client | Run in the project directory | Temporary registration |
|---|---|---|
| Codex | `codex` | `.codex/config.toml` |
| Claude Code | `claude` | `.mcp.json` |
| Antigravity | `agy` | `.agents/mcp_config.json` |
| Cursor | `cursor .` | `.cursor/mcp.json` |
| VS Code | `code .` | `.vscode/mcp.json` |

The plugin never starts a client or opens a terminal. If a client is already running, reload its MCP configuration after each server restart to pick up the new activation.

For Antigravity, install [Antigravity CLI](https://antigravity.google/product/antigravity-cli) with workspace MCP support. Complete any workspace trust or MCP approval prompts in the terminal.

The plugin adds a project entry named `godot`. It preserves unrelated entries and refuses to overwrite a different server using the same name. JSON configuration must be valid JSON without comments, duplicate keys or trailing commas. The plugin leaves global settings alone.

Stop the server before committing or sharing the project. Each temporary entry contains absolute paths and a per-activation value authorizing the local relay to edit the project. Anyone with access to that value and the local user account could connect while the profile is active. On normal stop or deselection, the plugin revokes the activation and restores the original file or removes the file it created. If something else edited the file, the plugin leaves that version intact and logs a warning. The client window stays open.

## Trust and recovery

- Use trusted projects and clients. The plugin checks a per-profile activation in addition to the self-reported client label. The editor and client must run as the same user. Windows uses local named pipes restricted to that user. Linux uses private pipes in a shared user cache directory.
- Read access exposes project content, screenshots, logs and runtime state. Project getters and resource loaders can execute project code. Edit access also allows script changes, tests, settings changes and running the project with your OS privileges. Use trusted projects and maintain backups.
- Disconnect prevents further requests. Already dispatched edits may finish. **Stop game** ends the shared test process. **Stop server** ends every session and the managed game. A normal F5 run is separate.
- Scene batches use editor undo. A script replacement saves one recovery copy in `.godot/mcp-backups`. Resource, import and settings writes persist immediately. Save open work before testing.
- Games launched with `run_game` use a debug SceneTree wrapper and a separate process. Custom main loops and games relying on specific launch arguments may need adaptation. Image capture and shader diagnostics require a graphical session.
- The editor plugin requests exclusion of its files during export. Also exclude `addons/godot_mcp/*` in release presets and verify the exported contents for your target.

## First request

Ask a connected client to inspect the selected node and summarize its script, groups and connections. For an edit, ask it to fetch the scene revision, add a Label, save, run the scene and report diagnostics.

## Troubleshooting

If a client does not connect, check its window for sign-in and workspace trust prompts. Make sure the project directory is writable. If necessary, uncheck and recheck the affected client, then reload its MCP configuration or restart the client. On Linux the editor restores the server executable bit at start. The Linux binary needs a recent C++ runtime with GLIBCXX_3.4.31. Rebuild from source if needed.

Stop the server, disable the plugin and close the editor before replacing the native library or removing the addon. No project autoload is installed.
