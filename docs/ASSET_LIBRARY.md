# Asset Library release checklist

## Candidate listing

| Field | Proposed value |
|---|---|
| Name | Godot MCP |
| Type | Editor plugin |
| Category | Tools |
| Version | 0.4.0 |
| Engine | Godot 4.8, standard precision |
| Platform | Windows x86-64 or Linux x86-64 with libstdc++ providing GLIBCXX_3.4.31 |
| License | MIT |
| Icon | `docs/icon.png`, original 128 × 128 PNG |
| Install directory | `addons/godot_mcp/` |

### Short description

Connect local AI clients to Godot through MCP. Select individual clients and monitor color-coded session status in a bottom panel, inspect selections, edit scenes with undo, change project settings and run gameplay tests. Includes a Go server and a C++ GDExtension for Windows and Linux x86-64. Clients use stdio. No provider account is required by the plugin.

### Installation note

Install the complete addon, restart Godot after native library changes, enable Godot MCP under Plugins, select installed clients in the bottom panel and click Start server. When the badge says Waiting, open the client in the project directory. New sessions have edit access. Complete any login or trust prompts in the client. Edit access can run project code. Use only with trusted projects and clients.

## Local release checks

Use Python 3.11 or newer and set `GODOT_BIN` to the full path of the standard Godot 4.8 executable. On Linux, run `make -B -j2` followed by `make package`. Use `python3 tests/integration.py --graphical` for a desktop run.

To cross-compile the Windows build on Linux, extract the [LLVM-MinGW UCRT toolchain](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215), add its `bin` directory to PATH and run `make -B -j2 TARGET=windows CXX=x86_64-w64-mingw32-clang++`. Copy the working tree including the new binaries to Windows. Run `go test ./...`, `python tests/integration.py` and `python tests/package.py` there.

GitHub Actions builds both targets, tests on each OS and collects the verified archives in the `release` artifact. Run `sha256sum -c SHA256SUMS` inside the extracted artifact. Pushing a `v` tag matching the plugin version publishes the tested files to GitHub Releases after all checks pass.

- Each platform archive contains only the addon directory, its native binaries, metadata, UIDs, setup guide, license and dependency notices. It is the installable build.
- The companion source archive contains Go and C++ code, Godot interface declarations, addon sources, tests, docs and build instructions. Build it before installation.
- The package test opens the platform archive in a clean temporary project, runs a first Godot import and instantiates the native service. It checks version consistency, license, icon dimensions and the archive paths.
- The integration suite uses an isolated editor, simulated Codex, Cursor and Antigravity clients and a debug game. It exercises project settings, client isolation, rollback, undo, resource edits and runtime input.

## Before publication

1. Check the [current Asset Library submission guide](https://docs.godotengine.org/en/stable/community/asset_library/submitting_to_assetlib.html) and the live submission form. Review current native library and executable distribution rules, hosting options, supported engine versions, icon and preview requirements. The local checks cannot certify acceptance.
2. Confirm the contributor attribution and MIT license. Use a public source repository and a stable revision when publishing. Keep sources available for the exact binaries distributed. Ensure the hosted download uses the expected addon layout. Avoid an archive containing nested release ZIPs or a development project.
3. Verify the graphical editor panel, client configuration, permission changes, 2D and 3D captures, camera controls and shader diagnostics on Windows and Linux desktops. Test an exported game with the plugin files excluded. Capture real screenshots of the panel and a playtest for the listing.
4. Fill in the publisher account, repository URL, release revision, direct icon URL, preview links and issue tracker after hosting. Verify a fresh install from that exact hosted archive. Submit for review only after these checks.
