#include "value.h"

namespace gd {
V revision(V);
// Record operations as native method calls, preserving the inverse order for
// undo. Applying eagerly lets subsequent operations address newly added nodes.
struct Call {
    V target;
    string method;
    vector<V> args;
    void run() const {
        if (method == "set")
            target.put(args[0], args[1]);
        else
            target.invoke(method.c_str(), args);
    }
    void record(V manager, bool undo) const {
        vector<V> a{target, method};
        a.insert(a.end(), args.begin(), args.end());
        manager.invoke(undo ? "add_undo_method" : "add_do_method", a);
    }
};
struct Journal {
    vector<Call> forward, back;
    vector<V> created, removed;
    bool committed = false;
    ~Journal() {
        if (committed)
            return;
        for (auto it = back.rbegin(); it != back.rend(); it++)
            try {
                it->run();
            } catch (...) {
            }
        for (auto n : created)
            try {
                if (!n("get_parent").yes())
                    n("free");
            } catch (...) {
            }
    }
    void apply(Call action, Call reverse) {
        action.run();
        forward.push_back(action);
        back.push_back(reverse);
    }
    void set(V n, V key, V value) {
        V old = n("get", key);
        try {
            apply({n, "set", {key, value}}, {n, "set", {key, old}});
        } catch (const Error &) {
            string alternatives;
            for (auto p : n("get_property_list").values()) {
                if (p.i("usage") & 2 && alternatives.size() < 250)
                    alternatives += p.s("name") + " ";
            }
            throw Error("Invalid property or value " + key.str() + " for " + n("get_class").str() +
                        ". Available properties include " + alternatives);
        }
    }
    void commit(V root) {
        auto manager = editor()("get_editor_undo_redo");
        manager("create_action", "Godot MCP: edit scene", 0, root, false);
        for (auto &c : forward)
            c.record(manager, false);
        for (auto it = back.rbegin(); it != back.rend(); it++)
            it->record(manager, true);
        for (auto &n : created)
            manager("add_do_reference", n);
        for (auto &n : removed)
            manager("add_undo_reference", n);
        manager("commit_action", false);
        committed = true;
    }
};
static void check_name(V parent, string name) {
    if (name.empty() || name.find_first_of(".:@/\"%\\") != string::npos || parent("has_node", name).yes())
        throw Error("Invalid or duplicate node name: " + name);
}
static void save_owners(V n, vector<Call> &back) {
    if (n("get_owner").yes())
        back.push_back({n, "set_owner", {n("get_owner")}});
    for (V child : n("get_children").values())
        save_owners(child, back);
}
static void edit(V root, V o, Journal &j) {
    string op = o.s("op");
    V n;
    if (op == "add" || op == "instantiate") {
        V parent = node(root, o.s("parent"));
        string name = o.s("name", o.s("type"));
        check_name(parent, name);
        if (op == "instantiate") {
            V scene = load(o.s("resource"));
            if (!scene("is_class", "PackedScene").yes() ||
                scene("get_path").str() == root("get_scene_file_path").str())
                throw Error("Expected a different PackedScene");
            n = scene("instantiate", 1);
        } else
            n = instance(o["type"], "Node");
        j.created.push_back(n);
        n("set_name", name);
        j.apply({parent, "add_child", {n}}, {parent, "remove_child", {n}});
        j.apply({n, "set_owner", {root}}, {n, "set_owner", {V()}});
    } else
        n = node(root, o.s("path"));
    if (op == "add" || op == "set" || op == "instantiate") {
        for (V key : o["properties"].keys()) {
            auto k = key.str();
            if (k == "owner" || k == "name" || k == "script" || k == "scene_file_path")
                throw Error("Use a dedicated operation for " + k);
            j.set(n, key, decode(o["properties"][key]));
        }
    } else if (op == "remove" || op == "reparent") {
        if (n.str() == root.str() || n("get_owner").str() != root.str())
            throw Error("Cannot move root or inherited node");
        auto parent = n("get_parent");
        save_owners(n, j.back);
        j.back.push_back({parent, "move_child", {n, n("get_index")}});
        if (op == "remove") {
            j.apply({parent, "remove_child", {n}}, {parent, "add_child", {n}});
            j.removed.push_back(n);
        } else {
            auto dest = node(root, o.s("parent"));
            if (n.str() == dest.str() || n("is_ancestor_of", dest).yes())
                throw Error("Circular reparent");
            check_name(dest, n("get_name").str());
            j.apply({n, "reparent", {dest, false}}, {n, "reparent", {parent, false}});
        }
    } else if (op == "rename") {
        if (n.str() != root.str())
            check_name(n("get_parent"), o.s("name"));
        if (o.s("name").empty())
            throw Error("Name required");
        j.set(n, "name", o["name"]);
    } else if (op == "attach") {
        auto s = load(o.s("resource"));
        if (!s("is_class", "Script").yes() || !n("is_class", s("get_instance_base_type")).yes())
            throw Error("Incompatible script");
        j.set(n, "script", s);
    } else if (op == "group" || op == "ungroup") {
        bool add = op == "group";
        if (o.s("name").empty() || n("is_in_group", o["name"]).yes() == add)
            throw Error("Invalid group change");
        Call join{n, "add_to_group", {o["name"], true}}, leave{n, "remove_from_group", {o["name"]}};
        j.apply(add ? join : leave, add ? leave : join);
    } else if (op == "connect" || op == "disconnect") {
        V dest = node(root, o.s("target")), sig = o["signal"];
        if (!n("has_signal", sig).yes() || o.s("method").empty())
            throw Error("Invalid signal or target method");
        V cb = V::make(T(CALLABLE), {dest, V::make(T(STRING_NAME), {o["method"]})});
        bool add = op == "connect";
        if (n("is_connected", sig, cb).yes() == add)
            throw Error("Connection already in requested state");
        Call connect{n, "connect", {sig, cb, 2}}, disconnect{n, "disconnect", {sig, cb}};
        j.apply(add ? connect : disconnect, add ? disconnect : connect);
    } else if (op == "tile") {
        if (!n("is_class", "TileMapLayer").yes())
            throw Error("Expected TileMapLayer");
        V cell = V::make(T(VECTOR2I), o["cell"].values()), atlas = V::make(T(VECTOR2I), o["atlas"].values());
        j.apply({n, "set_cell", {cell, o["source"], atlas}},
                {n,
                 "set_cell",
                 {cell, n("get_cell_source_id", cell), n("get_cell_atlas_coords", cell),
                  n("get_cell_alternative_tile", cell)}});
    } else if (op == "bake") {
        bool mesh = n("is_class", "NavigationRegion3D").yes();
        if (!mesh && !n("is_class", "NavigationRegion2D").yes())
            throw Error("Expected a navigation region");
        string key = mesh ? "navigation_mesh" : "navigation_polygon";
        V prev = n("get", key);
        j.set(n, key,
              prev.yes() ? prev("duplicate", true)
                         : instance(mesh ? "NavigationMesh" : "NavigationPolygon", "Resource"));
        n(mesh ? "bake_navigation_mesh" : "bake_navigation_polygon", false);
    } else if (op == "animation") {
        if (!n("is_class", "AnimationPlayer").yes())
            throw Error("Expected AnimationPlayer");
        auto anim = load(o.s("resource"));
        if (!anim("is_class", "Animation").yes())
            throw Error("Expected Animation");
        if (!n("has_animation_library", "").yes()) {
            V lib = instance("AnimationLibrary", "Resource");
            j.apply({n, "add_animation_library", {"", lib}}, {n, "remove_animation_library", {""}});
        }
        auto lib = n("get_animation_library", "");
        if (o.s("name").empty() || lib("has_animation", o["name"]).yes())
            throw Error("Missing or duplicate animation name");
        j.apply({lib, "add_animation", {o["name"], anim}}, {lib, "remove_animation", {o["name"]}});
    } else
        throw Error("Unsupported operation " + op);
}
V edit_batch(V root, V a) {
    if (!root.yes() || a.s("revision") != revision(root).str())
        throw Error("Stale revision or no edited scene. Read editor state again.");
    if (!a["operations"].size())
        throw Error("Empty batch");
    Journal j;
    int index = 0;
    try {
        for (V op : a["operations"].values()) {
            edit(root, op, j);
            index++;
        }
    } catch (const std::exception &e) {
        throw Error("Operation " + std::to_string(index) + ": " + e.what());
    }
    j.commit(root);
    return dict({{"applied", index}, {"revision", revision(root)}});
}
} // namespace gd
