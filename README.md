# Godot MCP

## Dependencies

- Use **Godot 4.8** (standard precision) on **Linux x86-64**. If Godot reports a missing `GLIBCXX_3.4.31`, update `libstdc++` through your package manager.
- Install at least one client and make its command available on Godot’s `PATH` or in `~/.local/bin`. Choose Codex (`codex`), Claude Code (`claude`), Cursor (`cursor`), or VS Code (`code`). Codex and Claude Code also need a terminal such as GNOME Terminal or Konsole.

The Linux ZIP includes the server and native bridge. To build them yourself, install Go 1.24+, a C++20 compiler, and Make, then run `make -j2` from the repository root. Copy `addons/godot_mcp/` into your project’s `addons/` folder and skip to step 3 below.

## Install in Godot

1. Close the project and [download the Linux ZIP](dist/godot-mcp-0.3.0-linux-x86_64.zip?raw=true).
2. Extract the ZIP into the folder containing `project.godot`. Check that `addons/godot_mcp/plugin.cfg` exists there.
3. Reopen the project and wait for the import to finish. Go to **Project → Project Settings → Addons → Plugins** and check **On** next to **Godot MCP**.

![Godot MCP enabled in the Plugins list under Addons](docs/enable-godot-mcp.png)

## Use Godot MCP in the editor

Open **Godot MCP** in the bottom panel. Select a trusted client under **AI clients** and click **Start server**. The plugin opens the client with **Edit and run** access.

![Cursor selected in the Godot MCP panel with Start server at the top right](docs/start-server.png)

Complete any sign-in or trust prompts in the client. When its badge turns green and says **Connected**, ask the client, “What nodes are in my current scene?”

Under **Live sessions**, choose **Read only** to allow inspection or **Paused** to suspend requests. **Disconnect** ends just that session.

![Connected session with the Paused, Read only, and Edit and run options visible](docs/live-session.png)

Click **Stop server** before sharing or committing the project. This ends all sessions and removes the temporary client registrations.
