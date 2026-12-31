package main

import (
	"fmt"
	"os"
)

// Only built-in profiles may specify project configuration paths.
var clientFiles = map[string]string{
	"Codex":       ".codex/config.toml",
	"Claude Code": ".mcp.json",
	"Antigravity": ".agents/mcp_config.json",
	"Cursor":      ".cursor/mcp.json",
	"VS Code":     ".vscode/mcp.json",
}

type activation struct {
	key    string
	config *registration
}

func (b *broker) clientState(label, state, problem string) {
	b.send(M{"event": "registration", "label": label, "state": state, "error": problem})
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
		if _, exists := b.active[label]; exists {
			b.mu.Unlock()
			continue
		}
		// Keep failed registrations selected until explicitly toggled off.
		a := &activation{}
		b.active[label] = a
		b.mu.Unlock()

		key := randomID()
		config, err := register(b.root, label, key)
		if err != nil {
			b.clientState(label, "error", err.Error())
			continue
		}
		b.mu.Lock()
		a.key = key
		a.config = config
		b.mu.Unlock()
		b.clientState(label, "waiting", "")
	}
}
