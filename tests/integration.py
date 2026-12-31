"""Run a real editor, Streamable HTTP MCP clients and a game in an isolated project."""
import base64
import http.client
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import tomllib
from urllib.parse import urlparse

ROOT = Path(__file__).resolve().parents[1]
ADDON = Path("addons/godot_mcp")
WINDOWS = os.name == "nt"
GRAPHICAL = "--graphical" in sys.argv
GODOT = os.environ.get("GODOT_BIN") or shutil.which("godot")
assert GODOT, "Set GODOT_BIN to the Godot 4.8 executable"

PROJ = """config_version=5
[application]
config/name="MCP test"
run/main_scene="res://main.tscn"
[rendering]
renderer/rendering_method="gl_compatibility"
"""
PLUGINS = """
[editor_plugins]
enabled=PackedStringArray("res://addons/godot_mcp/plugin.cfg")
"""
# Drive the same controls a developer uses. This code never ships.
DRIVER = """
func _test_controls() -> void:
	# A graphical editor can enable plugins several frames before the scene opens.
	while not EditorInterface.get_edited_scene_root() or EditorInterface.get_edited_scene_root().scene_file_path != "res://main.tscn":
		await get_tree().process_frame
	make_bottom_panel_item_visible(panel)
	assert(status.text == "Stopped" and _selected().is_empty())
	assert(toggle.disabled)
	profiles["Codex"].check.button_pressed = true
	profiles["Cursor"].check.button_pressed = true
	profiles["VS Code"].check.button_pressed = true
	assert(not toggle.disabled)
	toggle.pressed.emit()
	while running:
		await get_tree().process_frame
		if not ready_for_clients:
			continue
		assert(status.text == "Running" and status.get_theme_color("font_color") == _color(SUCCESS))
		assert(_color(SUCCESS).g > _color(SUCCESS).r)
		if FileAccess.file_exists("res://quit.test"):
			toggle.pressed.emit()
			assert(status.text == "Stopped" and sessions.is_empty())
			get_tree().quit()
			return
		for title in profiles:
			var path = "res://" + title + ".test"
			if not FileAccess.file_exists(path):
				continue
			var command = FileAccess.get_file_as_string(path)
			var item = profiles[title]
			if command == "on" or command == "off":
				item.check.button_pressed = command == "on"
			elif command.begins_with("expect "):
				var expected = command.trim_prefix("expect ")
				if item.badge.text != expected:
					continue
				if expected == "Connected":
					assert(item.badge.get_theme_color("font_color") == _color(SUCCESS))
				if expected == "Error":
					assert(item.badge.get_theme_color("font_color") == _color(ERROR))
			else:
				for session in sessions.values():
					if session.label == title:
						if command == "disconnect":
							session.disconnect.pressed.emit()
						else:
							assert(not session.mode.disabled)
							session.mode.item_selected.emit(int(command))
			DirAccess.remove_absolute(path)
"""
# Count only successful calls, including those from a second session.
covered = set()


def read_entry(label):
    if label == "Codex":
        e = tomllib.loads(Path(".codex/config.toml").read_text(encoding="utf-8"))["mcp_servers"]["godot"]
        return e["url"], e["http_headers"]
    path = {"Cursor": ".cursor/mcp.json", "Antigravity": ".agents/mcp_config.json",
            "Claude Code": ".mcp.json"}[label]
    e = json.loads(Path(path).read_text(encoding="utf-8"))["mcpServers"]["godot"]
    url = e["serverUrl"] if label == "Antigravity" else e["url"]
    return url, e["headers"]


def http_exchange(url, method="POST", headers=None, body=b""):
    parsed = urlparse(url)
    conn = http.client.HTTPConnection(parsed.hostname, parsed.port, timeout=25)
    try:
        conn.request(method, parsed.path, body=body, headers=headers or {})
        resp = conn.getresponse()
        return resp.status, dict(resp.getheaders()), resp.read()
    finally:
        conn.close()


