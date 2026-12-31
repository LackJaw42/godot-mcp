extends SceneTree

var bridge: Object


func _initialize() -> void:
	if not OS.is_debug_build() or OS.get_environment("GODOT_MCP_MANAGED") != "1":
		quit(1)
		return
	bridge = Engine.get_singleton("GodotMCPService")
	var result: Variant = bridge.call("dispatch", "runtime")
	if result.has("error"):
		push_error(result.error)
		quit(1)
		return
	var args := OS.get_cmdline_user_args()
	var path: String = (
		args[0] if args else ProjectSettings.get_setting("application/run/main_scene", "")
	)
	if path.is_empty() or change_scene_to_file(path) != OK:
		push_error("Cannot load game scene " + path)
		quit(1)


func _process(_delta: float) -> bool:
	if bridge and current_scene:
		var events: Variant = bridge.call("dispatch", "poll")
		return events is Dictionary or not events.is_empty()
	return false
