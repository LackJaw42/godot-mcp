package main

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
)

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