class Client:
    def __init__(self, label):
        self.label = label
        self.url, self.headers = read_entry(label)
        self.session_id = None
        self.id = 0
        # Verify GET returns 405 Method Not Allowed per Streamable HTTP spec.
        code, hdrs, _ = http_exchange(self.url, "GET", self.headers)
        assert code == 405, (code, hdrs)
        self.request("initialize", protocolVersion="2025-11-25", capabilities={},
                     clientInfo={"name": label, "version": "1.0"})
        assert self.session_id
        # Send notifications/initialized -> 202 Accepted.
        notif = json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}).encode()
        code, _, _ = http_exchange(self.url, "POST", self._headers(), notif)
        assert code == 202, code
        self.tools = self.request("tools/list")["tools"]

    def _headers(self):
        h = {"Content-Type": "application/json", **self.headers}
        if self.session_id:
            h["Mcp-Session-Id"] = self.session_id
        return h

    def access(self, value):
        control(self.label, value)

    def raw_request(self, method, **params):
        self.id += 1
        data = json.dumps(dict(jsonrpc="2.0", id=self.id, method=method, params=params)).encode()
        return http_exchange(self.url, "POST", self._headers(), data)

    def request(self, method, **params):
        code, hdrs, raw = self.raw_request(method, **params)
        assert code == 200, (code, raw)
        for k, v in hdrs.items():
            if k.lower() == "mcp-session-id":
                self.session_id = v
        msg = json.loads(raw)
        assert msg["id"] == self.id and "result" in msg, msg
        return msg["result"]

    def __call__(self, name, /, fail=False, **args):
        result = self.request("tools/call", name=name, arguments=args)
        assert result.get("isError", False) == fail, (name, args, result)
        if fail:
            return result["content"][0]["text"]
        value = result["structuredContent"]
        if name == "capture_game" or (name == "editor_view" and args.get("action") == "capture"):
            image = next(part for part in result["content"] if part["type"] == "image")
            png = base64.b64decode(image["data"], validate=True)
            assert image["mimeType"] == "image/png" and png.startswith(b"\x89PNG\r\n\x1a\n")
            assert struct.unpack(">II", png[16:24]) == (value["width"], value["height"])
        covered.add(name)
        return value


def wait(fn):
    for _ in range(1400):
        if fn():
            return
        time.sleep(.05)
    raise TimeoutError(fn)


def control(label, value):
    path = Path(label + ".test")
    tmp = path.with_suffix(".new")
    tmp.write_text(str(value))
    tmp.replace(path)
    wait(lambda: not path.exists())
    time.sleep(.05)


def rejected(url, token=""):
    hdrs = {"Content-Type": "application/json"}
    if token:
        hdrs["Authorization"] = token if token.startswith("Bearer ") else f"Bearer {token}"
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}}).encode()
    code, _, raw = http_exchange(url, "POST", hdrs, body)
    assert code == 403 and b"select" in raw, (code, raw)


