# Godot MCP

## Install dependencies

The prebuilt add-on includes the server. You do not need Go.

**Windows x86-64** — [Download Godot 4.8](https://github.com/godotengine/godot-builds/releases/download/4.8-stable/Godot_v4.8-stable_win64.exe.zip) if needed. Right-click the ZIP, choose **Extract All**, and run `Godot_v4.8-stable_win64.exe`. No extra runtime is required.

**Linux x86-64** — On Debian 13 or Ubuntu 24.04, install the C++ runtime and ZIP extractor.

```sh
sudo apt update
sudo apt install libstdc++6 unzip
```

If you need Godot, [download Godot 4.8 for Linux x86-64](https://github.com/godotengine/godot-builds/releases/download/4.8-stable/Godot_v4.8-stable_linux.x86_64.zip), extract the ZIP, and run `Godot_v4.8-stable_linux.x86_64`.

<details>
<summary>Build from source on Linux (optional)</summary>

From the repository root, install Make, the C++ compiler, and Go. Go downloads the required toolchain (1.24+) if needed.

```sh
sudo apt install build-essential golang-go
GOTOOLCHAIN=auto make -B -j2
```

Close the project, copy `addons/godot_mcp/` into your project’s `addons/` folder, then skip to step 3 below.

</details>

## Install in Godot

For manual client startup and Antigravity support, copy the current [add-on folder](addons/godot_mcp/) to your project's `addons/` directory with Godot closed, then follow step 3. The older 0.4.0 release ZIPs below still launch clients automatically.

1. Close the project and download the add-on for [Windows x86-64](dist/godot-mcp-0.4.0-windows-x86_64.zip?raw=true) or [Linux x86-64](dist/godot-mcp-0.4.0-linux-x86_64.zip?raw=true).
2. Extract the ZIP into the folder containing `project.godot`. Check that `addons/godot_mcp/plugin.cfg` exists there.
3. Reopen the project and wait for the import to finish. Go to **Project → Project Settings → Addons → Plugins** and check **On** next to **Godot MCP**.

![Godot MCP enabled in the Plugins list under Addons](docs/enable-godot-mcp.png)

## Use Godot MCP in the editor

Open **Godot MCP** in the bottom panel. Select a trusted client under **AI clients** and click **Start server**. When the badge says **Waiting**, open the client yourself in the project directory or reload its MCP configuration. Each connection starts with **Edit and run** access.

For **Antigravity**, run `agy` from the folder containing `project.godot` after starting the server.

![Cursor selected in the Godot MCP panel with Start server at the top right](docs/start-server.png)

Complete any sign-in or trust prompts in the client. When its badge turns green and says **Connected**, ask the client, “What nodes are in my current scene?”

Under **Live sessions**, choose **Read only** to allow inspection or **Paused** to suspend requests. **Disconnect** ends just that session.

![Connected session with the Paused, Read only, and Edit and run options visible](docs/live-session.png)

Click **Stop server** before sharing or committing the project. This ends all sessions and removes the temporary client registrations.
