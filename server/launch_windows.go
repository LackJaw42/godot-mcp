package main

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"

	"golang.org/x/sys/windows"
)

// Prefer native launchers, but also support npm and editor .cmd shims.
func launchCommand(root, label string) (*exec.Cmd, error) {
	spec, ok := launchers[label]
	if !ok {
		return nil, fmt.Errorf("unsupported client %q", label)
	}
	var path string
	for _, suffix := range []string{".exe", ".cmd", ".bat"} {
		candidate, err := exec.LookPath(spec.binary + suffix)
		if err == nil && filepath.IsAbs(candidate) {
			path = candidate
			break
		}
	}
	if path == "" {
		return nil, fmt.Errorf("could not find %s on PATH", spec.binary)
	}
	if !spec.terminal && strings.EqualFold(filepath.Ext(path), ".exe") {
		return exec.Command(path, "--new-window", root), nil
	}
	// The project is the working directory. Never put user-supplied project
	// paths into a command string. Disable AutoRun and delayed expansion.
	shell := filepath.Join(os.Getenv("SystemRoot"), "System32", "cmd.exe")
	cmd := exec.Command(shell)
	cmd.Env = append(os.Environ(), "GODOT_MCP_LAUNCHER="+path)
	args := " --new-window ."
	attr := &syscall.SysProcAttr{HideWindow: true}
	if spec.terminal {
		args = " <CONIN$ >CONOUT$ 2>&1"
		attr = &syscall.SysProcAttr{CreationFlags: windows.CREATE_NEW_CONSOLE}
	}
	attr.CmdLine = `cmd.exe /d /v:off /s /c ""%GODOT_MCP_LAUNCHER%"` + args + `"`
	cmd.SysProcAttr = attr
	return cmd, nil
}
