# Godot Asset Store submission

Follow the [submission guidelines](https://store.godotengine.org/guidelines/) and review the live form before uploading. GitHub Releases and the Godot Asset Store are separate publications.

## Listing draft

| Field | Value |
| --- | --- |
| Name | Godot MCP |
| Asset type | Addon |
| Version | 0.6.0 |
| Tested engine | Godot 4.8 stable, standard precision |
| Platforms | Windows and Linux x86-64 |
| License | MIT |
| Thumbnail | [1280 × 720 PNG](thumbnail.png) |
| Upload | `godot-mcp-0.6.0-store.zip` |
| Source | [v0.6.0](https://github.com/LackJaw42/godot-mcp/tree/v0.6.0) |

**Summary**

Connect MCP clients to the Godot editor to inspect scenes, make edits and test running games. Requires a separate local server.

**Description**

Godot MCP adds a bottom panel for managing local MCP connections. Select a client, start the server and open the client in your project folder. You can inspect nodes, undo scene edits, run a game and capture screenshots. The panel lets you pause, restrict or disconnect each session.

The Store package includes native GDExtension libraries for Windows and Linux x86-64. Install the matching companion server from the [desktop release](https://github.com/LackJaw42/godot-mcp/releases/tag/v0.6.0) as described in the bundled README. Clients start with edit and run access. Use trusted clients and projects only.

**Listing checks**

- Select existing tags such as editor, automation or testing after checking the live singular and plural forms. Avoid the asset name as a tag.
- Disclose AI assistance with implementation, documentation and tests in the submission form.
- Upload the Store ZIP and the 16:9 thumbnail separately. The desktop archives include executables and the source archive is a development kit.
- Verify the license and platform fields. Confirm the external server requirement is visible before download.

## Development

Use Godot 4.8 standard precision, Python 3.11+, Go 1.24+, Make and a C++20 compiler. Set `GODOT_BIN` to the absolute path of the Godot executable. From the repository root on Linux, run the following in a disposable source copy because the build replaces bundled binaries.

```sh
go mod download
go mod verify
go mod tidy -diff
go vet ./...
GOOS=windows go vet ./...
go test -count=1 -race -cover ./...
make -B -j2
make test
xvfb-run -a python3 tests/integration.py --graphical
MCP_DIST=packages python3 tests/package.py
(cd packages && sha256sum -c SHA256SUMS)
```

The CI workflow pins the LLVM-MinGW toolchain and Godot archive checksums. It builds both targets from source, runs native tests on both operating systems and exercises the graphical editor on Linux. The integration suite uses local protocol clients to test registration, scene edits, access control and game input. Sign-in and discovery by third-party AI applications require separate testing.

The package test checks the license, thumbnail, archive paths, declared libraries, clean import and offline MCP responses. With both platform libraries available it also builds the Store ZIP, tests the bridge and checks an exported game with the documented exclusion filter. The source ZIP requires a native build.

Update the plugin version, server version, download links, listing and release notes together. A matching version tag publishes the tested archives, thumbnail and checksums after the CI jobs pass.
