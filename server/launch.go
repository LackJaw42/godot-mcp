package main

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"time"
)

// Only built-in adapters may launch programs. Presets and MCP tool arguments
// never supply arbitrary executable paths.
type launcher struct {
	file, binary string
	terminal     bool
}

var launchers = map[string]launcher{
	"Codex":       {".codex/config.toml", "codex", true},
	"Claude Code": {".mcp.json", "claude", true},
	"Cursor":      {".cursor/mcp.json", "cursor", false},
	"VS Code":     {".vscode/mcp.json", "code", false},
}

func executable(name string) string {
	if path, err := exec.LookPath(name); err == nil && filepath.IsAbs(path) {
		return path
	}
	if home, err := os.UserHomeDir(); err == nil {
		path := filepath.Join(home, ".local", "bin", name)
		if _, err := exec.LookPath(path); err == nil {
			return path
		}
	}
	return ""
}

func launchCommand(root, label string) (*exec.Cmd, error) {
	spec, ok := launchers[label]
	if !ok {
		return nil, fmt.Errorf("unsupported client %q", label)
	}
	path := executable(spec.binary)
	if path == "" {
		return nil, fmt.Errorf("could not find %s in PATH or ~/.local/bin", spec.binary)
	}
	if !spec.terminal {
		return exec.Command(path, "--new-window", root), nil
	}
	for _, name := range []string{"x-terminal-emulator", "gnome-terminal", "konsole", "alacritty", "kitty", "xterm", "foot"} {
		if term := executable(name); term != "" {
			args := []string{"-e"}
			switch name {
			case "gnome-terminal":
				args = []string{"--"}
			case "kitty", "foot":
				args = nil
			}
			args = append(args, path)
			if label == "Codex" {
				args = append(args, "-C", root)
			}
			return exec.Command(term, args...), nil
		}
	}
	return nil, fmt.Errorf("no supported terminal found to open %s", label)
}

type activation struct {
	key    string
	config *registration
}

func (b *broker) clientState(label, state, problem string) {
	b.send(M{"event": "launch", "label": label, "state": state, "error": problem})
}

// The editor control stream serializes changes. Publish a new key only after
// installing the entry, and revoke it before closing sessions or cleanup.
func (b *broker) selectProfiles(labels []any) {
	wanted := map[string]bool{}
	for _, v := range labels {
		if name, ok := v.(string); ok {
			wanted[name] = true
		}
	}
	b.mu.Lock()
	if b.active == nil {
		b.active = map[string]*activation{}
	}
	removed := map[string]*activation{}
	for label, a := range b.active {
		if !wanted[label] {
			removed[label] = a
			delete(b.active, label)
		}
	}
	for _, c := range b.sessions {
		if !wanted[c.label] {
			c.disconnect()
		}
	}
	b.mu.Unlock()
	for label, a := range removed {
		if a.config != nil {
			if err := a.config.restore(); err != nil {
				fmt.Fprintf(os.Stderr, "Godot MCP %s: %v\n", label, err)
			}
		}
	}
	for _, v := range labels {
		label, ok := v.(string)
		if !ok {
			continue
		}
		b.mu.Lock()
		_, exists := b.active[label]
		b.mu.Unlock()
		if exists {
			continue
		}
		b.clientState(label, "starting", "")
		if err := b.activate(label); err != nil {
			b.clientState(label, "error", err.Error())
		}
	}
}

func (b *broker) activate(label string) error {
	// Keep a failed launch in the selection until the user toggles it off.
	// Selecting an unrelated client should never reopen this one.
	a := &activation{}
	b.mu.Lock()
	b.active[label] = a
	b.mu.Unlock()
	cmd, err := launchCommand(b.root, label)
	if err != nil {
		return err
	}
	key := randomID()
	config, err := register(b.root, label, key)
	if err != nil {
		return err
	}
	b.mu.Lock()
	a.key = key
	a.config = config
	b.mu.Unlock()
	cmd.Dir = b.root
	cmd.Stderr = os.Stderr
	if err = cmd.Start(); err != nil {
		b.mu.Lock()
		a.key = ""
		a.config = nil
		b.mu.Unlock()
		if cleanup := config.restore(); cleanup != nil {
			return fmt.Errorf("%w (cleanup: %v)", err, cleanup)
		}
		return err
	}
	b.clientState(label, "launched", "")
	go func() {
		started := time.Now()
		err := cmd.Wait()
		// GUI launchers often exit successfully after handing the workspace
		// to an existing process. Only MCP initialize marks a live session.
		if err != nil && time.Since(started) < 10*time.Second {
			b.mu.Lock()
			defer b.mu.Unlock()
			if b.active[label] == a {
				b.clientState(label, "error", fmt.Sprintf("could not open %s (%v). Check Godot Output.", label, err))
			}
		}
	}()
	return nil
}
