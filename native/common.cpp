#include "value.h"
#include <map>

namespace gd {
V decode(V v) {
    if (v.type() == T(ARRAY)) {
        V a = array();
        for (V x : v.values())
            a.add(decode(x));
        return a;
    }
    if (v.type() != T(DICTIONARY))
        return v;
    if (v.has("resource"))
        return load(v.s("resource"));
    if (v.has("type") && v.has("args")) {
        if (v["args"].type() != T(ARRAY))
            throw Error("Variant args must be an array");
        static const std::map<string, Type> types = {{"Vector2", T(VECTOR2)},
                                                     {"Vector2i", T(VECTOR2I)},
                                                     {"Vector3", T(VECTOR3)},
                                                     {"Vector3i", T(VECTOR3I)},
                                                     {"Vector4", T(VECTOR4)},
                                                     {"Rect2", T(RECT2)},
                                                     {"Rect2i", T(RECT2I)},
                                                     {"Quaternion", T(QUATERNION)},
                                                     {"Color", T(COLOR)},
                                                     {"NodePath", T(NODE_PATH)},
                                                     {"StringName", T(STRING_NAME)},
                                                     {"Transform2D", T(TRANSFORM2D)},
                                                     {"Transform3D", T(TRANSFORM3D)},
                                                     {"Basis", T(BASIS)},
                                                     {"PackedStringArray", T(PACKED_STRING_ARRAY)},
                                                     {"PackedVector2Array", T(PACKED_VECTOR2_ARRAY)},
                                                     {"PackedVector3Array", T(PACKED_VECTOR3_ARRAY)},
                                                     {"PackedColorArray", T(PACKED_COLOR_ARRAY)}};
        auto it = types.find(v.s("type"));
        if (it == types.end())
            throw Error("Unknown Variant type");
        return V::make(it->second, decode(v["args"]).values());
    }
    if (v.has("new_resource")) {
        auto r = instance(v["new_resource"], "Resource");
        for (V k : v["properties"].keys())
            r.put(k, decode(v["properties"][k]));
        return r;
    }
    auto out = dict();
    for (V k : v.keys())
        out.put(k, decode(v[k]));
    return out;
}
static V properties(V n, V keys) {
    V props = dict();
    if (keys.size()) {
        for (V k : keys.values())
            props.put(k, n("get", k));
    } else {
        for (V p : n("get_property_list").values()) {
            if (!(p.i("usage") & 2))
                continue;
            V k = p["name"];
            V value = n("get", k);
            if (value.type() == T(OBJECT) && value.yes() && value("is_class", "Resource").yes())
                value = dict({{"resource", value("get_path")}, {"type", value("get_class")}});
            if ((value.type() >= T(PACKED_BYTE_ARRAY) || value.type() == T(ARRAY)) && value.size() > 64)
                value = dict({{"length", value.size()}});
            props.put(k.str(), value);
        }
    }
    return props;
}
static void walk(V root, V n, V a, V rows, int depth, int limit) {
    auto row = dict({{"path", root("get_path_to", n)}, {"type", n("get_class")}});
    if (a["include_scripts"].yes()) {
        V script = n("get_script");
        if (script.yes())
            row.put("script", script("get_path"));
    }
    if (a["include_properties"].yes())
        row.put("properties", properties(n, V()));
    rows.add(row);
    if (depth <= 0)
        return;
    int count = n("get_child_count").integer();
    for (int j = 0; j < count && rows.size() < limit; j++)
        walk(root, n("get_child", j), a, rows, depth - 1, limit);
}
V inspect(V root, V a, bool tree) {
    V n = node(root, a.s("path"));
    if (tree) {
        V rows = array();
        int limit = std::clamp(a.i("limit", 100), 1, 1000);
        walk(root, n, a, rows, std::clamp(a.i("depth", 4), 0, 64), limit);
        return dict({{"nodes", rows}, {"limit_reached", rows.size() == limit}});
    }
    V out = dict({{"type", n("get_class")}, {"properties", properties(n, a["properties"])}});
    if (n("is_class", "Node").yes()) {
        V signals = array(), links = array();
        for (V sig : n("get_signal_list").values()) {
            V name = sig["name"];
            signals.add(name);
            for (V c : n("get_signal_connection_list", name).values())
                links.add(c);
        }
        out.put("signals", signals);
        out.put("connections", links);
        out.put("groups", n("get_groups"));
        V script = n("get_script");
        if (script.yes())
            out.put("script", script("get_path"));
    }
    return out;
}
V capture(V viewport, V a) {
    if (singleton("DisplayServer")("get_name").str() == "headless")
        throw Error("Capture needs a rendered viewport. Restart without --headless.");
    V img = viewport("get_texture")("get_image");
    if (!img.yes() || img("is_empty").yes())
        throw Error("Viewport has not drawn a frame yet");
    if (a["rect"].yes()) {
        if (a["rect"].size() != 4)
            throw Error("Expected [x,y,width,height]");
        auto r = a["rect"];
        if (r[0].integer() < 0 || r[1].integer() < 0 || r[2].integer() < 1 || r[3].integer() < 1 ||
            r[2].number() + r[0].number() > img("get_width").number() ||
            r[3].number() + r[1].number() > img("get_height").number())
            throw Error("Crop outside viewport");
        img = img("get_region", V::make(T(RECT2I), r.values()));
    }
    int w = img("get_width").integer(), h = img("get_height").integer();
    int width = std::clamp(a.i("width", 1280), 1, w);
    if (width < w)
        img("resize", width, std::max(1, h * width / w));
    V png = singleton("Marshalls")("raw_to_base64", img("save_png_to_buffer"));
    return dict({{"width", width}, {"height", img("get_height")}, {"images", array({png})}});
}
} // namespace gd
