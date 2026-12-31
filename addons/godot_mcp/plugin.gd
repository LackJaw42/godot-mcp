@tool
extends EditorPlugin

# Godot's plugin lifecycle, logger callbacks and UI live here. All editor
# commands, process I/O and scene operations are implemented in the extension.
const DIR := "res://addons/godot_mcp/"
var EXE := DIR + "bin/godot-mcp" + (".exe" if OS.get_name() == "Windows" else "")

class OutputLog extends Logger:
	var entries: Array = []
	var lock := Mutex.new()

	func record(entry: Dictionary) -> void:
		lock.lock()
		entries.push_back(entry)
		if entries.size() > 512:
			entries.pop_front()
		lock.unlock()

	func _log_message(message: String, error: bool) -> void:
		record({"type": "error" if error else "output", "message": message.left(4096)})

	func _log_error(function: String, file: String, line: int, code: String, rationale: String, _notify: bool, error_type: int, traces: Array[ScriptBacktrace]) -> void:
		var frames := []
		for trace in traces:
			for i in mini(32, trace.get_frame_count()):
				frames.append({"file":trace.get_frame_file(i), "line":trace.get_frame_line(i), "function":trace.get_frame_function(i)})
		record({"type": ["error","warning","script","shader"][error_type], "file":file, "line":line, "function":function, "message":code, "detail":rationale, "stack":frames})

	func query(args: Dictionary) -> Dictionary:
		lock.lock()
		var copy := entries.duplicate()
		lock.unlock()
		if args.get("errors_only", false):
			copy = copy.filter(func(item): return item.type != "output")
		return {"entries":copy.slice(-clampi(args.get("limit", 100), 1, 512))}

class ExcludeMCP extends EditorExportPlugin:
	func _get_name() -> String:
		return "ExcludeGodotMCP"

	func _export_file(path: String, _type: String, _features: PackedStringArray) -> void:
		if path.begins_with("res://addons/godot_mcp/"):
			skip()

const ACCESS := ["pending", "read", "edit"]
const SUCCESS := "success_color"
const ERROR := "error_color"
const WAIT := "warning_color"
const IDLE := "font_disabled_color"

var exclude := ExcludeMCP.new()
var logger := OutputLog.new()
var bridge: Object
var panel: VBoxContainer
var status: Label
var summary: Label
var toggle: Button
var stop_game: Button
var clients: VBoxContainer
var empty: Label
var notice: Label
var profiles := {}
var sessions := {}
var running := false
var ready_for_clients := false
var deadline := 0
var scale_factor := 1.0

func _button(parent: Control, title: String, callback: Callable) -> Button:
	var button := Button.new()
	button.text = title
	button.pressed.connect(callback)
	parent.add_child(button)
	return button

func _label(parent: Control, text: String, expand := false) -> Label:
	var label := Label.new()
	label.text = text
	if expand:
		label.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		label.clip_text = true
	parent.add_child(label)
	return label

func _row(parent: Control) -> HBoxContainer:
	var row := HBoxContainer.new()
	row.add_theme_constant_override("separation", roundi(10 * scale_factor))
	parent.add_child(row)
	return row

func _color(tone: String) -> Color:
	var theme := EditorInterface.get_editor_theme()
	if tone == IDLE:
		var color := panel.get_theme_color("font_color", "Label")
		color.a = 0.7
		return color
	return theme.get_color(tone, "Editor")

func _badge(label: Label, text: String, tone: String, detail := "") -> void:
	var color := _color(tone)
	var box := StyleBoxFlat.new()
	box.bg_color = Color(color, 0.11)
	box.set_corner_radius_all(roundi(5 * scale_factor))
	box.content_margin_left = 8 * scale_factor
	box.content_margin_right = 8 * scale_factor
	box.content_margin_top = 3 * scale_factor
	box.content_margin_bottom = 3 * scale_factor
	label.add_theme_stylebox_override("normal", box)
	label.add_theme_color_override("font_color", color)
	label.text = text
	label.tooltip_text = detail
	label.mouse_filter = Control.MOUSE_FILTER_PASS

