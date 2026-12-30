# Godot MCP

A local MCP server for Godot 4.8 on Linux x86-64. Select individual AI clients in a color-coded Godot dashboard, edit the live scene with undo, run a saved project, and test gameplay over stdio.

[Install and connect a client](addons/godot_mcp/README.md) · [Release checklist](docs/ASSET_LIBRARY.md) · [MIT license](LICENSE)

## Build and verify

Use Go 1.24+, a C++20 compiler, Make, Python 3.11+ and the standard Godot 4.8 binary on PATH. Builds use the Go standard library and the Godot 4.8 GDExtension interface header. No dependency downloads are needed.

```sh
make -j2
make test
make package
```

The binaries are written to `addons/godot_mcp/bin/`. Copy the complete addon to a project or extract the Linux ZIP in `dist/`. The source ZIP contains the build inputs and tests. To update the ABI deliberately, run `godot --headless --dump-gdextension-interface` in a scratch directory, review the changes against `native/gdextension_interface.h`, and test with the targeted engine.

The integration test imports a temporary project, drives a copy of the panel, connects two real stdio relays, uses stand-in applications to check automatic registration, startup, access, dashboard colors, error recovery and cleanup, edits and saves a scene, exercises undo and rollback, runs a game and measures a batch of 100 additions. The package check imports the unmodified addon from the ZIP. On machines that block sockets, Godot's own debugger can log TCP listen errors. The MCP path uses pipes.

## Design

- `server/` implements newline-delimited MCP JSON-RPC over stdio, project search, script editing, the Godot CLI and managed games. The editor launches one Go broker per project. Each client launches the same binary in default relay mode. A private directory, file lock and per-session named pipes isolate projects. No TCP port is required.
- `native/` implements the C++ bridge, Variant conversion, editor operations, native undo journal, capture, tests and runtime inspection. The editor and game each poll nonblocking pipes on their main thread. The game inherits two private descriptors. Batches avoid one editor round trip per node.
- `addons/godot_mcp/` contains the plugin descriptor, GDExtension, profiles and GDScript adapters for the panel, logger, export hook and runtime SceneTree. The runtime wrapper is used only for managed launches.
- Clients can read concurrently. Mutations are serialized. A managed game is shared. Use the revision returned by `get_editor_state` for scene batches and the revision from `script` for replacements. Supply the new revision when saving to detect intervening edits. A script has one backup. Batch rollback is best effort for engine callbacks and project scripts with side effects.

## Tool guide

Use `tools/list` for the argument schemas. Godot resource paths start with `res://`. A node path is relative to the active scene root, written as `.`.

| Task | Tools and operations |
|---|---|
| Understand a project | `get_project_info`, `get_editor_state`, `search_project` for files, symbols, textual references or dependencies, `get_class_info` for native ClassDB members |
| Inspect scenes | `get_scene_tree` with depth, limit and property options, `inspect_node` for groups, signals, connections, script and properties |
| Edit scenes | `manage_scene` to create, open, save, undo or redo, `apply_scene_changes` for add, remove, set, rename, reparent, instantiate, attach, connect, disconnect, group, ungroup, tile, bake and animation |
| Edit resources | `manage_resource` to inspect, create or update .tres resources, set import options and reimport assets. Animation value tracks, TileSet atlases and AudioBusLayout properties are supported. |
| Configure a project | `project_settings` for list, get, set and clear, including autoload settings. `input_map` for persistent key, mouse, controller button and axis bindings. |
| Develop scripts | `script` for read, create, single-match replacement and restore of .gd or .gdshader files. `validate_script` for GDScript parse checks or shader loading with editor diagnostics. |
| Test a game | `run_game`, `pause_game`, `stop_game`, `inspect_runtime` for tree, node and performance, `get_diagnostics` for editor or game logs |
| Inspect visuals | `editor_view` for 2D/3D capture, selection or 3D camera placement, `capture_game` for a viewport, Control or pixel rectangle. Images are PNG MCP content blocks. |
| Simulate gameplay | `send_input` for actions, keys, motion, clicks and buttons. `run_test_sequence` adds frame waits, property samples, assertions, conditions and up to eight captures. |
| Automate builds | `project_cli` for imports, SceneTree test scripts and exports using existing presets and installed templates. Outputs go under `res://builds/`. |

Use `--mode offline --project /absolute/project/path --godot /path/to/godot` as server arguments for trusted automation without an open editor. This explicitly grants edit access to the launching process. Only filesystem, CLI and managed-game tools are available. Import the project first. Use the editor mode when working alongside a developer.

### Example scene edit

Read `get_editor_state`, replace the revision below with its result and send these arguments to `apply_scene_changes`. The current scene must have a root.

```json
{
  "revision": "revision-from-editor",
  "operations": [
    {"op":"add","type":"CharacterBody3D","name":"Player"},
    {"op":"add","type":"CollisionShape3D","name":"Collision","parent":"Player",
     "properties":{"shape":{"new_resource":"CapsuleShape3D","properties":{"radius":0.4}}}},
    {"op":"add","type":"Camera3D","name":"Camera","parent":"Player",
     "properties":{"position":{"type":"Vector3","args":[0,2,5]}}}
  ]
}
```

Use `{"resource":"res://material.tres"}` for existing resources. Typed constructors include vectors, colors, rectangles, transforms, quaternions, NodePath, StringName and selected packed arrays. JSON responses represent many non-JSON Godot types as strings. Use `get_class_info` to look up exact property names. Put new scene and resource files in existing folders.

### Example gameplay test

After saving and launching a scene with a Player node and a jump action, pass these arguments to `run_test_sequence`. Drop the capture step for headless CI.

```json
{
  "steps": [
    {"kind":"press","action":"jump"},
    {"kind":"wait","frames":5},
    {"kind":"release","action":"jump"},
    {"kind":"sample","path":"Player","property":"position"},
    {"kind":"capture","name":"jump","width":800},
    {"kind":"until","path":"Player","property":"grounded","equals":true,"frames":180}
  ]
}
```

The example assumes the player script exposes a boolean `grounded` property. Conditions run on process frames. Each test has a 120-second client timeout. Results contain frame numbers and image indices. Release simulated keys and mouse buttons explicitly.

## Scope

The first build targets standard-precision Godot 4.8 on Linux x86-64. It uses MCP initialize, ping, tool listing and tool calls over stdio. Select Codex, Claude Code, Cursor or VS Code and click **Start server**. The broker configures and launches the selected apps, then enables editing on initialized sessions. The AI client handles its own sign-in and trust prompts. The Linux build lists only clients with automatic project setup. To add an adapter, extend the built-in launcher registry in `server/launch.go`, implement its project format in `server/configure.go` and add its name to `profiles.json`. Search reads supported text formats up to 4 MiB per file. Resource edits and scene batches can execute user-defined editor code. Use trusted projects and clients.
