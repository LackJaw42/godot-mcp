"""Make deterministic addon and rebuildable source archives and smoke-test the ZIP."""
from configparser import ConfigParser
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

base = Path("addons/godot_mcp")
bin_files = [base/"bin/godot-mcp", base/"bin/bridge.so"]
cfg = ConfigParser()
cfg.read(base/"plugin.cfg")
meta = cfg["plugin"]
assert all(meta[k].strip('"') for k in ["name","version","description","author","script"])
version = meta["version"].strip('"')
assert (base/meta["script"].strip('"')).is_file()
assert (base/"LICENSE").read_text()==Path("LICENSE").read_text()
assert "MIT License" in Path("LICENSE").read_text()
assert "godot_mcp_init" in (base/"bridge.gdextension").read_text()
assert struct.unpack(">II",Path("docs/icon.png").read_bytes()[16:24])==(128,128)
assert all(p.read_bytes().startswith(b"\x7fELF") for p in bin_files)
assert all(p["name"] for p in json.loads((base/"profiles.json").read_text()))
assert version in Path("server/tools.go").read_text()
addon = [base/f for f in ("LICENSE","THIRD_PARTY_NOTICES.md","README.md","plugin.cfg",
        "plugin.gd","plugin.gd.uid","profiles.json","bridge.gdextension","bridge.gdextension.uid",
        "runtime.gd","runtime.gd.uid")]
source = addon + [Path(f) for f in ("README.md","LICENSE","Makefile","go.mod",".clang-format",
          "docs/ASSET_LIBRARY.md","docs/icon.png","docs/icon.svg","tests/integration.py","tests/package.py")]
for glob in ("native/*.h","native/*.cpp","server/*.go"):
    source.extend(Path(".").glob(glob))

dist = Path("dist")
dist.mkdir(exist_ok=True)
def archive(label, files):
    path = dist/f"godot-mcp-{version}-{label}.zip"
    with ZipFile(path,"w",compression=ZIP_DEFLATED) as z:
        for p in sorted(files):
            assert p.is_file() and not p.is_symlink(), p
            entry = ZipInfo(p.as_posix())
            entry.create_system=3
            entry.external_attr=(0o100755 if p==bin_files[0] else 0o100644)<<16
            z.writestr(entry,p.read_bytes(),compress_type=ZIP_DEFLATED,compresslevel=9)
    with ZipFile(path) as z:
        assert z.testzip() is None
    print(path, path.stat().st_size, "bytes")
    return path

binary = archive("linux-x86_64",addon+bin_files)
src = archive("source",source)
(dist/"SHA256SUMS").write_text("".join(hashlib.sha256(p.read_bytes()).hexdigest()+"  "+p.name+"\n" for p in (binary,src)))
with tempfile.TemporaryDirectory() as parent:
    project=Path(parent)/"verify"
    with ZipFile(binary) as z:
        assert all(name.startswith(base.as_posix()+"/") for name in z.namelist())
        z.extractall(project)
    env=dict(os.environ,HOME=parent,XDG_CACHE_HOME=parent+"/cache")
    (project/"project.godot").write_text('config_version=5\n[application]\nconfig/name="MCP Package Test"\n')
    def godot(*args):
        proc=subprocess.run(["godot","--headless",*args],cwd=project,env=env,text=True,
                            stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=25)
        assert proc.returncode==0 and "SCRIPT ERROR" not in proc.stdout,proc.stdout
        return proc.stdout
    godot("--import")
    assert "bridge.gdextension" in (project/".godot/extension_list.cfg").read_text()
    (project/"test.gd").write_text('''extends SceneTree
func _initialize():
	var bridge = Engine.get_singleton("GodotMCPService")
	if bridge.call("dispatch","poll") == []:
		print("Bridge ready")
	quit()
''')
    assert "Bridge ready" in godot("--script","test.gd")
    print("ZIP clean import passed")
