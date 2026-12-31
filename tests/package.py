"""Build a native add-on ZIP, then import it and test both binaries in isolation."""
from configparser import ConfigParser
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

base = Path("addons/godot_mcp")
windows = os.name == "nt"
platform = "windows" if windows else "linux"
server = base / "bin" / ("godot-mcp.exe" if windows else "godot-mcp")
bridge = base / "bin" / ("bridge.dll" if windows else "bridge.so")
cfg = ConfigParser()
cfg.read(base / "plugin.cfg")
meta = cfg["plugin"]
assert all(meta[k].strip('"') for k in ["name", "version", "description", "author", "script"])
version = meta["version"].strip('"')
assert (base / meta["script"].strip('"')).is_file()
assert (base / "LICENSE").read_bytes() == Path("LICENSE").read_bytes()
assert "MIT License" in Path("LICENSE").read_text()
extension = (base / "bridge.gdextension").read_text()
assert "godot_mcp_init" in extension
assert f'{platform}.x86_64 = "res://{bridge.as_posix()}"' in extension
assert struct.unpack(">II", Path("docs/icon.png").read_bytes()[16:24]) == (128, 128)
width, height = struct.unpack(">II", Path("docs/thumbnail.png").read_bytes()[16:24])
assert width * 9 == height * 16 and width > 0
assert re.search(r"Copyright .*\d{4} .+", (base / "LICENSE").read_text())
assert all(p["name"] for p in json.loads((base / "profiles.json").read_text()))
for binary in (server, bridge):
    data = binary.read_bytes()
    if windows:
        assert data[:2] == b"MZ"
        pe = struct.unpack_from("<I", data, 60)[0]
        assert data[pe:pe+6] == b"PE\0\0\x64\x86", binary
    else:
        assert data[:5] == b"\x7fELF\x02" and data[18:20] == b"\x3e\x00", binary

addon = [base / f for f in ("LICENSE", "THIRD_PARTY_NOTICES.md", "README.md", "plugin.cfg",
         "plugin.gd", "plugin.gd.uid", "profiles.json", "bridge.gdextension",
         "bridge.gdextension.uid", "runtime.gd", "runtime.gd.uid")]
source = addon + [Path(f) for f in ("README.md", "LICENSE", "Makefile", "go.mod", "go.sum",
          ".clang-format", ".gitattributes", "docs/ASSET_LIBRARY.md", "docs/RELEASE.md", "docs/icon.svg")]
for pattern in ("native/*.h", "native/*.cpp", "server/*.go", "tests/*.py", "docs/*.png"):
    source.extend(Path(".").glob(pattern))

dist = Path(os.environ.get("MCP_DIST", "dist"))
dist.mkdir(exist_ok=True)


def archive(label, files, *, native=False):
    path = dist / f"godot-mcp-{version}-{label}.zip"
    with ZipFile(path, "w") as z:
        for p in sorted(files, key=Path.as_posix):
            assert p.is_file() and not p.is_symlink(), p
            entry = ZipInfo(p.as_posix())
            entry.create_system = 3
            entry.external_attr = (0o100755 if p == server else 0o100644) << 16
            data = p.read_bytes()
            if native and p == base / "bridge.gdextension":
                # A single-platform install must only declare its own library.
                data = "".join(line for line in extension.splitlines(keepends=True)
                               if "res://" not in line or line.startswith(platform + ".")).encode()
            z.writestr(entry, data, compress_type=ZIP_DEFLATED, compresslevel=9)
    with ZipFile(path) as z:
        assert z.testzip() is None
        assert set(z.namelist()) == {p.as_posix() for p in files}
    print(path, path.stat().st_size, "bytes")
    return path


def check_install(path, libraries):
    with ZipFile(path) as z:
        assert all(name.startswith("addons/godot_mcp/") for name in z.namelist())
        manifest = ConfigParser()
        manifest.read_string(z.read((base / "bridge.gdextension").as_posix()).decode())
        declared = {v.strip('"').removeprefix("res://") for v in manifest["libraries"].values()}
        assert declared == {lib.as_posix() for lib in libraries}
        assert declared.issubset(z.namelist())
        assert z.read((base / "LICENSE").as_posix()) == Path("LICENSE").read_bytes()


binary = archive(platform + "-x86_64", addon + [server, bridge], native=True)
check_install(binary, [bridge])
# The Store add-on requires the companion server from a desktop release.
libraries = [base / "bin/bridge.so", base / "bin/bridge.dll"]
store = None
if all(p.is_file() for p in libraries):
    store = archive("store", addon + libraries)
    check_install(store, libraries)
    with ZipFile(store) as z:
        assert not any(name.endswith((".exe", "/godot-mcp")) for name in z.namelist())