def exercise():
    control("Codex", "expect Waiting")
    control("Cursor", "expect Waiting")
    assert not Path("home/launched").exists()
    assert not Path(".mcp.json").exists()
    control("VS Code", "expect Error")
    control("Claude Code", "expect Off")
    url, _ = read_entry("Codex")
    rejected(url)
    rejected(url, "000000000000000000000000")
    # Browser cross-origin requests must be rejected.
    code, _, _ = http_exchange(url, "POST", {"Origin": "https://evil.example", **read_entry("Codex")[1]}, b"{}")
    assert code == 403, code

    a, b = Client("Codex"), Client("Cursor")
    control("Codex", "expect Connected")
    control("Cursor", "expect Connected")
    assert len(a.tools) >= 23
    assert a("get_editor_state")["scene"] == "res://main.tscn"
    control("Antigravity", "on")
    control("Antigravity", "expect Waiting")
    assert not Path("home/launched").exists()
    agy = Client("Antigravity")
    control("Antigravity", "expect Connected")
    assert agy("get_editor_state")["scene"] == "res://main.tscn"
    agy_url, agy_headers = read_entry("Antigravity")
    key = agy_headers["Authorization"]
    control("Antigravity", "off")
    code, _, _ = agy.raw_request("ping")
    assert code == 403, code
    rejected(agy_url, key)
    assert not Path(".agents/mcp_config.json").exists()
    assert not Path("home/.gemini/config/mcp_config.json").exists()

    b.access(0)
    control("Cursor", "expect Paused")
    assert "permission" in b("get_editor_state", fail=True)
    b.access(1)
    control("Cursor", "expect Connected")
    assert a("inspect_node", path="DoesNotExist", fail=True)
    control("Codex", "expect Error")
    control("Cursor", "expect Connected")
    a("get_editor_state")
    control("Codex", "expect Connected")
    assert b("get_project_info")["name"] == "MCP test"
    assert "permission" in b("project_settings", action="set", key="test/x", value=2, fail=True)
    state = a("get_editor_state")
    print("Editor", state, flush=True)
    assert a("get_class_info", **{"class": "Node2D"})["methods"]
    assert a("get_scene_tree")["nodes"][0]["type"] == "Node2D"
    assert a("search_project", query="main.tscn")["matches"]
    old_url, old_hdrs = read_entry("Cursor")
    old_key = old_hdrs["Authorization"]
    b.access("off")
    code, _, _ = b.raw_request("ping")
    assert code == 403, code
    rejected(old_url, old_key)
    control("Cursor", "expect Off")
    control("Codex", "expect Connected")
    assert not Path(".cursor/mcp.json").exists()
    control("Cursor", "on")
    control("Cursor", "expect Waiting")
    rejected(old_url, old_key)
    b = Client("Cursor")
    control("Cursor", "expect Connected")
    b.access("disconnect")
    code, _, _ = b.raw_request("ping")
    assert code == 404, code
    assert a("get_editor_state")["scene"] == "res://main.tscn"
    rev = state["revision"]
    add = dict(op="add", type="Node2D", name="Player", properties={"position": {"type": "Vector2", "args": [10, 20]}})
    print("Rollback", a("apply_scene_changes", revision=rev, operations=[add, dict(op="set", path="Missing")], fail=True), flush=True)
    assert len(a("get_scene_tree")["nodes"]) == 1
    a("apply_scene_changes", revision=rev, operations=[add, dict(op="add", type="Label", name="Name", parent="Player", properties={"text": "Hello"})])
    assert "Stale" in a("apply_scene_changes", revision=rev, operations=[add], fail=True)
    assert a("inspect_node", path="Player/Name", properties=["text"])["properties"]["text"] == "Hello"
    a("manage_scene", action="undo")
    assert len(a("get_scene_tree")["nodes"]) == 1
    a("manage_scene", action="redo")
    assert len(a("get_scene_tree")["nodes"]) == 3
    a("manage_scene", action="save")
    assert "Player" in Path("main.tscn").read_text()
    key = "test/mcp"
    a("project_settings", action="set", key=key, value="ok")
    assert a("project_settings", action="get", key=key)["value"] == "ok"
    a("project_settings", action="clear", key=key)
    a("input_map", action="set", name="jump", events=[dict(key="Space")])
    assert "input/jump" in a("input_map", action="list")["settings"]
    a("manage_resource", action="create", type="BoxMesh", path="res://box.tres", properties={"size": {"type": "Vector3", "args": [1, 2, 3]}})
    assert a("manage_resource", action="inspect", path="res://box.tres")["type"] == "BoxMesh"
    path = "res://player.gd"
    text = "extends Node2D\nvar moves := 0\nfunc _process(_delta):\n\tif Input.is_action_pressed('jump'):\n\t\tmoves += 1\n"
    saved = a("script", action="create", path=path, text=text)
    changed = a("script", action="replace", path=path, old=":= 0", text=":= 2", revision=saved["revision"])
    a("script", action="restore", path=path, revision=changed["revision"])
    assert a("script", action="read", path=path)["text"] == text
    assert a("validate_script", path=path)["success"]
    rev = a("get_editor_state")["revision"]
    a("apply_scene_changes", revision=rev, operations=[dict(op="attach", resource=path, path="Player")])
    a("manage_scene", action="save")
    print("Saved scene", Path("main.tscn").read_text(), flush=True)
    Path("qa.gd").write_text("extends SceneTree\nfunc _initialize():\n    print('CLI test OK')\n    quit()\n")
    cli = a("project_cli", action="test", path="res://qa.gd")
    assert cli["success"] and "CLI test OK" in str(cli), cli
    if GRAPHICAL:
        a("editor_view", action="focus", path="Player", dimension=2)
        a("editor_view", action="capture", dimension=2, width=320)
    a("run_game", headless=True)
    assert len(a("inspect_runtime")["nodes"]) == 3
    assert a("inspect_runtime", mode="performance")["nodes"] > 0
    a("pause_game", paused=True)
    a("pause_game", paused=False)
    steps = [dict(kind="assert", path="Player", property="moves", equals=0), dict(kind="press", action="jump"), dict(kind="wait", frames=8),
             dict(kind="sample", path="Player", property="moves"), dict(kind="release", action="jump")]
    result = a("run_test_sequence", steps=steps)
    assert result["results"][-1]["value"] > 0, result
    assert "rendered" in a("capture_game", fail=True)
    print("Playtest", result, a("get_diagnostics"), flush=True)
    a("stop_game")
    if GRAPHICAL:
        a("run_game", headless=False)
        a("run_test_sequence", steps=[dict(kind="wait", frames=5)])
        a("send_input", kind="move", x=32, y=64)
        a("capture_game", width=320)
        a("stop_game")
    a("manage_scene", action="create", name="Level", type="Node3D", path="res://level.tscn")
    assert Path("level.tscn").exists()
    if GRAPHICAL:
        a("editor_view", action="camera", dimension=3, position=[2, 3, 4], target=[0, 0, 0])
        a("editor_view", action="capture", dimension=3, width=320)
    a("manage_resource", action="update", path="res://box.tres", properties={"size": {"type": "Vector3", "args": [4, 4, 4]}})
    assert "4" in a("manage_resource", action="inspect", path="res://box.tres")["properties"]["size"]
    a("manage_resource", action="create", type="AudioBusLayout", path="res://buses.tres", properties={"bus/1/name": "Music"})
    a("manage_resource", action="create", type="Animation", path="res://fade.tres", tracks=[
        dict(path="Label:modulate:a", keys=[dict(time=0, value=0), dict(time=1, value=1)])])
    a("manage_scene", action="open", path="res://main.tscn")
    rev = a("get_editor_state")["revision"]
    ops = [dict(op="add", type="AnimationPlayer", name="Animator"),
           dict(op="animation", path="Animator", name="fade", resource="res://fade.tres"),
           dict(op="add", type="Button", name="Click"),
           dict(op="connect", path="Click", signal="pressed", target="Click", method="hide"),
           dict(op="group", path="Click", name="buttons"),
           dict(op="instantiate", resource="res://level.tscn", name="World"),
           dict(op="add", type="MeshInstance3D", parent="World", name="Mesh", properties={"mesh": {"resource": "res://box.tres"}}),
           dict(op="reparent", path="Click", parent="Player"),
           dict(op="rename", path="Player/Click", name="Test")]
    result = a("apply_scene_changes", revision=rev, operations=ops)
    assert "buttons" in a("inspect_node", path="Player/Test")["groups"]
    assert a("inspect_node", path="Player/Test")["connections"]
    a("manage_scene", action="undo")
    assert len(a("get_scene_tree")["nodes"]) == 3
    a("manage_scene", action="redo")
    rev = a("get_editor_state")["revision"]
    a("apply_scene_changes", revision=rev, operations=[dict(op="remove", path="Player")])
    a("manage_scene", action="undo")
    assert a("inspect_node", path="Player/Test")["connections"]
    a("manage_scene", action="save")
    assert "pressed" in Path("main.tscn").read_text()
    rev = a("get_editor_state")["revision"]
    batch = [dict(op="add", type="Node2D", name="Tile" + str(i)) for i in range(100)]
    started = time.perf_counter()
    assert a("apply_scene_changes", revision=rev, operations=batch)["applied"] == 100
    print("100 node batch including HTTP and frame scheduling: %.2f ms" % ((time.perf_counter() - started) * 1000))
    assert len(a("get_scene_tree", limit=200)["nodes"]) >= 100
    a("manage_scene", action="undo")
    text = "large message " * 10000
    rev = a("get_editor_state")["revision"]
    a("apply_scene_changes", revision=rev, operations=[
        dict(op="set", path="Player/Name", properties={"tooltip_text": text})])
    assert a("inspect_node", path="Player/Name", properties=["tooltip_text"])["properties"]["tooltip_text"] == text
    a("manage_scene", action="undo")
    a("project_settings", action="set", key="test/conflict", value=234)
    a("project_settings", action="set", key="test/conflict", value=100, expected=999, fail=True)
    assert a("project_settings", action="get", key="test/conflict")["value"] == 234
    diagnostics = a("get_diagnostics", source="editor", errors_only=True, limit=8)
    unexpected = [e for e in diagnostics["entries"] if e.get("file", "") not in ("drivers/unix/net_socket_unix.cpp", "core/io/tcp_server.cpp")]
    assert not unexpected, unexpected
    control("Cursor", "expect Disconnected")
    # Even an uninstalled client can be registered for later use.
    control("Claude Code", "on")
    control("Claude Code", "expect Waiting")
    assert "godot" in json.loads(Path(".mcp.json").read_text(encoding="utf-8"))["mcpServers"]
    if GRAPHICAL:
        names = {tool["name"] for tool in a.tools}
        assert names == covered, names - covered
        print(f"All {len(names)} MCP tools returned successful results")
    Path("quit.test").touch()


