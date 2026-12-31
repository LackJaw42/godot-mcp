package main

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"strings"
	"time"
)

type tool struct {
	name, description, fields string
	read, offline             bool
}

var catalog = []tool{
	{"get_project_info", "Engine version, project name, renderer, main scene, autoloads and input actions.", "", true, true},
	{"get_editor_state", "Open, active and unsaved scenes, selected nodes, unsaved scripts, import state and scene revision.", "", true, false},
	{"search_project", "Find files, script symbols, references or dependencies. Filter files by extension. Literal case-insensitive search.", "mode:files|references|symbols|dependencies query path extension limit:int offset:int", true, true},
	{"get_class_info", "Inspect the installed ClassDB. Filter members by query.", "class! query inherited:bool limit:int", true, false},
	{"get_scene_tree", "Inspect a bounded subtree of the active editor scene. Paths are relative to its root.", "path depth:int limit:int include_scripts:bool include_properties:bool", true, false},
	{"inspect_node", "Read stored properties, groups, script, signals and connections on an editor node.", "path! properties:strings", true, false},
	{"manage_scene", "Create a saved scene and open it, open an existing scene, save the current scene, or undo/redo its last action. Use res:// paths.", "action!:create|open|save|undo|redo path type name revision", false, false},
	{"apply_scene_changes", "One undoable batch on the active scene. Supply revision from get_editor_state. Use relative node paths and parent. Set properties with values like {position:{type:'Vector2',args:[5,9]},texture:{resource:'res://icon.svg'}}. Instantiate/attach use resource. Connect uses signal,target,method.", "revision! operations!:ops", false, false},
	{"manage_resource", "Create/update .tres, inspect a resource, reimport an asset or change import options. Animation tracks use {path,keys:[{time,value}]}. TileSet atlases use {resource,columns,rows}. AudioBusLayout supports bus/1/name and bus/1/volume_db.", "action!:create|update|inspect|reimport|import_options path! type properties:object tracks:objects atlases:objects", false, false},
	{"project_settings", "Read settings by key or prefix. Set or clear a key. Changes persist to project.godot. Supply expected value to detect conflicts.", "action!:get|list|set|clear key prefix value:any expected:any limit:int", false, false},
	{"input_map", "List, set or erase a persistent action. Events use {key:'Space'}, {mouse:1}, {button:0} or {axis:0,value:1}.", "action!:list|set|erase name events:objects deadzone:number", false, false},
	{"script", "Read, create, replace once, or restore last backup of .gd or .gdshader. Edits require revision from read. Paths start with res://.", "action!:read|create|replace|restore path! revision old text", false, true},
	{"validate_script", "Check GDScript via CLI or compile a .gdshader in a rendered editor and query shader uniforms. See editor diagnostics for compiler messages.", "path!", false, true},
	{"run_game", "Launch main or specific saved scene in a managed debug process. Supports runtime tools. Optional headless for CI.", "scene headless:bool", false, true},
	{"stop_game", "Stop the managed game.", "", false, true},
	{"pause_game", "Pause or resume the managed scene tree.", "paused!:bool", false, true},
	{"get_diagnostics", "Recent editor or game logs, errors, warnings and stack frames.", "source:editor|game errors_only:bool limit:int", true, true},
	{"inspect_runtime", "Read runtime tree, node properties or performance counters. Paths relative to game scene root.", "mode:tree|node|performance path properties:strings depth:int limit:int include_scripts:bool include_properties:bool", true, true},
	{"capture_game", "Capture PNG of running game, optional Control path or [x,y,width,height] crop.", "path rect:numbers width:int", true, true},
	{"editor_view", "Capture editor viewport, focus node or position the 3D editor camera. dimension is 2 or 3.", "action!:capture|focus|camera dimension:int path position:numbers target:numbers width:int", false, false},
	{"send_input", "Send action press/release, key, mouse motion, button or click to the game.", "kind!:press|release|key|move|button|click action key pressed:bool x:number y:number button:int", false, true},
	{"run_test_sequence", "Run steps on game frames. Input steps match send_input. Other kinds: wait (frames), until/assert (path,property,equals,frames timeout), sample (path,property), capture (name,width).", "steps!:steps", false, true},
	{"project_cli", "Run Godot import, a project test script or an existing export preset. Export target under builds/.", "action!:import|test|export path preset debug:bool", false, true},
}

// Build schemas once. The shared schemas are immutable across client sessions.
var schemas = func() map[string]M {
	index := map[string]M{}
	for _, t := range catalog {
		index[t.name] = schema(t.fields)
	}
	return index
}()

