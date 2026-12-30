package main

import (
	"context"
	"encoding/json"
	"errors"
	"os"
	"os/exec"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"
)

type game struct {
	cmd     *exec.Cmd
	input   *os.File
	done    chan struct{}
	mu      sync.Mutex
	pending map[string]chan M
}
type logBuffer struct {
	mu      sync.Mutex
	entries []M
}

func newLog() *logBuffer { return &logBuffer{} }

var frame = regexp.MustCompile(`(res://[^\n]+?):(\d+)`)

func (l *logBuffer) Write(p []byte) (int, error) {
	l.mu.Lock()
	defer l.mu.Unlock()
	for _, s := range strings.Split(strings.TrimSpace(string(p)), "\n") {
		if s == "" {
			continue
		}
		level := "output"
		if strings.Contains(s, "ERROR:") {
			level = "error"
		} else if strings.Contains(s, "WARNING:") {
			level = "warning"
		}
		m := M{"type": level, "message": s[:min(4096, len(s))]}
		if f := frame.FindStringSubmatch(s); f != nil {
			m["file"] = f[1]
			m["line"], _ = strconv.Atoi(f[2])
			m["type"] = "stack"
		}
		l.entries = append(l.entries, m)
		if len(l.entries) > 512 {
			l.entries = l.entries[1:]
		}
	}
	return len(p), nil
}
func (l *logBuffer) get(a M) M {
	l.mu.Lock()
	defer l.mu.Unlock()
	logs := []M{}
	for _, m := range l.entries {
		if a["errors_only"] != true || m["type"] != "output" {
			logs = append(logs, m)
		}
	}
	return M{"entries": logs[max(0, len(logs)-max(1, num(a, "limit", 100))):]}
}
func (b *broker) startGame(ctx context.Context, a M) (M, error) {
	scene := str(a, "scene")
	if scene != "" && !strings.HasSuffix(scene, ".tscn") && !strings.HasSuffix(scene, ".scn") {
		return nil, errors.New("expected .tscn or .scn")
	}
	if !b.offline {
		if _, e := b.editor(ctx, "check_run", a); e != nil {
			return nil, e
		}
	}
	b.mu.Lock()
	defer b.mu.Unlock()
	if b.game != nil {
		return nil, errors.New("stop current game first")
	}
	args := []string{"--path", b.root, "--script", "res://addons/godot_mcp/runtime.gd"}
	if a["headless"] == true {
		args = append(args, "--headless")
	}
	if scene != "" {
		args = append(args, "--", scene)
	}
	cmd := exec.Command(b.engine, args...)
	cmd.SysProcAttr = &syscall.SysProcAttr{Pdeathsig: syscall.SIGKILL}
	r, w, e := os.Pipe()
	if e != nil {
		return nil, e
	}
	defer r.Close()
	out, reply, e := os.Pipe()
	if e != nil {
		w.Close()
		return nil, e
	}
	defer reply.Close()
	cmd.ExtraFiles = []*os.File{r, reply}
	cmd.Env = append(os.Environ(), "GODOT_MCP_MANAGED=1")
	b.logs.mu.Lock()
	b.logs.entries = nil
	b.logs.mu.Unlock()
	cmd.Stdout = b.logs
	cmd.Stderr = b.logs
	cmd.WaitDelay = time.Second
	if err := cmd.Start(); err != nil {
		w.Close()
		out.Close()
		return nil, err
	}
	g := &game{cmd: cmd, input: w, done: make(chan struct{}), pending: map[string]chan M{}}
	b.game = g
	if !b.offline {
		b.send(M{"event": "game", "playing": true})
	}
	go func() {
		sc := scanner(out)
		for sc.Scan() {
			var m M
			if json.Unmarshal(sc.Bytes(), &m) != nil {
				continue
			}
			g.mu.Lock()
			if ch := g.pending[str(m, "id")]; ch != nil {
				ch <- m
				delete(g.pending, str(m, "id"))
			}
			g.mu.Unlock()
		}
	}()
	go func() {
		cmd.Wait()
		w.Close()
		out.Close()
		b.mu.Lock()
		b.game = nil
		if !b.offline {
			b.send(M{"event": "game", "playing": false})
		}
		b.mu.Unlock()
		close(g.done)
	}()
	return M{"pid": cmd.Process.Pid, "launched": true}, nil
}
func (b *broker) stopGame() {
	b.mu.Lock()
	g := b.game
	b.mu.Unlock()
	if g != nil {
		g.cmd.Process.Kill()
		<-g.done
	}
}
func (b *broker) runtime(ctx context.Context, name string, a M) (M, error) {
	b.mu.Lock()
	g := b.game
	b.mu.Unlock()
	if g == nil {
		return nil, errors.New("no managed game running, check diagnostics")
	}
	id := randomID()
	ch := make(chan M, 1)
	g.mu.Lock()
	g.pending[id] = ch
	g.mu.Unlock()
	defer func() { g.mu.Lock(); delete(g.pending, id); g.mu.Unlock() }()
	msg := encode(M{"id": id, "tool": name, "args": a}) + "\n"
	if len(msg) > 65536 {
		return nil, errors.New("game command exceeds 64 KiB")
	}
	g.input.SetWriteDeadline(time.Now().Add(3 * time.Second))
	if _, err := g.input.WriteString(msg); err != nil {
		return nil, err
	}
	select {
	case <-g.done:
		return nil, errors.New("game exited, check diagnostics")
	case m := <-ch:
		return unwrap(m)
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}
