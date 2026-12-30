#include "value.h"
#include <memory>
#include <set>
namespace gd {
static V scene() {
    return loop()("get_current_scene");
}
static void input(V a, bool release = false) {
    string kind = a.s("kind");
    V event;
    if (kind == "press" || kind == "release") {
        if (!singleton("InputMap")("has_action", a["action"]).yes())
            throw Error("Unknown input action");
        event = instance("InputEventAction", "Resource");
        event.put("action", a["action"]);
        event.put("pressed", kind == "press");
        singleton("Input")(kind == "press" ? "action_press" : "action_release", a["action"]);
    } else if (kind == "key") {
        V key = singleton("OS")("find_keycode_from_string", a["key"]);
        if (!key.yes())
            throw Error("Unknown key");
        event = instance("InputEventKey", "Resource");
        event.put("keycode", key);
        event.put("physical_keycode", key);
        event.put("pressed", a["pressed"].yes());
    } else if (kind == "move" || kind == "click" || kind == "button") {
        event = instance(kind == "move" ? "InputEventMouseMotion" : "InputEventMouseButton", "Resource");
        V pos = V::make(T(VECTOR2), {a["x"], a["y"]});
        event.put("position", pos);
        event.put("global_position", pos);
        if (kind == "move")
            event.put("relative",
                      V::make(T(VECTOR2),
                              {a["x"].number() - loop()("get_root")("get_mouse_position")["x"].number(),
                               a["y"].number() - loop()("get_root")("get_mouse_position")["y"].number()}));
        else {
            event.put("button_index", a.i("button", 1));
            event.put("pressed", kind == "click" ? !release : a["pressed"].yes());
        }
    } else
        throw Error("Unknown input kind");
    singleton("Input")("parse_input_event", event);
    if (kind == "click" && !release)
        input(a, true);
}
static V screenshot(V a) {
    if (a.has("path")) {
        V n = node(scene(), a.s("path"));
        if (!n("is_class", "Control").yes())
            throw Error("Only Control nodes support automatic cropping");
        V rect = n("get_global_rect"), p = rect["position"], s = rect["size"];
        a.put("rect", array({p["x"], p["y"], s["x"], s["y"]}));
    }
    return capture(loop()("get_root"), a);
}
struct Sequence {
    V steps, results = array(), images = array();
    int at = 0, remaining = 0, elapsed = 0;
    std::set<string> pressed;
    explicit Sequence(V s) : steps(s) {}
    ~Sequence() {
        for (auto &key : pressed)
            try {
                input(dict({{"kind", "release"}, {"action", key}}));
            } catch (...) {
            }
    }
};
static std::unique_ptr<Sequence> test;
void clear_test() {
    test.reset();
}
V tick_test() {
    auto &t = *test;
    if (++t.elapsed > 36000)
        throw Error("Sequence exceeded frame budget");
    if (t.remaining > 0 && --t.remaining > 0)
        return V();
    while (t.at < t.steps.size()) {
        V s = t.steps[t.at];
        auto k = s.s("kind");
        if (k == "wait") {
            t.remaining = std::clamp(s.i("frames", 1), 1, 3600);
            t.at++;
            return V();
        } else if (k == "capture") {
            if (t.images.size() >= 8)
                throw Error("At most 8 captures per sequence");
            V snap = screenshot(s);
            t.results.add(dict({{"name", s["name"]}, {"image", t.images.size()}, {"frame", t.elapsed}}));
            t.images.add(snap["images"][0]);
        } else if (k == "assert" || k == "until" || k == "sample") {
            V n = node(scene(), s.s("path"));
            auto key = s.s("property");
            if (key.empty())
                throw Error("Provide a property");
            V value = n("get_indexed", key);
            if (k != "sample" && (!s.has("equals") || !value.equals(decode(s["equals"])))) {
                if (k == "until" && s.i("_wait") < std::clamp(s.i("frames", 120), 1, 3600)) {
                    s.put("_wait", s.i("_wait") + 1);
                    return V();
                }
                throw Error("Step " + std::to_string(t.at) + " expected " + key + " = " + s.s("equals") +
                            ", got " + value.str());
            }
            t.results.add(dict({{"property", key}, {"value", value}, {"frame", t.elapsed}}));
        } else {
            input(s);
            if (k == "press")
                t.pressed.insert(s.s("action"));
            if (k == "release")
                t.pressed.erase(s.s("action"));
        }
        t.at++;
    }
    V out = dict({{"passed", true}, {"frames", t.elapsed}, {"results", t.results}, {"images", t.images}});
    clear_test();
    return out;
}
V runtime_request(string tool, V a) {
    if (tool == "inspect_runtime") {
        if (a.s("mode") == "performance") {
            V p = singleton("Performance");
            return dict({{"fps", p("get_monitor", 0)},
                         {"process_seconds", p("get_monitor", 1)},
                         {"physics_seconds", p("get_monitor", 2)},
                         {"memory_bytes", singleton("OS")("get_static_memory_usage")},
                         {"nodes", loop()("get_node_count")},
                         {"frames", singleton("Engine")("get_process_frames")}});
        }
        return inspect(scene(), a, a.s("mode") != "node");
    }
    if (tool == "pause_game") {
        loop()("set_pause", a["paused"]);
        return dict({{"paused", loop()("is_paused")}});
    }
    if (tool == "send_input") {
        input(a);
        return dict({{"sent", true}});
    }
    if (tool == "capture_game")
        return screenshot(a);
    if (tool == "run_test_sequence") {
        if (test)
            throw Error("A sequence is already running");
        test = std::make_unique<Sequence>(a["steps"]);
        return V();
    }
    throw Error("Unknown runtime command");
}
} // namespace gd
