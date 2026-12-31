package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"strings"
)

// The broker owns the selected project entries only for the current run.
// On shutdown restore the exact original file, unless it was edited meanwhile.
type registration struct {
	path                string
	original, installed []byte
	created             bool
}

func (r *registration) restore() error {
	current, err := readConfig(r.path)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return err
	}
	if !bytes.Equal(current, r.installed) {
		return fmt.Errorf("%s changed, leaving it untouched", r.path)
	}
	if r.created {
		return os.Remove(r.path)
	}
	return atomicWrite(r.path, r.original)
}

func readConfig(path string) ([]byte, error) {
	for _, p := range []string{filepath.Dir(path), path} {
		st, err := os.Lstat(p)
		if err != nil {
			return nil, err
		}
		if st.Mode()&os.ModeSymlink != 0 || (p == path && (!st.Mode().IsRegular() || st.Size() > 2<<20)) {
			return nil, errors.New("expected a local configuration file under 2 MiB")
		}
	}
	return os.ReadFile(path)
}

func register(root, label, key string) (*registration, error) {
	spec, ok := launchers[label]
	if !ok {
		return nil, errors.New("unsupported client")
	}
	path := filepath.Join(root, spec.file)
	data, err := readConfig(path)
	missing := os.IsNotExist(err)
	if err != nil && !missing {
		return nil, err
	}
	command := filepath.Join(root, "addons/godot_mcp/bin", serverBinary)
	args := []string{"--project", root, "--client", label}
	r := &registration{path: path, original: data, created: missing}
	if label == "Codex" {
		r.installed, err = codexConfig(data, command, args, key)
	} else {
		section := "mcpServers"
		if label == "VS Code" {
			section = "servers"
		}
		if missing {
			data = []byte("{}")
		}
		r.installed, err = jsonConfig(data, section, command, args, key)
	}
	if err != nil {
		return nil, err
	}
	if err = os.MkdirAll(filepath.Dir(path), 0700); err != nil {
		return nil, err
	}
	current, err := readConfig(path)
	if missing {
		if !os.IsNotExist(err) {
			return nil, errors.New("configuration changed, retry")
		}
	} else if err != nil || !bytes.Equal(current, data) {
		return nil, errors.New("configuration changed, retry")
	}
	if err = atomicWrite(path, r.installed); err != nil {
		return nil, err
	}
	return r, nil
}

var activationPattern = regexp.MustCompile("^[a-f0-9]{24}$")
var conflict = errors.New("a different godot entry exists, left unchanged")

func codexConfig(data []byte, command string, args []string, key string) ([]byte, error) {
	cmd, _ := json.Marshal(command)
	argv, _ := json.Marshal(args)
	block := fmt.Sprintf("\n# Godot MCP (managed)\n[mcp_servers.godot]\ncommand = %s\nargs = %s\n", cmd, argv)
	text := string(data)
	// Upgrade v0.2 entries and replace a stale activation after an interrupted run.
	if before, after, ok := strings.Cut(text, block); ok {
		if line, rest, ok := strings.Cut(after, "\n"); ok && strings.HasPrefix(line, "env = { GODOT_MCP_ACTIVATION = \"") {
			value := strings.TrimSuffix(strings.TrimPrefix(line, "env = { GODOT_MCP_ACTIVATION = \""), "\" }")
			if !activationPattern.MatchString(value) {
				return nil, conflict
			}
			after = rest
		}
		for _, line := range strings.Split(after, "\n") {
			line = strings.TrimSpace(line)
			if line == "" || strings.HasPrefix(line, "#") {
				continue
			}
			if !strings.HasPrefix(line, "[") || strings.HasPrefix(line, "[mcp_servers.godot.") {
				return nil, conflict
			}
			break
		}
		text = before + after
	}
	clean := strings.NewReplacer(" ", "", "\t", "", "'", "", "\"", "")
	for _, line := range strings.Split(text, "\n") {
		normalized := clean.Replace(line)
		if strings.Contains(normalized, "mcp_servers.godot") || strings.HasPrefix(normalized, "mcp_servers=") || strings.HasPrefix(normalized, "godot=") {
			return nil, conflict
		}
	}
	return []byte(text + block + fmt.Sprintf("env = { GODOT_MCP_ACTIVATION = %q }\n", key)), nil
}

// Preserve large integers and reject duplicate keys before merging JSON.
func objectFields(data []byte) (map[string]json.RawMessage, error) {
	dec := json.NewDecoder(bytes.NewReader(data))
	token, err := dec.Token()
	if err != nil || token != json.Delim('{') || !json.Valid(data) {
		return nil, errors.New("expected a JSON object without comments or trailing commas")
	}
	fields := map[string]json.RawMessage{}
	for dec.More() {
		name, err := dec.Token()
		if err != nil {
			return nil, err
		}
		k := name.(string)
		if _, exists := fields[k]; exists {
			return nil, errors.New("duplicate key in client configuration")
		}
		var v json.RawMessage
		if err = dec.Decode(&v); err != nil {
			return nil, err
		}
		fields[k] = v
	}
	return fields, nil
}

func jsonConfig(data []byte, section, command string, args []string, key string) ([]byte, error) {
	doc, err := objectFields(data)
	if err != nil {
		return nil, err
	}
	servers := map[string]json.RawMessage{}
	if v, exists := doc[section]; exists {
		servers, err = objectFields(v)
		if err != nil {
			return nil, err
		}
	}
	entry := M{"command": command, "args": args}
	if section == "servers" {
		entry["type"] = "stdio"
	}
	if raw, ok := servers["godot"]; ok {
		current, err := objectFields(raw)
		if err != nil {
			return nil, err
		}
		if env, ok := current["env"]; ok {
			var values map[string]string
			if json.Unmarshal(env, &values) != nil || len(values) != 1 || !activationPattern.MatchString(values["GODOT_MCP_ACTIVATION"]) {
				return nil, conflict
			}
			delete(current, "env")
		}
		normalized, _ := json.Marshal(current)
		desired, _ := json.Marshal(entry)
		if !bytes.Equal(normalized, desired) {
			return nil, conflict
		}
	}
	entry["env"] = M{"GODOT_MCP_ACTIVATION": key}
	servers["godot"], err = json.Marshal(entry)
	if err != nil {
		return nil, err
	}
	doc[section], err = json.Marshal(servers)
	if err != nil {
		return nil, err
	}
	next, err := json.MarshalIndent(doc, "", "  ")
	return append(next, '\n'), err
}