func schema(fields string) M {
	p := M{}
	req := []string{}
	for _, part := range strings.Fields(fields) {
		key, t, _ := strings.Cut(part, ":")
		if strings.HasSuffix(key, "!") {
			key = strings.TrimSuffix(key, "!")
			req = append(req, key)
		}
		s := M{}
		switch t {
		case "any":
		case "bool":
			s["type"] = "boolean"
		case "int":
			s["type"] = "integer"
		case "object", "number":
			s["type"] = t
		case "ops", "steps", "objects", "strings", "numbers":
			item := M{"type": "object"}
			if t == "strings" || t == "numbers" {
				item["type"] = strings.TrimSuffix(t, "s")
			}
			if t == "ops" {
				item = schema("op!:add|remove|set|rename|reparent|instantiate|attach|connect|disconnect|group|ungroup|tile|bake|animation path parent name type properties:object resource signal target method cell:numbers atlas:numbers source:int")
			}
			if t == "steps" {
				item = schema("kind!:press|release|key|move|button|click|wait|until|assert|sample|capture action key pressed:bool x:number y:number button:int frames:int path property equals:any name width:int")
			}
			s = M{"type": "array", "items": item, "maxItems": 256}
		default:
			s["type"] = "string"
			if t != "" {
				s["enum"] = strings.Split(t, "|")
			}
		}
		p[key] = s
	}
	return M{"type": "object", "properties": p, "required": req, "additionalProperties": false}
}
func validate(v any, s M) error {
	bad := func() error { return fmt.Errorf("invalid %v: expected %s", v, s["type"]) }
	switch s["type"] {
	case "string":
		t, ok := v.(string)
		if !ok {
			return bad()
		}
		if list, ok := s["enum"].([]string); ok {
			for _, x := range list {
				if t == x {
					return nil
				}
			}
			return fmt.Errorf("expected one of %v", list)
		}
	case "integer", "number":
		f, ok := v.(float64)
		if !ok || s["type"] == "integer" && f != float64(int(f)) {
			return bad()
		}
	case "boolean":
		if _, ok := v.(bool); !ok {
			return bad()
		}
	case "array":
		a, ok := v.([]any)
		if !ok || len(a) > 256 {
			return bad()
		}
		for _, x := range a {
			if e := validate(x, s["items"].(M)); e != nil {
				return e
			}
		}
	case "object":
		m, ok := v.(M)
		if !ok {
			return bad()
		}
		if props, ok := s["properties"].(M); ok {
			for _, key := range s["required"].([]string) {
				if _, ok := m[key]; !ok {
					return fmt.Errorf("missing %s", key)
				}
			}
			for k, x := range m {
				p, ok := props[k].(M)
				if !ok {
					return fmt.Errorf("unknown field %s", k)
				}
				if e := validate(x, p); e != nil {
					return fmt.Errorf("%s: %w", k, e)
				}
			}
		}
	}
	return nil
}

type request struct {
	JSONRPC string
	ID      json.RawMessage
	Method  string
	Params  M
}