func _message(text: String, tone: String) -> void:
	notice.add_theme_color_override("font_color", _color(tone))
	notice.text = text
	notice.tooltip_text = text
	notice.visible = not text.is_empty()

func _column(split: HSplitContainer, heading: String) -> VBoxContainer:
	var column := VBoxContainer.new()
	column.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	split.add_child(column)
	var title := _label(column, heading)
	title.add_theme_font_override("font", EditorInterface.get_editor_theme().get_font("bold", "EditorFonts"))
	column.add_child(HSeparator.new())
	var scroll := ScrollContainer.new()
	scroll.size_flags_vertical = Control.SIZE_EXPAND_FILL
	column.add_child(scroll)
	var rows := VBoxContainer.new()
	rows.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	scroll.add_child(rows)
	return rows

func _enter_tree() -> void:
	add_export_plugin(exclude)
	set_process(false)
	scale_factor = EditorInterface.get_editor_scale()
	panel = VBoxContainer.new()
	panel.name = "GodotMCP"
	panel.custom_minimum_size.y = 308 * scale_factor
	panel.add_theme_constant_override("separation", roundi(7 * scale_factor))
	add_control_to_bottom_panel(panel, "Godot MCP")
	var header := _row(panel)
	_label(header, "MCP server")
	status = _label(header, "")
	_badge(status, "Stopped", IDLE)
	summary = _label(header, "", true)
	stop_game = _button(header, "Stop game", func(): _send({"control":"stop_game"}))
	stop_game.hide()
	toggle = _button(header, "Start server", _toggle)
	notice = _label(panel, "")
	notice.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	notice.hide()

	var split := HSplitContainer.new()
	split.size_flags_vertical = Control.SIZE_EXPAND_FILL
	panel.add_child(split)
	var choices := _column(split, "AI clients")
	clients = _column(split, "Live sessions")
	empty = _label(clients, "")
	empty.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	empty.add_theme_color_override("font_color", _color(IDLE))
	var settings := EditorInterface.get_editor_settings()
	var selected: Array = settings.get_project_metadata("godot_mcp", "selected_clients", [])
	var presets = JSON.parse_string(FileAccess.get_file_as_string(DIR + "profiles.json"))
	if not presets is Array:
		_stop("Could not load profiles.json.")
		toggle.disabled = true
		return
	var allowed := RegEx.create_from_string("^[a-zA-Z0-9 ._-]{1,48}$")
	for profile in presets:
		if not profile is Dictionary or not profile.get("name") is String or not allowed.search(profile.name) or profiles.has(profile.name):
			_stop("Invalid or duplicate client profile in profiles.json.")
			toggle.disabled = true
			return
		var title: String = profile.name
		var row := _row(choices)
		var check := CheckBox.new()
		check.text = title
		check.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		check.button_pressed = selected.has(title)
		check.tooltip_text = "Start this client with edit access. Unchecking disconnects it without closing its window."
		check.toggled.connect(_selection_changed)
		row.add_child(check)
		var badge := _label(row, "")
		profiles[title] = {"check":check, "badge":badge, "error":"", "state":"", "since":0}
	var trust := _label(panel, "Starting opens selected clients with edit and run access. Unchecking a client disconnects it.")
	trust.add_theme_color_override("font_color", _color(IDLE))
	trust.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_refresh()
	if not Engine.has_singleton("GodotMCPService"):
		_stop("Native extension unavailable. Check the build for your OS and restart Godot.")
		toggle.disabled = true
		return
	bridge = Engine.get_singleton("GodotMCPService")
	_refresh()

func _selected() -> Array:
	return profiles.keys().filter(func(title): return profiles[title].check.button_pressed)

func _selection_changed(_enabled: bool) -> void:
	var chosen := _selected()
	EditorInterface.get_editor_settings().set_project_metadata("godot_mcp", "selected_clients", chosen)
	for title in profiles:
		if not chosen.has(title):
			profiles[title].error = ""
			profiles[title].state = ""
	if running:
		_send({"control":"select", "clients":chosen})
	_refresh()

