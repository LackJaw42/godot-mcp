// The editor owns the broker. Each MCP host launches a small stdio relay.
// The platform transport isolates broker connections by user and project.
package main

import (
	"bufio"
	"context"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"sync"
)

type M = map[string]any

const maxMessage = 32 << 20

func scanner(r io.Reader) *bufio.Scanner {
	s := bufio.NewScanner(r)
	s.Buffer(make([]byte, 4096), maxMessage)
	return s
}
func main() {
	project := flag.String("project", ".", "Godot project directory")
	mode := flag.String("mode", "client", "client, editor, or offline")
	label := flag.String("client", "Generic", "editor session label")
	engine := flag.String("godot", "godot", "Godot executable")
	flag.Parse()
	root, err := filepath.Abs(*project)
	check(err)
	root, err = filepath.EvalSymlinks(root)
	check(err)
	check(os.Chdir(root))
	_, err = os.Stat("project.godot")
	check(err)
	b := &broker{engine: *engine, root: root, sessions: map[string]*session{}, pending: map[string]chan M{}, logs: newLog()}
	if *mode == "offline" {
		b.offline = true
		b.serve(&session{label: "offline", access: "edit"}, os.Stdin, os.Stdout)
		b.stopGame()
		return
	}
	dir, err := endpoint(root)
	check(err)
	switch *mode {
	case "client":
		check(relay(dir, *label))
	case "editor":
		if err := b.start(dir); err != nil {
			b.send(M{"event": "server_error", "message": err.Error()})
			check(err)
		}
	default:
		check(errors.New("unknown mode"))
	}
}
func check(err error) {
	if err != nil {
		fmt.Fprintln(os.Stderr, "godot-mcp:", err)
		os.Exit(1)
	}
}

var labelPattern = regexp.MustCompile(`^[a-zA-Z0-9 ._-]{1,48}$`)

func randomID() string {
	var id [12]byte
	_, err := rand.Read(id[:])
	check(err)
	return hex.EncodeToString(id[:])
}

type session struct {
	id, label, access, key string
	in, out                io.Closer
	cancel                 context.CancelFunc
	initialized            bool
}
type broker struct {
	engine, root        string
	offline             bool
	mu, write, mutation sync.Mutex
	sessions            map[string]*session
	active              map[string]*activation
	pending             map[string]chan M
	game                *game
	logs                *logBuffer
}

// A self-reported profile label alone never authorizes a relay.
func (b *broker) authorized(label, key string) bool {
	a := b.active[label]
	return a != nil && key != "" && key == a.key
}

func (c *session) disconnect() {
	c.access = "pending"
	c.cancel()
	c.in.Close()
	if c.out != nil {
		c.out.Close()
	}
}

func (b *broker) send(m M) {
	b.write.Lock()
	defer b.write.Unlock()
	json.NewEncoder(os.Stdout).Encode(m)
}
func (b *broker) control() error {
	b.send(M{"event": "ready"})
	defer b.stopGame()
	defer b.selectProfiles(nil)
	sc := scanner(os.Stdin)
	for sc.Scan() {
		var msg M
		if json.Unmarshal(sc.Bytes(), &msg) != nil {
			continue
		}
		if msg["control"] == "stop_game" {
			go b.stopGame()
			continue
		}
		if msg["control"] == "select" {
			labels, _ := msg["clients"].([]any)
			b.selectProfiles(labels)
			b.send(M{"event": "selection", "clients": labels})
			continue
		}
		id := str(msg, "id")
		b.mu.Lock()
		if c := b.sessions[id]; c != nil {
			switch str(msg, "access") {
			case "read", "edit", "pending":
				if b.authorized(c.label, c.key) && c.initialized {
					c.access = str(msg, "access")
					b.send(M{"event": "access", "id": id, "access": c.access})
				}
			case "disconnect":
				c.disconnect()
			}
		} else if ch := b.pending[id]; ch != nil {
			delete(b.pending, id)
			ch <- msg
		}
		b.mu.Unlock()
	}
	return sc.Err()
}
func (b *broker) editor(ctx context.Context, name string, args M) (M, error) {
	if b.offline {
		return nil, errors.New("editor required")
	}
	id := randomID()
	ch := make(chan M, 1)
	b.mu.Lock()
	b.pending[id] = ch
	b.mu.Unlock()
	defer func() { b.mu.Lock(); delete(b.pending, id); b.mu.Unlock() }()
	b.send(M{"id": id, "tool": name, "args": args})
	select {
	case m := <-ch:
		return unwrap(m)
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}
func unwrap(m M) (M, error) {
	if e := str(m, "error"); e != "" {
		return nil, errors.New(e)
	}
	v, _ := m["result"].(M)
	if v == nil {
		return nil, errors.New("missing bridge result")
	}
	return v, nil
}
func str(m M, k string) string { v, _ := m[k].(string); return v }
func num(m M, k string, d int) int {
	v, ok := m[k].(float64)
	if !ok {
		return d
	}
	return int(v)
}
