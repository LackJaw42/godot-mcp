// The editor owns the broker. Each MCP host launches a small stdio relay.
// All rendezvous data lives in a private, per-project directory outside res://.
package main

import (
	"bufio"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"syscall"
	"time"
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
	base, err := os.UserCacheDir()
	check(err)
	dir := filepath.Join(base, fmt.Sprintf("godot-mcp-%x", sha256.Sum256([]byte(root))))
	check(os.MkdirAll(dir, 0700))
	st, err := os.Lstat(dir)
	check(err)
	if !st.IsDir() || st.Mode().Perm()&0077 != 0 || st.Sys().(*syscall.Stat_t).Uid != uint32(os.Getuid()) {
		check(errors.New("unsafe IPC directory"))
	}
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
func fifo(path string, flags int) (*os.File, error) {
	f, err := os.OpenFile(path, flags|syscall.O_NONBLOCK|syscall.O_NOFOLLOW, 0)
	if err != nil {
		return nil, err
	}
	if s, e := f.Stat(); e != nil || s.Mode()&os.ModeNamedPipe == 0 {
		f.Close()
		return nil, errors.New("invalid pipe")
	}
	return f, nil
}
func relay(dir, label string) error {
	if !labelPattern.MatchString(label) {
		return errors.New("invalid client label")
	}
	reg, err := fifo(filepath.Join(dir, "listen"), os.O_WRONLY)
	if err != nil {
		return errors.New("start the MCP server in Godot first")
	}
	defer reg.Close()
	id := randomID()
	path := filepath.Join(dir, id)
	for _, s := range []string{".in", ".out"} {
		if err = syscall.Mkfifo(path+s, 0600); err != nil {
			return err
		}
		defer os.Remove(path + s)
	}
	// Keep the read end available until the broker acknowledges both opens.
	out, err := fifo(path+".out", os.O_RDONLY)
	if err != nil {
		return err
	}
	defer out.Close()
	guard, err := fifo(path+".out", os.O_WRONLY)
	if err != nil {
		return err
	}
	defer guard.Close()
	if _, err = fmt.Fprintln(reg, id, os.Getenv("GODOT_MCP_ACTIVATION"), label); err != nil {
		return err
	}
	out.SetReadDeadline(time.Now().Add(5 * time.Second))
	var ack [1]byte
	if _, err = io.ReadFull(out, ack[:]); err != nil {
		return err
	}
	if ack[0] != 1 {
		return fmt.Errorf("select %q and start it from the Godot MCP dashboard", label)
	}
	in, err := fifo(path+".in", os.O_WRONLY)
	if err != nil {
		return err
	}
	defer in.Close()
	guard.Close()
	out.SetReadDeadline(time.Time{})
	if _, err = in.Write([]byte{1}); err != nil {
		return err
	}
	go func() { io.Copy(in, os.Stdin); in.Close() }()
	_, err = io.Copy(os.Stdout, out)
	return err
}

type session struct {
	id, label, access, key string
	in, out                *os.File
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
	c.out.Close()
}

func (b *broker) send(m M) {
	b.write.Lock()
	defer b.write.Unlock()
	json.NewEncoder(os.Stdout).Encode(m)
}
func (b *broker) start(dir string) error {
	lock, err := os.OpenFile(filepath.Join(dir, "lock"), os.O_CREATE|os.O_RDWR, 0600)
	if err != nil {
		return err
	}
	defer lock.Close()
	if syscall.Flock(int(lock.Fd()), syscall.LOCK_EX|syscall.LOCK_NB) != nil {
		return errors.New("server already running")
	}
	p := filepath.Join(dir, "listen")
	os.Remove(p)
	if err = syscall.Mkfifo(p, 0600); err != nil {
		return err
	}
	defer os.Remove(p)
	f, err := fifo(p, os.O_RDWR)
	if err != nil {
		return err
	}
	defer f.Close()

	go func() {
		s := scanner(f)
		for s.Scan() {
			id, rest, _ := strings.Cut(s.Text(), " ")
			key, name, _ := strings.Cut(rest, " ")
			if _, e := hex.DecodeString(id); len(id) == 24 && e == nil && labelPattern.MatchString(name) {
				go b.accept(dir, id, name, key)
			}
		}
		if err := s.Err(); err != nil && !errors.Is(err, os.ErrClosed) {
			b.send(M{"event": "server_error", "message": err.Error()})
		}
	}()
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
func (b *broker) accept(dir, id, label, key string) {
	path := filepath.Join(dir, id)
	in, err := fifo(path+".in", os.O_RDONLY)
	if err != nil {
		return
	}
	defer in.Close()
	guard, err := fifo(path+".in", os.O_WRONLY)
	if err != nil {
		return
	}
	defer guard.Close()
	out, err := fifo(path+".out", os.O_WRONLY)
	if err != nil {
		return
	}
	defer out.Close()
	b.mu.Lock()
	allowed := b.authorized(label, key)
	b.mu.Unlock()
	if !allowed {
		out.Write([]byte{0})
		return
	}
	if _, err = out.Write([]byte{1}); err != nil {
		return
	}
	in.SetReadDeadline(time.Now().Add(5 * time.Second))
	var ack [1]byte
	if _, err = io.ReadFull(in, ack[:]); err != nil {
		return
	}
	in.SetReadDeadline(time.Time{})
	guard.Close()
	os.Remove(path + ".in")
	os.Remove(path + ".out")
	c := &session{id: id, label: label, key: key, access: "pending", in: in, out: out}
	b.serve(c, in, out)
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