func _refresh() -> void:
	var connected := 0
	var pending := 0
	var counts := {}
	for title in profiles:
		counts[title] = {"connected":0, "pending":0, "starting":0, "error":profiles[title].error}
	for session in sessions.values():
		var group: Dictionary = counts[session.label]
		if not session.initialized:
			group.starting += 1
		elif session.access == "pending":
			group.pending += 1
			pending += 1
		else:
			group.connected += 1
			connected += 1
		if session.error:
			group.error = session.error
			_badge(session.badge, "Error", ERROR, session.error)
		elif not session.initialized:
			_badge(session.badge, "Connecting", WAIT)
		elif session.access == "pending":
			_badge(session.badge, "Paused", WAIT)
		else:
			_badge(session.badge, "Connected", SUCCESS)
	for title in profiles:
		var item: Dictionary = profiles[title]
		var tally: Dictionary = counts[title]
		if not item.check.button_pressed:
			_badge(item.badge, "Off", IDLE)
		elif tally.error:
			_badge(item.badge, "Error", ERROR, tally.error)
		elif tally.connected:
			_badge(item.badge, "Connected", SUCCESS)
		elif tally.pending:
			_badge(item.badge, "Paused", WAIT)
		elif tally.starting:
			_badge(item.badge, "Connecting", WAIT)
		elif item.state == "disconnected":
			_badge(item.badge, "Disconnected", IDLE)
		elif item.state == "timeout":
			_badge(item.badge, "No connection", WAIT, "Check the client for sign-in, trust, or MCP prompts.")
		elif running:
			_badge(item.badge, "Starting", WAIT)
		else:
			_badge(item.badge, "Selected", IDLE)
	var total := _selected().size()
	toggle.disabled = not running and (total == 0 or bridge == null)
	summary.text = "%d selected   ·   %d connected   ·   %d paused" % [total, connected, pending]
	empty.visible = sessions.is_empty()
	if total == 0:
		empty.text = "Select the AI clients you want to use. All others stay off."
	elif not ready_for_clients:
		empty.text = "Start the server to configure and open the selected clients in this project."
	else:
		empty.text = "Connecting to selected clients. Complete any sign-in or trust prompts in their windows."
	var problems := PackedStringArray()
	var tone := WAIT
	for title in profiles:
		var item: Dictionary = profiles[title]
		if item.error:
			tone = ERROR
			problems.append("%s — %s" % [title, item.error])
		elif item.state == "timeout":
			problems.append("%s has not connected. Check the client for sign-in or trust prompts." % title)
	if running:
		_message("\n".join(problems), tone)
		if total > 0 and _all_inactive():
			empty.text = "Uncheck and reselect a client to retry."

func _all_inactive() -> bool:
	for title in _selected():
		if profiles[title].state not in ["disconnected", "timeout", "error"]:
			return false
	return true

func _launch_state(event: Dictionary) -> void:
	if not profiles.has(event.label) or not profiles[event.label].check.button_pressed:
		return
	var item: Dictionary = profiles[event.label]
	item.error = event.error
	item.state = event.state
	item.since = Time.get_ticks_msec()
	_refresh()

func _toggle() -> void:
	if running:
		_stop()
		return
	if _selected().is_empty() or bridge == null:
		return
	# ZIP installers sometimes discard the Unix executable bit.
	var path := ProjectSettings.globalize_path(EXE)
	if OS.get_name() == "Linux" and FileAccess.file_exists(path):
		FileAccess.set_unix_permissions(path, 493)
	var result = bridge.call("dispatch", "start")
	if result.has("error"):
		_stop(result.error)
		return
	OS.add_logger(logger)
	running = true
	deadline = Time.get_ticks_msec() + 5000
	_badge(status, "Starting", WAIT)
	_message("", IDLE)
	toggle.text = "Stop server"
	_refresh()
	set_process(true)

func _stop(problem := "") -> void:
	set_process(false)
	if running:
		OS.remove_logger(logger)
		bridge.call("dispatch", "stop")
	running = false
	ready_for_clients = false
	for session in sessions.values():
		session.row.queue_free()
	sessions.clear()
	for item in profiles.values():
		item.state = ""
		item.error = ""
	stop_game.hide()
	_badge(status, "Error" if problem else "Stopped", ERROR if problem else IDLE, problem)
	_message(problem, ERROR)
	toggle.text = "Start server"
	_refresh()

