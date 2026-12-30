#include "value.h"
namespace gd {
V edit_batch(V root, V a);
static V fs() {
    return editor()("get_resource_filesystem");
}
static V scripts() {
    return editor()("get_script_editor");
}
static V root() {
    return editor()("get_edited_scene_root");
}
static V history(V r) {
    auto manager = editor()("get_editor_undo_redo");
    return manager("get_history_undo_redo", manager("get_object_history_id", r));
}
V revision(V r) {
    if (!r.yes())
        return V();
    V path = r("get_scene_file_path");
    return r("get_instance_id").str() + "-" + history(r)("get_version").str() + "-" +
           (path.yes() ? db()("class_call_static", "FileAccess", "get_sha256", path).str() : "");
}
static bool busy() {
    return fs()("is_scanning").yes() || fs()("is_importing").yes();
}
static V state() {
    V selected = array(), r = root();
    for (auto n : editor()("get_selection")("get_selected_nodes").values())
        selected.add(r.yes() ? r("get_path_to", n) : n("get_path"));
    return dict({{"revision", revision(r)},
                 {"scene", r.yes() ? r("get_scene_file_path") : V()},
                 {"open", editor()("get_open_scenes")},
                 {"unsaved", editor()("get_unsaved_scenes")},
                 {"unsaved_scripts", scripts()("get_unsaved_files")},
                 {"selected", selected},
                 {"importing", busy()},
                 {"editor_playing", editor()("is_playing_scene")}});
}
static V manage_scene(V a) {
    auto op = a.s("action"), path = a.s("path");
    auto r = root();
    if (a.has("revision") && a.s("revision") != revision(r).str())
        throw Error("Stale scene revision");
    if (op == "create" || op == "open") {
        if (!path.starts_with("res://") || !path.ends_with(".tscn"))
            throw Error("Expected res://path.tscn");
        if (op == "create") {
            if (db()("class_call_static", "FileAccess", "file_exists", path).yes())
                throw Error("Scene already exists");
            V n = instance(a.s("type", "Node"), "Node");
            n("set_name", a.s("name", a.s("type", "Node")));
            V packed = instance("PackedScene", "Resource");
            V err = packed("pack", n);
            n("free");
            if (err.yes() || singleton("ResourceSaver")("save", packed, path).yes())
                throw Error("Failed to save scene. Check parent directory.");
            fs()("update_file", path);
        } else if (!singleton("ResourceLoader")("exists", path).yes())
            throw Error("Scene does not exist");
        editor()("open_scene_from_path", path);
    } else {
        if (!r.yes())
            throw Error("No edited scene");
        if (op == "save") {
            if (path != "" && r("get_scene_file_path").str() != path)
                throw Error("Save applies only to current scene");
            if (!r("get_scene_file_path").yes())
                throw Error("Save the untitled scene in the editor first");
            if (singleton("DisplayServer")("get_name").str() == "headless") {
                editor()("save_scene_as", r("get_scene_file_path"), false);
                if (editor()("get_unsaved_scenes")("has", r("get_scene_file_path")).yes())
                    throw Error("Scene save failed");
            } else if (editor()("save_scene").yes())
                throw Error("Scene save failed");
        } else if (!history(r)(op == "redo" ? "redo" : "undo").yes())
            throw Error("No available history action");
    }
    return state();
}
static V class_info(V a) {
    auto c = a["class"];
    if (!db()("class_exists", c).yes())
        throw Error("Class not found");
    auto out = dict({{"parent", db()("get_parent_class", c)}});
    for (auto [key, fn] : {std::pair{"methods", "class_get_method_list"},
                           {"properties", "class_get_property_list"},
                           {"signals", "class_get_signal_list"}}) {
        V rows = array();
        for (V m : db()(fn, c, !a["inherited"].yes()).values()) {
            if (m.s("name").find(a.s("query")) == string::npos)
                continue;
            if (m.has("args")) {
                V args = array();
                for (V p : m["args"].values())
                    args.add(p["name"]);
                rows.add(dict({{"name", m["name"]}, {"args", args}, {"return_type", m["return"]["type"]}}));
            } else
                rows.add(dict({{"name", m["name"]}, {"type", m["type"]}, {"hint", m["hint_string"]}}));
            if (rows.size() >= std::clamp(a.i("limit", 60), 1, 250))
                break;
        }
        out.put(key, rows);
    }
    return out;
}
static V list_settings(string prefix, int limit) {
    auto rows = dict();
    for (V p : settings()("get_property_list").values()) {
        string key = p.s("name");
        if (!key.starts_with(prefix) || key.find('/') == string::npos)
            continue;
        rows.put(key, settings()("get_setting", key));
        if (rows.size() >= limit)
            break;
    }
    return rows;
}
static V input_event(V e) {
    V event;
    if (e.has("key")) {
        auto code = singleton("OS")("find_keycode_from_string", e["key"]);
        if (!code.yes())
            throw Error("Unknown key " + e.s("key"));
        event = instance("InputEventKey", "Resource");
        event.put("keycode", code);
    } else if (e.has("mouse") || e.has("button")) {
        event = instance(e.has("mouse") ? "InputEventMouseButton" : "InputEventJoypadButton", "Resource");
        event.put("button_index", e.has("mouse") ? e["mouse"] : e["button"]);
    } else if (e.has("axis")) {
        event = instance("InputEventJoypadMotion", "Resource");
        event.put("axis", e["axis"]);
        event.put("axis_value", e["value"]);
    } else
        throw Error("Invalid input event");
    return event;
}
static V project(V a, bool input) {
    auto action = a.s("action"), key = input ? "input/" + a.s("name") : a.s("key");
    V ps = settings();
    if (action == "list") {
        auto items = list_settings(input ? "input/" : a.s("prefix"),
                                   std::clamp(a.i("limit", input ? 500 : 60), 1, 1000));
        if (input) {
            for (auto k : items.keys()) {
                V value = items[k], events = array();
                for (V e : value["events"].values())
                    if (e.yes())
                        events.add(e("as_text"));
                items.put(k, dict({{"events", events}, {"deadzone", value["deadzone"]}}));
            }
        }
        return dict({{"settings", items}});
    }
    if (key.empty() || key.ends_with("/") || key.find('/') == string::npos)
        throw Error("Provide a valid setting key or action name");
    V prev = ps("get_setting", key, V());
    if (action == "get")
        return dict({{"key", key}, {"value", prev}, {"exists", ps("has_setting", key)}});
    if (a.has("expected") && !prev.equals(decode(a["expected"])))
        throw Error("Setting changed");
    V value;
    if (action == "set") {
        if (input) {
            V events = array();
            for (V e : a["events"].values())
                events.add(input_event(e));
            value = dict({{"deadzone", a.has("deadzone") ? a["deadzone"] : V(0.5)}, {"events", events}});
        } else {
            if (!a.has("value") || a["value"].nil())
                throw Error("Provide value, or use clear");
            value = decode(a["value"]);
            if (prev.type() == T(INT) && value.type() == T(FLOAT))
                value = V(value.integer());
        }
    }
    ps("set_setting", key, value);
    if (ps("save").yes()) {
        ps("set_setting", key, prev);
        throw Error("Cannot save project settings");
    }
    return dict({{"key", key}, {"previous", prev}, {"value", value}, {"saved", true}});
}
static V resource(V a) {
    auto p = a.s("path"), op = a.s("action");
    if (!p.starts_with("res://"))
        throw Error("Expected res:// path");
    if (op == "inspect")
        return inspect(load(p), dict(), false);
    if (op == "reimport" || op == "import_options") {
        if (op == "import_options") {
            auto cfg = db()("instantiate", "ConfigFile");
            if (cfg("load", p + ".import").yes())
                throw Error("Missing import sidecar");
            for (V k : a["properties"].keys()) {
                if (!cfg("has_section_key", "params", k).yes())
                    throw Error("Unknown import option " + k.str());
                cfg("set_value", "params", k, decode(a["properties"][k]));
            }
            if (cfg("save", p + ".import").yes())
                throw Error("Import settings save failed");
        }
        fs()("reimport_files", V::make(T(PACKED_STRING_ARRAY), {array({p})}));
        return dict({{"reimported", p}});
    }
    if (!p.ends_with(".tres"))
        throw Error("Expected .tres resource");
    if (op == "create" && db()("class_call_static", "FileAccess", "file_exists", p).yes())
        throw Error("Resource already exists");
    auto r = op == "create" ? instance(a["type"], "Resource") : load(p)("duplicate", true);
    for (V k : a["properties"].keys())
        r.put(k, decode(a["properties"][k]));
    if (a.has("atlases") && !r("is_class", "TileSet").yes())
        throw Error("Atlases require TileSet");
    for (V spec : a["atlases"].values()) {
        auto src = instance("TileSetAtlasSource", "Resource");
        auto tex = load(spec.s("resource"));
        if (!tex("is_class", "Texture2D").yes())
            throw Error("Expected atlas texture");
        src("set_texture", tex);
        src("set_texture_region_size", r("get_tile_size"));
        auto grid = src("get_atlas_grid_size");
        int cols = spec.i("columns", grid.i("x")), rows = spec.i("rows", grid.i("y"));
        if (cols < 1 || rows < 1 || cols > grid.i("x") || rows > grid.i("y") || int64_t(cols) * rows > 4096)
            throw Error("Invalid atlas dimensions or over 4096 tiles");
        for (int y = 0; y < rows; y++)
            for (int x = 0; x < cols; x++)
                src("create_tile", V::make(T(VECTOR2I), {x, y}));
        r("add_source", src);
    }
    if (a.has("tracks") && !r("is_class", "Animation").yes())
        throw Error("Tracks require Animation");
    for (V t : a["tracks"].values()) {
        V index = r("add_track", 0);
        r("track_set_path", index, t["path"]);
        for (V k : t["keys"].values())
            r("track_insert_key", index, k["time"], decode(k["value"]));
    }
    if (singleton("ResourceSaver")("save", r, p).yes())
        throw Error("Resource save failed");
    fs()("update_file", p);
    if (op == "update")
        singleton("ResourceLoader")("load", p, "", 2);
    return dict({{"path", p}, {"type", r("get_class")}});
}
static V view(V a) {
    auto action = a.s("action");
    V vp =
        a.i("dimension", 3) == 2 ? editor()("get_editor_viewport_2d") : editor()("get_editor_viewport_3d", 0);
    if (action == "capture")
        return capture(vp, a);
    if (action == "focus") {
        V n = node(root(), a.s("path"));
        auto selection = editor()("get_selection");
        selection("clear");
        selection("add_node", n);
        editor()("edit_node", n);
        if (n("is_class", "Node3D").yes()) {
            auto cam = editor()("get_editor_viewport_3d", 0)("get_camera_3d");
            if (cam.yes())
                cam("look_at", n("get_global_position"));
        }
    } else {
        V cam = vp("get_camera_3d");
        if (!cam.yes() || a["position"].size() != 3 || a["target"].size() != 3)
            throw Error("Provide a 3D viewport, position and target");
        cam("look_at_from_position", V::make(T(VECTOR3), a["position"].values()),
            V::make(T(VECTOR3), a["target"].values()));
    }
    return dict({{"applied", true}});
}
V editor_request(string tool, V a) {
    if (tool == "get_editor_state")
        return state();
    if (tool == "get_project_info") {
        V ps = settings();
        return dict({{"engine", singleton("Engine")("get_version_info")},
                     {"name", ps("get_setting", "application/config/name")},
                     {"renderer", ps("get_setting", "rendering/renderer/rendering_method")},
                     {"main_scene", ps("get_setting", "application/run/main_scene")},
                     {"autoloads", list_settings("autoload/", 500)},
                     {"actions", list_settings("input/", 500)("keys")}});
    }
    if (tool == "get_class_info")
        return class_info(a);
    if (tool == "get_scene_tree" || tool == "inspect_node")
        return inspect(root(), a, tool == "get_scene_tree");
    if (tool == "validate_shader") {
        if (singleton("DisplayServer")("get_name").str() == "headless")
            throw Error("Shader diagnostics require a rendered editor");
        V shader = singleton("ResourceLoader")("load", a["path"], "Shader", 2);
        if (!shader.yes())
            throw Error("Unable to load shader, see editor diagnostics");
        return dict({{"uniforms", shader("get_shader_uniform_list")},
                     {"diagnostics", "Check get_diagnostics source=editor for shader errors"}});
    }
    if (tool == "check_script") {
        if (scripts()("get_unsaved_files").size())
            throw Error("Save any unsaved scripts before editing script files");
        return dict();
    }
    if (tool == "refresh_script") {
        fs()("update_file", a["path"]);
        scripts()("reload_open_files");
        return dict();
    }
    if (busy())
        throw Error("Editor still importing. Retry after scan.");
    if (tool == "check_run") {
        if (editor()("get_unsaved_scenes").size() || scripts()("get_unsaved_files").size())
            throw Error("Save changes before running");
        return dict();
    }
    if (tool == "manage_scene")
        return manage_scene(a);
    if (tool == "apply_scene_changes")
        return edit_batch(root(), a);
    if (tool == "project_settings" || tool == "input_map")
        return project(a, tool == "input_map");
    if (tool == "manage_resource")
        return resource(a);
    if (tool == "editor_view")
        return view(a);
    throw Error("Unknown editor request");
}
} // namespace gd
