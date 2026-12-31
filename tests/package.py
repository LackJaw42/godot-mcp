"""Build self-contained GDExtension add-on and source ZIPs, then verify clean import and export."""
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

# Verify current platform shared library format and ensure no standalone executables exist.
data = bridge.read_bytes()
if windows:
    assert data[:2] == b"MZ"
    pe = struct.unpack_from("<I", data, 60)[0]
    assert data[pe:pe + 6] == b"PE\0\0\x64\x86", bridge
else:
    assert data[:5] == b"\x7fELF\x02" and data[18:20] == b"\x3e\x00", bridge
assert not (base / "bin/godot-mcp").exists() and not (base / "bin/godot-mcp.exe").exists()

addon = [base / f for f in ("LICENSE", "THIRD_PARTY_NOTICES.md", "README.md", "plugin.cfg",
         "plugin.gd", "plugin.gd.uid", "profiles.json", "bridge.gdextension",
         "bridge.gdextension.uid", "runtime.gd", "runtime.gd.uid")]
source = addon + [Path(f) for f in ("README.md", "LICENSE", "Makefile",
          ".clang-format", ".gitattributes", "docs/ASSET_LIBRARY.md", "docs/RELEASE.md", "docs/icon.svg")]
for pattern in ("native/*.h", "native/*.cpp", "tests/*.py", "tests/*.cpp", "docs/*.png"):
    source.extend(Path(".").glob(pattern))

dist = Path(os.environ.get("MCP_DIST", "dist"))
dist.mkdir(exist_ok=True)


def archive(name, files, *, single_platform=False):
    path = dist / name
    with ZipFile(path, "w") as z:
        for p in sorted(files, key=Path.as_posix):
            assert p.is_file() and not p.is_symlink(), p
            entry = ZipInfo(p.as_posix())
            entry.create_system = 3
            entry.external_attr = 0o100644 << 16
            content = p.read_bytes()
            if single_platform and p == base / "bridge.gdextension":
                content = "".join(line for line in extension.splitlines(keepends=True)
                                  if "res://" not in line or line.startswith(platform + ".")).encode()
            z.writestr(entry, content, compress_type=ZIP_DEFLATED, compresslevel=9)
    with ZipFile(path) as z:
        assert z.testzip() is None
        assert set(z.namelist()) == {p.as_posix() for p in files}
    print(path, path.stat().st_size, "bytes")
    return path


def check_install(path, libraries):
    with ZipFile(path) as z:
        assert all(name.startswith("addons/godot_mcp/") for name in z.namelist())
        assert not any(name.endswith((".exe", "/godot-mcp")) for name in z.namelist())
        assert all((info.external_attr >> 16) == 0o100644 for info in z.infolist())
        manifest = ConfigParser()
        manifest.read_string(z.read((base / "bridge.gdextension").as_posix()).decode())
        declared = {v.strip('"').removeprefix("res://") for v in manifest["libraries"].values()}
        assert declared == {lib.as_posix() for lib in libraries}
        assert declared.issubset(z.namelist())
        assert z.read((base / "LICENSE").as_posix()) == Path("LICENSE").read_bytes()


all_libraries = [base / "bin/bridge.so", base / "bin/bridge.dll"]
both = all(p.is_file() for p in all_libraries)
libraries = all_libraries if both else [bridge]
pkg = archive(f"godot-mcp-{version}.zip", addon + libraries, single_platform=not both)
check_install(pkg, libraries)
src = archive(f"godot-mcp-{version}-source.zip", source)

engine = os.environ.get("GODOT_BIN") or shutil.which("godot")
assert engine, "Set GODOT_BIN to the Godot 4.8 executable"
with tempfile.TemporaryDirectory(prefix="Godot MCP ") as parent:
    project = Path(parent) / "verify"
    with ZipFile(pkg) as z:
        z.extractall(project)
    env = dict(os.environ, HOME=parent, XDG_CACHE_HOME=parent + "/cache")
    (project / "project.godot").write_text(
        'config_version=5\n[application]\nconfig/name="MCP Package Test"\n'
        'run/main_scene="res://main.tscn"\n')
    (project / "main.tscn").write_text('[gd_scene format=3]\n[node name="Main" type="Node2D"]\n')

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
    if bridge.call("dispatch", "poll") == []:
        print("Bridge ready")
    quit()
''')
    assert "Bridge ready" in godot("--script", "test.gd")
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
    print("Self-contained addon import and filtered game export passed")

artifacts = sorted(dist.glob(f"godot-mcp-{version}*.zip"))
(dist / "SHA256SUMS").write_text("".join(
    f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in artifacts), newline="\n")