func _send(message: Dictionary) -> void:
	if not running:
		return
	var response = bridge.call("dispatch", "send", message)
	if response.has("error"):
		_stop(response.error)

func _access(index: int, id: String) -> void:
	_send({"id":id, "access":ACCESS[index]})

func _connected(event: Dictionary) -> void:
	if not profiles.has(event.label) or not profiles[event.label].check.button_pressed:
		_send({"id":event.id, "access":"disconnect"})
		return
	var card := VBoxContainer.new()
	clients.add_child(card)
	var header := _row(card)
	var name_label := _label(header, "%s  ·  %s" % [event.label, event.id.left(6)], true)
	var badge := _label(header, "")
	var actions := _row(card)
	var mode := OptionButton.new()
	for option in ["Paused", "Read only", "Edit and run"]:
		mode.add_item(option)
	mode.disabled = true
	mode.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	mode.item_selected.connect(_access.bind(event.id))
	actions.add_child(mode)
	var disconnect := _button(actions, "Disconnect", _send.bind({"id":event.id, "access":"disconnect"}))
	var detail := _label(card, "")
	detail.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	detail.add_theme_color_override("font_color", _color(ERROR))
	detail.hide()
	card.add_child(HSeparator.new())
	sessions[event.id] = {"row":card, "label":event.label, "identity":name_label, "badge":badge, "detail":detail,
		"mode":mode, "disconnect":disconnect, "initialized":false, "access":"pending", "error":""}
	_refresh()

func _session_event(event: Dictionary) -> void:
	if not sessions.has(event.id):
		return
	var session: Dictionary = sessions[event.id]
	match event.event:
		"initialized":
			session.initialized = true
			session.mode.disabled = false
			session.access = event.access
			session.mode.select(ACCESS.find(event.access))
			profiles[session.label].state = "connected"
			profiles[session.label].error = ""
			var identity := ("%s %s" % [event.name, event.version]).strip_edges().replace("\n", " ")
			if not identity.is_empty():
				session.identity.text += "   ·   " + identity
				session.identity.tooltip_text = session.identity.text
		"access":
			session.access = event.access
			session.mode.select(ACCESS.find(event.access))
		"client_status":
			session.error = event.message
			session.detail.text = event.message
			session.detail.visible = not event.message.is_empty()
		"disconnect":
			session.row.queue_free()
			sessions.erase(event.id)
			if profiles[session.label].check.button_pressed:
				profiles[session.label].state = "disconnected"
	_refresh()

func _process(_delta: float) -> void:
	var events = bridge.call("dispatch", "poll")
	if events is Dictionary:
		_stop(events.error)
		return
	for event in events:
		if not running:
			return
		match event.get("event", ""):
			"game":
				stop_game.visible = event.playing
			"ready":
				_send({"control":"select", "clients":_selected()})
			"selection":
				ready_for_clients = true
				_badge(status, "Running", SUCCESS)
				_refresh()
			"connect":
				_connected(event)
			"initialized", "client_status", "access", "disconnect":
				_session_event(event)
			"launch":
				_launch_state(event)
			"server_error":
				_stop(event.message)
			"stopped":
				_stop("Server exited unexpectedly. Check Output for details.")
			_:
				if event.get("tool") == "get_diagnostics":
					_send({"id":event.id, "result":logger.query(event.args)})
	for item in profiles.values():
		if item.state == "launched" and Time.get_ticks_msec() - item.since > 20000:
			item.state = "timeout"
			_refresh()
	if running and not ready_for_clients and Time.get_ticks_msec() > deadline:
		_stop("Server startup timed out. Check Output for details.")

func _exit_tree() -> void:
	remove_export_plugin(exclude)
	if running:
		_stop()
	profiles.clear()
	if panel:
		remove_control_from_bottom_panel(panel)
		panel.queue_free()

