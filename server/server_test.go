package main

import (
	"bytes"
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestCatalog(t *testing.T) {
	seen := map[string]bool{}
	for _, tool := range catalog {
		if seen[tool.name] || tool.name == "" {
			t.Fatal("invalid name", tool.name)
		}
		seen[tool.name] = true
		if _, e := json.Marshal(schemas[tool.name]); e != nil {
			t.Fatal(e)
		}
	}
	for _, bad := range []M{
		{"revision": "v"},
		{"revision": "v", "operations": []any{M{"op": "unknown"}}},
		{"revision": "v", "operations": []any{M{"op": "set", "path": true}}},
	} {
		if validate(bad, schemas["apply_scene_changes"]) == nil {
			t.Fatal("expected rejection", bad)
		}
	}
}

func TestPermissionsAndConfinement(t *testing.T) {
	t.Chdir(t.TempDir())
	if err := os.Symlink(t.TempDir(), "external"); err != nil {
		t.Fatal(err)
	}
	for _, bad := range []string{"res://../test.gd", "res://external/file.gd", "res://.godot/a.gd", "res://addons/godot_mcp/plugin.gd", "/tmp/test", "res://a/../b.gd"} {
		if _, err := local(bad); err == nil {
			t.Fatal("accepted", bad)
		}
	}
	b := broker{}
	c := session{access: "read"}
	if _, e := b.call(context.Background(), &c, "project_settings", M{"action": "set", "key": "a/b", "value": true}); e == nil {
		t.Fatal("read session changed settings")
	}
}

func TestOfflineProtocol(t *testing.T) {
	var out bytes.Buffer
	b := broker{offline: true}
	in := strings.NewReader(
		"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}\n" +
			"{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n" +
			"{\"jsonrpc\":\"2.0\",\"id\":\"test\",\"method\":\"tools/list\"}\n" +
			"{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"not_a_tool\"}}\n")
	b.serve(&session{access: "edit"}, in, &out)
	if bytes.Count(out.Bytes(), []byte("\n")) != 3 || bytes.Contains(out.Bytes(), []byte("apply_scene_changes")) || !strings.Contains(out.String(), "isError") {
		t.Fatal(out.String())
	}
}

func TestConflictAndRecovery(t *testing.T) {
	t.Chdir(t.TempDir())
	b := broker{offline: true}
	ctx := context.Background()
	a := M{"path": "res://test.gd", "action": "create", "text": "extends Node"}
	v, e := b.script(ctx, a)
	if e != nil {
		t.Fatal(e)
	}
	a["action"] = "replace"
	a["old"] = "Node"
	a["text"] = "Node2D"
	a["revision"] = v["revision"]
	changed, e := b.script(ctx, a)
	if e != nil {
		t.Fatal(e)
	}
	if _, e = b.script(ctx, a); e == nil {
		t.Fatal("accepted stale revision")
	}
	a["action"] = "restore"
	a["revision"] = changed["revision"]
	restored, e := b.script(ctx, a)
	if e != nil || restored["revision"] != v["revision"] {
		t.Fatal(restored, e)
	}
}
func BenchmarkValidateBatch(b *testing.B) {
	ops := make([]any, 100)
	for i := range ops {
		ops[i] = M{"op": "add", "type": "Node2D", "name": "Player"}
	}
	args := M{"revision": "v", "operations": ops}
	for b.Loop() {
		if err := validate(args, schemas["apply_scene_changes"]); err != nil {
			b.Fatal(err)
		}
	}
}

func TestPerClientSetup(t *testing.T) {
	for label, spec := range launchers {
		path := spec.file
		t.Run(label, func(t *testing.T) {
			root := t.TempDir()
			t.Chdir(root)
			if err := os.MkdirAll(filepath.Dir(path), 0700); err != nil {
				t.Fatal(err)
			}
			original := "# Existing notes\n[mcp_servers.other]\ncommand = \"other\"\n"
			if label != "Codex" {
				original = `{"number":9007199254740993,"mcpServers":{"other":{"command":"a"}},"servers":{"extra":{"command":"b"}}}`
			}
			if err := os.WriteFile(path, []byte(original), 0600); err != nil {
				t.Fatal(err)
			}
			read := func() string {
				data, err := os.ReadFile(path)
				if err != nil {
					t.Fatal(err)
				}
				return string(data)
			}
			key := randomID()
			registration, err := register(root, label, key)
			if err != nil {
				t.Fatal(err)
			}
			before := read()
			if !strings.Contains(before, "godot-mcp") || !strings.Contains(before, label) {
				t.Fatal(before)
			}
			if _, err := register(root, label, key); err != nil || read() != before {
				t.Fatal("setup should be idempotent", err)
			}
			for other, spec := range launchers {
				file := spec.file
				if other != label {
					if _, err := os.Stat(file); !os.IsNotExist(err) {
						t.Fatalf("unexpected change to %s", other)
					}
				}
			}
			if err := registration.restore(); err != nil {
				t.Fatal(err)
			}
			after := read()
			if label == "Codex" {
				if after != original {
					t.Fatal(after)
				}
			} else {
				var compact bytes.Buffer
				if err := json.Compact(&compact, []byte(after)); err != nil {
					t.Fatal(err)
				}
				if !strings.Contains(after, "9007199254740993") || !strings.Contains(after, "other") || !strings.Contains(after, "extra") || strings.Contains(after, "godot-mcp") {
					t.Fatal(after)
				}
			}
		})
	}
}
func TestSetupRejectsConflicts(t *testing.T) {
	root := t.TempDir()
	t.Chdir(root)
	for _, input := range []string{
		`{"mcpServers":{"godot":{"command":"existing"}}}`,
		`{"mcpServers":0,"mcpServers":{}}`,
		`{"mcpServers":null}`,
		`{bad`,
	} {
		if err := os.WriteFile(".mcp.json", []byte(input), 0600); err != nil {
			t.Fatal(err)
		}
		{
			if _, err := register(root, "Claude Code", randomID()); err == nil {
				t.Fatal("accepted invalid input")
			}
			data, _ := os.ReadFile(".mcp.json")
			if string(data) != input {
				t.Fatal("unexpected overwrite")
			}
		}
	}
	if err := os.Symlink(t.TempDir(), ".cursor"); err != nil {
		t.Fatal(err)
	}
	if _, err := register(root, "Cursor", randomID()); err == nil {
		t.Fatal("wrote via symlink")
	}
	if err := os.Mkdir(".codex", 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(".codex/config.toml", []byte("[mcp_servers.godot]\ncommand = 'other'\n"), 0600); err != nil {
		t.Fatal(err)
	}
	if _, err := register(root, "Codex", randomID()); err == nil {
		t.Fatal("overwrote existing entry")
	}
}

func TestPreserveConcurrentChanges(t *testing.T) {
	root := t.TempDir()
	for label := range launchers {
		r, err := register(root, label, randomID())
		if err != nil {
			t.Fatal(err)
		}
		changed := append(r.installed, '\n')
		if err = os.WriteFile(r.path, changed, 0600); err != nil {
			t.Fatal(err)
		}
		if err = r.restore(); err == nil {
			t.Fatal("should detect an edit")
		}
		data, _ := os.ReadFile(r.path)
		if !bytes.Equal(data, changed) {
			t.Fatal("clobbered change")
		}
	}
}

func TestNestedProjectPaths(t *testing.T) {
	t.Chdir(t.TempDir())
	ctx := context.Background()
	b := broker{offline: true}
	path := "res://levels/space room/玩家.gd"
	created, err := b.script(ctx, M{"path": path, "action": "create", "text": "extends Node"})
	if err != nil || created["path"] != path {
		t.Fatal(created, err)
	}
	for _, bad := range []string{"res://C:/escape.gd", `res://levels\outside.gd`, "res://levels/test.gd:stream", "res://levels./script.gd", "res://levels /script.gd", "res://Addons/Godot_MCP/plugin.gd", "res://addons/godot_mcp"} {
		if _, err := local(bad); err == nil {
			t.Errorf("accepted %q", bad)
		}
	}
	for _, d := range []string{"addons/godot_mcp", "builds", ".godot"} {
		if err := os.MkdirAll(d, 0755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(filepath.Join(d, "generated.gd"), []byte("extends Node"), 0644); err != nil {
			t.Fatal(err)
		}
	}
	for _, a := range []M{{"extension": "gd"}, {"mode": "references", "query": "extends"}, {"path": "res://levels/space room"}} {
		result, err := search(a)
		if err != nil {
			t.Fatal(err)
		}
		matches := result["matches"].([]M)
		if len(matches) != 1 || matches[0]["path"] != path {
			t.Fatalf("unexpected search result: %v", matches)
		}
	}
}

func TestActivationAndProjectIsolation(t *testing.T) {
	t.Chdir(t.TempDir())
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	p, err := endpoint(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	q, err := endpoint(t.TempDir())
	if err != nil || p == q {
		t.Fatalf("endpoints must be unique: %q, %q, %v", p, q, err)
	}
	k := randomID()
	b := broker{active: map[string]*activation{"Cursor": {key: k}, "Codex": {}}}
	if !b.authorized("Cursor", k) || b.authorized("Codex", k) || b.authorized("Codex", "") || b.authorized("Other", k) {
		t.Fatal("activation not bound to selected profile")
	}
}