src = archive("source", source)
engine = os.environ.get("GODOT_BIN") or shutil.which("godot")
assert engine, "Set GODOT_BIN to the Godot 4.8 executable"
with tempfile.TemporaryDirectory(prefix="Godot MCP ") as parent:
    project = Path(parent) / "verify"
    with ZipFile(binary) as z:
        assert all(name.startswith(base.as_posix() + "/") for name in z.namelist())
        assert z.getinfo(server.as_posix()).external_attr >> 16 == 0o100755
        z.extractall(project)
    env = dict(os.environ, HOME=parent, XDG_CACHE_HOME=parent + "/cache")
    (project / "project.godot").write_text('config_version=5\n[application]\nconfig/name="MCP Package Test"\n')

    def godot(*args):
        proc = subprocess.run([engine, "--headless", *args], cwd=project, env=env, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90)
        assert proc.returncode == 0 and "SCRIPT ERROR" not in proc.stdout, proc.stdout
        return proc.stdout

    godot("--import")
    assert "bridge.gdextension" in (project / ".godot/extension_list.cfg").read_text()
    (project / "test.gd").write_text('''extends SceneTree
func _initialize():
    var bridge = Engine.get_singleton("GodotMCPService")
    if bridge.call("dispatch","poll") == []:
        print("Bridge ready")
    quit()
''')
    assert "Bridge ready" in godot("--script", "test.gd")
    # Python's extractall discards Unix permissions. The editor restores them too.
    if not windows:
        (project / server).chmod(0o755)
    calls = [("initialize", {"protocolVersion": "2025-11-25"}), ("tools/list", {}),
             ("tools/call", {"name": "get_project_info", "arguments": {}})]
    messages = "".join(json.dumps(dict(id=i, jsonrpc="2.0", method=m, params=p)) + "\n"
                       for i, (m, p) in enumerate(calls, 1))
    proc = subprocess.run([project / server, "--mode", "offline", "--godot", engine],
                          input=messages, cwd=project, env=env, text=True, capture_output=True, timeout=30)
    assert proc.returncode == 0, proc.stderr
    init, tools, info = [json.loads(line)["result"] for line in proc.stdout.splitlines()]
    assert init["serverInfo"]["version"] == version
    assert "get_project_info" in {tool["name"] for tool in tools["tools"]}
    assert "MCP Package Test" in info["structuredContent"]["project"]
    assert "4.8" in info["structuredContent"]["godot"]
    print("ZIP clean import and offline MCP checks passed")

    if store:
        project = Path(parent) / "store"
        with ZipFile(store) as z:
            z.extractall(project)
        (project / "project.godot").write_text(
            'config_version=5\n[application]\nconfig/name="MCP Store Test"\n'
            'run/main_scene="res://main.tscn"\n')
        (project / "main.tscn").write_text('[gd_scene format=3]\n[node name="Main" type="Node2D"]\n')
        godot("--import")
        shutil.copyfile(Path(parent) / "verify/test.gd", project / "test.gd")
        assert "Bridge ready" in godot("--script", "test.gd")
        with ZipFile(binary) as z:
            z.extract(server.as_posix(), project)
        if not windows:
            (project / server).chmod(0o755)
        with (project / "project.godot").open("a") as out:
            out.write('\n[editor_plugins]\nenabled=PackedStringArray("res://addons/godot_mcp/plugin.cfg")\n')
        log = godot("--import")
        assert "Parse Error" not in log and "GDScript warning" not in log, log
        # An explicit export filter also removes the extension_list.cfg reference.
        (project / "export_presets.cfg").write_text(
            '[preset.0]\nname="Test"\nplatform="Linux"\nexport_filter="all_resources"\n'
            'exclude_filter="addons/godot_mcp/*"\n[preset.0.options]\nbinary_format/architecture="x86_64"\n')
        game = Path(parent) / "game.zip"
        godot("--export-pack", "Test", str(game))
        with ZipFile(game) as z:
            assert "project.binary" in z.namelist()
            assert not any("addons/godot_mcp/" in name for name in z.namelist())
            if ".godot/extension_list.cfg" in z.namelist():
                assert b"godot_mcp" not in z.read(".godot/extension_list.cfg")
        print("Store bridge import and filtered game export passed")

artifacts = sorted(dist.glob(f"godot-mcp-{version}-*.zip"))
(dist / "SHA256SUMS").write_text("".join(
    f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in artifacts), newline="\n")
