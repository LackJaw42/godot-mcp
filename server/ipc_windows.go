package main

import (
	"bufio"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"os/exec"
	"strings"
	"syscall"
	"time"

	"github.com/Microsoft/go-winio"
	"golang.org/x/sys/windows"
)

const serverBinary = "godot-mcp.exe"

// os.Pipe handles are inheritable on Windows. Restrict inheritance to the
// game's two endpoints, keeping stdout and stderr free for diagnostics.
func configureGame(cmd *exec.Cmd, input, output *os.File) {
	cmd.SysProcAttr = &syscall.SysProcAttr{AdditionalInheritedHandles: []syscall.Handle{syscall.Handle(input.Fd()), syscall.Handle(output.Fd())}}
	cmd.Env = append(cmd.Env, fmt.Sprintf("GODOT_MCP_INPUT=%d", input.Fd()), fmt.Sprintf("GODOT_MCP_OUTPUT=%d", output.Fd()))
}

func endpoint(root string) (string, error) {
	user, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return "", err
	}
	return `\\.\pipe\godot-mcp-` + hash([]byte(user.User.Sid.String()+"\x00"+strings.ToLower(root))), nil
}

func (b *broker) start(name string) error {
	user, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return err
	}
	// The first pipe instance is exclusive. Reject remote clients and grant
	// access only to this Windows user, including for additional instances.
	listener, err := winio.ListenPipe(name, &winio.PipeConfig{
		SecurityDescriptor: "D:P(A;;GA;;;" + user.User.Sid.String() + ")",
		MessageMode:        true, InputBufferSize: 65536, OutputBufferSize: 65536,
	})
	if err != nil {
		return err
	}
	defer listener.Close()
	go func() {
		for {
			c, err := listener.Accept()
			if err != nil {
				if !errors.Is(err, winio.ErrPipeListenerClosed) {
					b.send(M{"event": "server_error", "message": err.Error()})
				}
				return
			}
			go b.accept(c)
		}
	}()
	return b.control()
}

func (b *broker) accept(conn net.Conn) {
	defer conn.Close()
	conn.SetDeadline(time.Now().Add(5 * time.Second))
	if _, err := conn.Write([]byte{1}); err != nil {
		return
	}
	reader := bufio.NewReaderSize(conn, 128)
	line, err := reader.ReadSlice('\n')
	if err != nil {
		return
	}
	key, label, _ := strings.Cut(string(line[:len(line)-1]), " ")
	b.mu.Lock()
	allowed := labelPattern.MatchString(label) && b.authorized(label, key)
	b.mu.Unlock()
	if !allowed {
		conn.Write([]byte{0})
		return
	}
	if _, err := conn.Write([]byte{1}); err != nil {
		return
	}
	conn.SetDeadline(time.Time{})
	b.serve(&session{id: randomID(), label: label, key: key, access: "pending", in: conn}, reader, conn)
}

// Wait for a live server instance before sending the activation. Wine can
// expose the listener's reserved first instance before Accept is ready.
func connect(name string) (net.Conn, error) {
	timeout := 3 * time.Second
	for attempt := 0; attempt < 2; attempt++ {
		conn, err := winio.DialPipe(name, &timeout)
		if err != nil {
			return nil, err
		}
		conn.SetReadDeadline(time.Now().Add(time.Second))
		var ready [1]byte
		_, err = io.ReadFull(conn, ready[:])
		if err == nil && ready[0] == 1 {
			return conn, nil
		}
		defer conn.Close()
		if !errors.Is(err, winio.ErrTimeout) {
			return nil, errors.New("invalid broker greeting")
		}
	}
	return nil, winio.ErrTimeout
}

func relay(name, label string) error {
	key := os.Getenv("GODOT_MCP_ACTIVATION")
	if !labelPattern.MatchString(label) || !activationPattern.MatchString(key) {
		return fmt.Errorf("select %q and start it from the Godot MCP dashboard", label)
	}
	timeout := 5 * time.Second
	conn, err := connect(name)
	if err != nil {
		return fmt.Errorf("start the MCP server in Godot first: %w", err)
	}
	defer conn.Close()
	conn.SetDeadline(time.Now().Add(timeout))
	if _, err = fmt.Fprintln(conn, key, label); err != nil {
		return err
	}
	var ack [1]byte
	if _, err = io.ReadFull(conn, ack[:]); err != nil {
		return err
	}
	if ack[0] != 1 {
		return fmt.Errorf("select %q and start it from the Godot MCP dashboard", label)
	}
	conn.SetDeadline(time.Time{})
	go func() {
		io.Copy(conn, os.Stdin)
		// Message-mode pipes support half-close so the last reply can drain.
		if writer, ok := conn.(interface{ CloseWrite() error }); ok {
			writer.CloseWrite()
		} else {
			conn.Close()
		}
	}()
	_, err = io.Copy(os.Stdout, conn)
	return err
}
