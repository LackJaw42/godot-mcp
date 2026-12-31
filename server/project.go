package main

import (
	"context"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"time"
)

func isAddon(p string) bool {
	const dir = "addons/godot_mcp"
	return len(p) >= len(dir) && strings.EqualFold(p[:len(dir)], dir) && (len(p) == len(dir) || p[len(dir)] == '/')
}

func local(path string) (string, error) {
	p, ok := strings.CutPrefix(path, "res://")
	if !ok || !filepath.IsLocal(p) || filepath.ToSlash(filepath.Clean(p)) != p || p == "." || strings.ContainsAny(p, "\\:\x00") || isAddon(p) {
		return "", fmt.Errorf("expected a local res:// project path: %q", path)
	}
	cur := ""
	for _, s := range strings.Split(p, "/") {
		cur = filepath.Join(cur, s)
		if strings.HasPrefix(s, ".") || strings.HasSuffix(s, ".") || strings.HasSuffix(s, " ") {
			return "", errors.New("hidden or ambiguous paths excluded")
		}
		st, e := os.Lstat(cur)
		if e != nil && !os.IsNotExist(e) {
			return "", e
		}
		if st != nil && st.Mode()&os.ModeSymlink != 0 {
			return "", errors.New("symlinks excluded")
		}
	}
	return p, nil
}
func paths(v any) error {
	switch x := v.(type) {
	case M:
		for k, val := range x {
			if k == "text" || k == "old" {
				continue
			}
			if k == "resource" || k == "scene" {
				if _, err := local(str(x, k)); err != nil {
					return err
				}
			}
			if err := paths(val); err != nil {
				return err
			}
		}
	case []any:
		for _, val := range x {
			if e := paths(val); e != nil {
				return e
			}
		}
	case string:
		if strings.ContainsRune(x, 0) {
			return errors.New("embedded NUL excluded")
		}
		if strings.HasPrefix(x, "res://") {
			_, err := local(x)
			return err
		}
	}
	return nil
}

var symbols = regexp.MustCompile(`^\s*(@\w+(\(.*\))?\s+)*(static\s+)?(func|var|signal|class_name|class|const|enum)\s+`)
var dep = regexp.MustCompile(`(res|uid)://[^"\s')]+`)