def run():
    shutil.copytree(ROOT / ADDON, ADDON)
    script = ADDON / "plugin.gd"
    script.write_text(script.read_text().replace(
        '\tbridge = Engine.get_singleton("GodotMCPService")',
        '\tbridge = Engine.get_singleton("GodotMCPService")\n\t_test_controls.call_deferred()'
    ) + DRIVER)
    Path("project.godot").write_text(PROJ)
    Path("main.tscn").write_text('[gd_scene format=3]\n[node name="Main" type="Node2D"]\n')
    os.environ["HOME"] = str(Path.cwd() / "home")
    os.environ["XDG_CACHE_HOME"] = str(Path.cwd() / "home/.cache")
    Path("home/.gdignore").parent.mkdir()
    Path("home/.gdignore").touch()
    # Detect any automatic client or terminal launch.
    home = Path("home").resolve()
    (home / "bin").mkdir()
    if WINDOWS:
        os.environ.update(USERPROFILE=str(home), LOCALAPPDATA=str(home / "local"),
                          APPDATA=str(home / "roaming"))
    for name in ("codex", "cursor", "agy", "code", "x-terminal-emulator"):
        if WINDOWS:
            (home / "bin" / (name + ".cmd")).write_text('@echo %~n0 >> "%USERPROFILE%\\launched"\n')
        else:
            program = home / "bin" / name
            program.write_text('#!/bin/sh\necho "$0" >> "$HOME/launched"\n')
            program.chmod(0o755)
    os.environ["PATH"] = str(home / "bin")
    # A conflicting entry must fail independently of the waiting clients.
    Path(".vscode").mkdir()
    conflict = '{"servers":{"godot":{"command":"other"}}}'
    Path(".vscode/mcp.json").write_text(conflict)
    Path(".codex").mkdir()
    Path(".codex/config.toml").write_text("# keep this comment")
    with open("import.log", "w") as log:
        subprocess.run([GODOT, "--headless", "--import"], stdout=log, stderr=log, check=True, timeout=90)
    assert "bridge.gdextension" in Path(".godot/extension_list.cfg").read_text()
    Path("project.godot").write_text(PROJ + PLUGINS)
    with open("editor.log", "w") as log:
        display = ["--rendering-method", "gl_compatibility", "--rendering-driver", "opengl3", "--audio-driver", "Dummy"] if GRAPHICAL else ["--headless"]
        p = subprocess.Popen([GODOT, *display, "--editor", "main.tscn"], stdout=log, stderr=log)
        try:
            wait(lambda: p.poll() is not None or Path(".cursor/mcp.json").exists())
            assert p.poll() is None
            exercise()
            assert p.wait(timeout=10) == 0
            assert Path(".codex/config.toml").read_text(encoding="utf-8") == "# keep this comment"
            assert not Path(".cursor/mcp.json").exists()
            assert not Path(".mcp.json").exists()
            assert Path(".vscode/mcp.json").read_text() == conflict
            assert not (home / "launched").exists()
        finally:
            if p.poll() is None:
                p.terminate()
                p.wait(timeout=5)
            text = Path("editor.log").read_text(encoding="utf-8", errors="replace")
            if p.returncode or "SCRIPT ERROR" in text or "ERROR: Assertion" in text:
                print(text[-4000:])
            assert "SCRIPT ERROR" not in text and "ERROR: Assertion" not in text


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="Godot MCP ") as d:
        previous = Path.cwd()
        try:
            os.chdir(d)
            run()
        finally:
            os.chdir(previous)
    print("Integration passed")
