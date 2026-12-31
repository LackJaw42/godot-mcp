package main

import (
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"time"
)

const serverBinary = "godot-mcp"

func configureGame(cmd *exec.Cmd, input, output *os.File) {
	cmd.SysProcAttr = &syscall.SysProcAttr{Pdeathsig: syscall.SIGKILL}
	cmd.ExtraFiles = []*os.File{input, output}
}

func endpoint(root string) (string, error) {
	base, err := os.UserCacheDir()
	if err != nil {
		return "", err
	}
	dir := filepath.Join(base, "godot-mcp-"+hash([]byte(root)))
	if err := os.MkdirAll(dir, 0700); err != nil {
		return "", err
	}
	st, err := os.Lstat(dir)
	if err != nil {
		return "", err
	}
	if !st.IsDir() || st.Mode().Perm()&0077 != 0 || st.Sys().(*syscall.Stat_t).Uid != uint32(os.Getuid()) {
		return "", errors.New("unsafe IPC directory")
	}
	return dir, nil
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
	return b.control()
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