func (b *broker) serve(c *session, in io.Reader, out io.Writer) {
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	if !b.offline {
		c.cancel = cancel
		b.mu.Lock()
		// Check again after the transport handshake in case selection changed mid-connect.
		if !b.authorized(c.label, c.key) || b.sessions[c.id] != nil {
			b.mu.Unlock()
			return
		}
		b.sessions[c.id] = c
		b.mu.Unlock()
		b.send(M{"event": "connect", "id": c.id, "label": c.label})
		defer func() {
			b.mu.Lock()
			delete(b.sessions, c.id)
			b.mu.Unlock()
			b.send(M{"event": "disconnect", "id": c.id})
		}()
	}
	// Send status transitions only. No tool arguments or response bodies
	// are needed to keep the dashboard in sync.
	lastError := ""
	report := func(message string) {
		if !b.offline && message != lastError {
			lastError = message
			b.send(M{"event": "client_status", "id": c.id, "message": message})
		}
	}
	enc := json.NewEncoder(out)
	sc := scanner(in)
	for sc.Scan() {
		var r request
		if json.Unmarshal(sc.Bytes(), &r) != nil {
			report("Invalid JSON from client")
			enc.Encode(M{"jsonrpc": "2.0", "id": nil, "error": M{"code": -32700, "message": "invalid JSON"}})
			continue
		}
		if r.ID == nil {
			continue
		}
		resp := M{"jsonrpc": "2.0", "id": r.ID}
		switch r.Method {
		case "initialize":
			version := str(r.Params, "protocolVersion")
			switch version {
			case "2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25":
			default:
				version = "2025-11-25"
			}
			resp["result"] = M{"protocolVersion": version, "capabilities": M{"tools": M{}}, "serverInfo": M{"name": "godot-mcp", "version": "0.6.0"}, "instructions": "Read editor state before edits. Save before launching. Use res:// paths and relative node paths."}
		case "ping":
			resp["result"] = M{}
		case "tools/list":
			list := []M{}
			for _, t := range catalog {
				if !b.offline || t.offline {
					list = append(list, M{"name": t.name, "description": t.description, "inputSchema": schemas[t.name]})
				}
			}
			resp["result"] = M{"tools": list}
		case "tools/call":
			args, _ := r.Params["arguments"].(M)
			if args == nil {
				args = M{}
			}
			call, stop := context.WithTimeout(ctx, 120*time.Second)
			v, e := b.call(call, c, str(r.Params, "name"), args)
			stop()
			if !b.offline {
				b.mu.Lock()
				approved := c.access != "pending"
				b.mu.Unlock()
				if e == nil {
					report("")
				} else if approved {
					report(fmt.Sprintf("%.64s: %.200s", str(r.Params, "name"), e))
				}
			}
			if e != nil {
				resp["result"] = M{"isError": true, "content": []M{{"type": "text", "text": e.Error()}}}
			} else {
				content := []M{}
				if imgs, ok := v["images"].([]any); ok {
					for _, img := range imgs {
						content = append(content, M{"type": "image", "mimeType": "image/png", "data": img})
					}
					delete(v, "images")
				}
				data, _ := json.Marshal(v)
				content = append(content, M{"type": "text", "text": string(data)})
				resp["result"] = M{"content": content, "structuredContent": v}
			}
		default:
			resp["error"] = M{"code": -32601, "message": "method not found"}
		}
		if enc.Encode(resp) != nil {
			return
		}
		if !b.offline && r.Method == "initialize" {
			info, _ := r.Params["clientInfo"].(M)
			b.mu.Lock()
			if !c.initialized && ctx.Err() == nil && b.authorized(c.label, c.key) {
				c.access = "edit"
				c.initialized = true
			}
			access := c.access
			b.mu.Unlock()
			b.send(M{"event": "initialized", "id": c.id, "access": access, "name": fmt.Sprintf("%.64s", str(info, "name")), "version": fmt.Sprintf("%.32s", str(info, "version"))})
			report("")
		}
	}
}
func (b *broker) call(ctx context.Context, c *session, name string, a M) (M, error) {
	for _, t := range catalog {
		if t.name != name || b.offline && !t.offline {
			continue
		}
		if err := validate(a, schemas[t.name]); err != nil {
			return nil, err
		}
		action := str(a, "action")
		read := t.read || name == "script" && action == "read" || name == "project_settings" && (action == "get" || action == "list") || name == "input_map" && action == "list" || name == "editor_view" && action == "capture" || name == "manage_resource" && action == "inspect"
		if !read && name != "stop_game" {
			b.mutation.Lock()
			defer b.mutation.Unlock()
		}
		b.mu.Lock()
		access := c.access
		b.mu.Unlock()
		if access != "edit" && !(read && access == "read") {
			return nil, fmt.Errorf("access %s: grant permission in Godot MCP panel", access)
		}
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		if err := paths(a); err != nil {
			return nil, err
		}
		switch name {
		case "search_project":
			return search(a)
		case "script":
			return b.script(ctx, a)
		case "validate_script", "project_cli":
			if name == "validate_script" && strings.HasSuffix(str(a, "path"), ".gdshader") {
				if _, e := local(str(a, "path")); e != nil {
					return nil, e
				}
				return b.editor(ctx, "validate_shader", a)
			}
			return b.cli(ctx, name, a)
		case "get_project_info":
			if b.offline {
				return b.info()
			}
		case "run_game":
			return b.startGame(ctx, a)
		case "stop_game":
			b.stopGame()
			return M{"stopped": true}, nil
		case "get_diagnostics":
			if str(a, "source") != "editor" {
				return b.logs.get(a), nil
			}
		case "pause_game", "send_input", "run_test_sequence", "capture_game", "inspect_runtime":
			return b.runtime(ctx, name, a)
		}
		return b.editor(ctx, name, a)
	}
	return nil, fmt.Errorf("unknown tool: %s", name)
}
