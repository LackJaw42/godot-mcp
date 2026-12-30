# Godot MCP

Connect local MCP clients to the current Godot project. The bottom panel controls a per-project Go server. A C++ GDExtension applies operations on the Godot main thread.

## Installation

1. Use standard-precision Godot 4.8 on Linux x86-64. Extract the Linux ZIP at the project root, keeping `res://addons/godot_mcp/plugin.cfg` intact.
2. Open the project and let the initial import finish. If installing while the editor is open, restart it to load the native library.
3. Under **Project → Project Settings → Plugins**, enable **Godot MCP**.
4. In the **Godot MCP** bottom panel, check the installed AI clients you want and click **Start server**. The plugin remembers your selection per project. It opens the clients in the project and grants **Edit and run** access as they connect.
5. Complete any sign-in, workspace trust or MCP activation prompts in the client itself. Look for a green **Connected** badge.

## Dashboard

| Color | Server | AI client |
|---|---|---|
| Green | Running | A real MCP session has initialized with access |
| Amber | Starting | Launching, paused, or waiting for the application to connect |
| Gray | Stopped | Off, selected while stopped, or disconnected |
| Red | Startup or communication failure | Setup, launch or tool error. Check the message or hover over the badge. |

- Check another client while the server is running to launch it. Other clients keep their sessions. Uncheck a client to revoke access and disconnect every session using that profile. Check it again to retry.
- Under **Live sessions**, change a session to **Read only** or **Paused** at any time. **Disconnect** ends just that session. New connections with a valid activation start with edit access. Uncheck the profile to block reconnections.
- A tool error stays red until the next successful call. A running server can have zero connected clients. After 20 seconds without initialization, the dashboard flags **No connection** and continues listening.

## Automatic startup

| AI client | Program | Temporary registration |
|---|---|---|
| Codex | `codex` in a terminal | `.codex/config.toml` |
| Claude Code | `claude` in a terminal | `.mcp.json` |
| Cursor | `cursor` in a new window | `.cursor/mcp.json` |
| VS Code | `code` in a new window | `.vscode/mcp.json` |

The broker looks for installed programs on PATH or in ~/.local/bin. Terminal clients need x-terminal-emulator, GNOME Terminal, Konsole, Alacritty, Kitty, XTerm or Foot. A missing application or conflicting entry is reported for that profile independently. This Linux version includes only clients with automatic setup.

The plugin adds a project entry named `godot`. It preserves unrelated entries and refuses to overwrite a different server using the same name. JSON configuration must be valid JSON without comments, duplicate keys or trailing commas. The plugin leaves global settings alone.

Stop the server before committing or sharing the project. Each temporary entry contains absolute paths and a per-activation value authorizing the local relay to edit the project. Anyone with access to that value and the local user account could connect while the profile is active. On normal stop or deselection, the plugin revokes the activation and restores the original file or removes the file it created. If something else edited the file, the plugin leaves that version intact and logs a warning. The client window stays open.

## Trust and recovery

- Use trusted projects and clients. The plugin checks a per-profile activation in addition to the self-reported client label. Connections use private pipes in the current user's cache directory. The editor and client must share that directory and user account.
- Read access exposes project content, screenshots, logs and runtime state. Project getters and resource loaders can execute project code. Edit access also allows script changes, tests, settings changes and running the project with your OS privileges. Use trusted projects and maintain backups.
- Disconnect prevents further requests. Already dispatched edits may finish. **Stop game** ends the shared test process. **Stop server** ends every session and the managed game. A normal F5 run is separate.
- Scene batches use editor undo. A script replacement saves one recovery copy in `.godot/mcp-backups`. Resource, import and settings writes persist immediately. Save open work before testing.
- Games launched with `run_game` use a debug SceneTree wrapper and a separate process. Custom main loops and games relying on specific launch arguments may need adaptation. Image capture and shader diagnostics require a graphical session.
- The editor plugin requests exclusion of its files during export. Also exclude `addons/godot_mcp/*` in release presets and verify the exported contents for your target.

## First request

Ask a connected client to inspect the selected node and summarize its script, groups and connections. For an edit, ask it to fetch the scene revision, add a Label, save, run the scene and report diagnostics.

## Troubleshooting

If a client does not connect, check its window for sign-in and workspace trust prompts. Make sure the program is available to Godot and the project directory is writable. If necessary, uncheck and recheck the affected client. A fresh launch opens a new session and leaves existing windows alone. The editor restores the server executable bit at start. The native binary needs a recent Linux C++ runtime with GLIBCXX_3.4.31. Rebuild from source if needed.

Stop the server, disable the plugin and close the editor before replacing the native library or removing the addon. No project autoload is installed.