func search(a M) (M, error) {
	mode, q, ext := str(a, "mode"), strings.ToLower(str(a, "query")), str(a, "extension")
	limit, skip := max(1, min(500, num(a, "limit", 60))), max(0, num(a, "offset", 0))
	matches := []M{}
	add := func(item M) bool {
		if skip > 0 {
			skip--
			return false
		}
		matches = append(matches, item)
		return len(matches) >= limit
	}
	root := "."
	if path := str(a, "path"); path != "" {
		var e error
		root, e = local(path)
		if e != nil {
			return nil, e
		}
	}
	err := filepath.WalkDir(root, func(p string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		p = filepath.ToSlash(p)
		if p != "." && (strings.HasPrefix(d.Name(), ".") || isAddon(p) || p == "builds") {
			if d.IsDir() {
				return fs.SkipDir
			}
			return nil
		}
		if !d.Type().IsRegular() || ext != "" && filepath.Ext(p) != "."+strings.TrimPrefix(ext, ".") {
			return nil
		}
		if mode == "" || mode == "files" {
			if strings.Contains(strings.ToLower(p), q) && add(M{"path": "res://" + p}) {
				return fs.SkipAll
			}
			return nil
		}
		switch filepath.Ext(p) {
		case ".gd", ".cs", ".godot", ".tscn", ".tres", ".gdshader", ".cfg":
		default:
			return nil
		}
		st, err := d.Info()
		if err != nil || st.Size() > 4<<20 {
			return nil
		}
		data, err := os.ReadFile(p)
		if err != nil {
			return err
		}
		for i, line := range strings.Split(string(data), "\n") {
			if !strings.Contains(strings.ToLower(line), q) || mode == "symbols" && !symbols.MatchString(line) {
				continue
			}
			lines := []string{strings.TrimSpace(line)}
			if mode == "dependencies" {
				lines = dep.FindAllString(line, -1)
			}
			for _, s := range lines {
				if add(M{"path": "res://" + p, "line": i + 1, "match": s[:min(len(s), 360)]}) {
					return fs.SkipAll
				}
			}
		}
		return nil
	})
	return M{"matches": matches, "limit_reached": len(matches) == limit}, err
}
func hash(data []byte) string { return fmt.Sprintf("%x", sha256.Sum256(data)) }
func atomicWrite(path string, data []byte) error {
	f, e := os.CreateTemp(filepath.Dir(path), ".mcp-*")
	if e != nil {
		return e
	}
	defer os.Remove(f.Name())
	if st, err := os.Stat(path); err == nil {
		if e = f.Chmod(st.Mode().Perm()); e != nil {
			f.Close()
			return e
		}
	}
	if _, e = f.Write(data); e != nil {
		f.Close()
		return e
	}
	if e = f.Close(); e != nil {
		return e
	}
	return os.Rename(f.Name(), path)
}
func (b *broker) script(ctx context.Context, a M) (M, error) {
	p, e := local(str(a, "path"))
	if e != nil {
		return nil, e
	}
	if ext := filepath.Ext(p); ext != ".gd" && ext != ".gdshader" {
		return nil, errors.New("expected .gd or .gdshader")
	}
	action := str(a, "action")
	if st, err := os.Stat(p); err == nil && (!st.Mode().IsRegular() || st.Size() > 4<<20) {
		return nil, errors.New("invalid or large script")
	}
	old, err := os.ReadFile(p)
	if action == "create" {
		if !os.IsNotExist(err) {
			return nil, errors.New("file already exists or unavailable")
		}
	} else if err != nil {
		return nil, err
	}
	if action == "read" {
		return M{"text": string(old), "revision": hash(old)}, nil
	}
	if !b.offline {
		if _, e = b.editor(ctx, "check_script", M{"path": str(a, "path")}); e != nil {
			return nil, e
		}
	}
	if _, ok := a["text"]; !ok && action != "restore" {
		return nil, errors.New("provide text")
	}
	data := []byte(str(a, "text"))
	if len(data) > 4<<20 {
		return nil, errors.New("script exceeds 4 MiB")
	}
	backup := filepath.Join(".godot", "mcp-backups", hash([]byte(p)))
	if action != "create" {
		if str(a, "revision") != hash(old) {
			return nil, errors.New("stale script revision, read again")
		}
		if action == "restore" {
			real, err := filepath.EvalSymlinks(backup)
			if err != nil || real != backup {
				return nil, errors.New("no local backup")
			}
			data, e = os.ReadFile(backup)
			if e != nil {
				return nil, e
			}
		} else {
			needle := str(a, "old")
			if needle == "" || strings.Count(string(old), needle) != 1 {
				return nil, errors.New("old must match exactly once")
			}
			data = []byte(strings.Replace(string(old), needle, string(data), 1))
		}
		if len(data) > 4<<20 {
			return nil, errors.New("script exceeds 4 MiB")
		}
		for _, path := range []string{".godot", filepath.Dir(backup), backup} {
			if st, err := os.Lstat(path); err == nil && st.Mode()&os.ModeSymlink != 0 {
				return nil, errors.New("backup symlinks excluded")
			}
		}
		if e = os.MkdirAll(filepath.Dir(backup), 0700); e != nil {
			return nil, e
		}
		if e = atomicWrite(backup, old); e != nil {
			return nil, e
		}
		current, e := os.ReadFile(p)
		if e != nil || hash(current) != hash(old) {
			return nil, errors.New("concurrent script edit")
		}
		e = atomicWrite(p, data)
	} else {
		if e = os.MkdirAll(filepath.Dir(p), 0755); e != nil {
			return nil, e
		}
		f, err := os.OpenFile(p, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0644)
		if err != nil {
			return nil, err
		}
		_, e = f.Write(data)
		f.Close()
	}
	if e != nil {
		return nil, e
	}
	result := M{"revision": hash(data), "path": str(a, "path")}
	if !b.offline {
		if _, err = b.editor(ctx, "refresh_script", M{"path": str(a, "path")}); err != nil {
			result["warning"] = err.Error()
		}
	}
	return result, nil
}
func (b *broker) info() (M, error) {
	data, e := os.ReadFile("project.godot")
	if e != nil {
		return nil, e
	}
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	v, e := exec.CommandContext(ctx, b.engine, "--version").Output()
	return M{"project": string(data), "godot": strings.TrimSpace(string(v))}, e
}
func (b *broker) cli(ctx context.Context, name string, a M) (M, error) {
	args := []string{"--headless", "--path", b.root}
	if name == "validate_script" || str(a, "action") == "test" {
		p, e := local(str(a, "path"))
		if e != nil || filepath.Ext(p) != ".gd" {
			return nil, errors.New("expected res:// script.gd")
		}
		args = append(args, "--script", str(a, "path"))
		if name == "validate_script" {
			args = append(args, "--check-only")
		}
	} else if str(a, "action") == "import" {
		args = append(args, "--import")
	} else {
		p, e := local(str(a, "path"))
		if e != nil || !strings.HasPrefix(p, "builds/") || str(a, "preset") == "" {
			return nil, errors.New("provide export preset and res://builds/... output")
		}
		if e = os.MkdirAll(filepath.Dir(p), 0755); e != nil {
			return nil, e
		}
		flag := "--export-release"
		if a["debug"] == true {
			flag = "--export-debug"
		}
		args = append(args, flag, str(a, "preset"), filepath.Join(b.root, p))
	}
	cmd := exec.CommandContext(ctx, b.engine, args...)
	logs := newLog()
	cmd.Stdout = logs
	cmd.Stderr = logs
	err := cmd.Run()
	v := logs.get(M{})
	v["success"] = err == nil
	if err != nil {
		v["error"] = err.Error()
	}
	return v, nil
}
func encode(m M) string { v, _ := json.Marshal(m); return string(v) }
