#pragma once
#include "gdextension_interface.h"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Small owning wrapper over the public GDExtension ABI, standard precision.
namespace gd {
using std::string;
using std::vector;
using Error = std::runtime_error;
using Type = GDExtensionVariantType;
#define T(name) GDEXTENSION_VARIANT_TYPE_##name
// clang-format off
#define FUNCTIONS(X) \
    X(VariantNewCopy, variant_new_copy) \
    X(VariantNewNil, variant_new_nil) \
    X(VariantDestroy, variant_destroy) \
    X(VariantConstruct, variant_construct) \
    X(VariantGetType, variant_get_type) \
    X(VariantStringify, variant_stringify) \
    X(VariantCall, variant_call) \
    X(VariantBooleanize, variant_booleanize) \
    X(VariantGet, variant_get) \
    X(VariantSet, variant_set) \
    X(VariantGetPtrDestructor, variant_get_ptr_destructor) \
    X(GetVariantFromTypeConstructor, get_variant_from_type_constructor) \
    X(GetVariantToTypeConstructor, get_variant_to_type_constructor) \
    X(StringNameNewWithUtf8Chars, string_name_new_with_utf8_chars) \
    X(StringNewWithUtf8Chars, string_new_with_utf8_chars) \
    X(StringToUtf8Chars, string_to_utf8_chars) \
    X(GlobalGetSingleton, global_get_singleton) \
    X(ClassdbConstructObject3, classdb_construct_object3) \
    X(ObjectDestroy, object_destroy) \
    X(ObjectSetInstance, object_set_instance) \
    X(ClassdbRegisterExtensionClass6, classdb_register_extension_class6) \
    X(ClassdbUnregisterExtensionClass, classdb_unregister_extension_class) \
    X(ClassdbRegisterExtensionClassMethod, classdb_register_extension_class_method) \
    X(VariantEvaluate, variant_evaluate)
// clang-format on
#define DECLARE(t, n) inline GDExtensionInterface##t n;
FUNCTIONS(DECLARE)
struct Name {
    uintptr_t ptr;
    explicit Name(const char *s) { string_name_new_with_utf8_chars(&ptr, s); }
    ~Name() { variant_get_ptr_destructor(T(STRING_NAME))(&ptr); }
    operator void *() { return &ptr; }
};
struct Str {
    uintptr_t ptr;
    explicit Str(const char *s = "") { string_new_with_utf8_chars(&ptr, s); }
    ~Str() { variant_get_ptr_destructor(T(STRING))(&ptr); }
    string value() {
        string s(string_to_utf8_chars(&ptr, nullptr, 0), 0);
        string_to_utf8_chars(&ptr, s.data(), s.size());
        return s;
    }
};
struct V {
    alignas(8) mutable unsigned char data[40];
    struct Uninit {};
    explicit V(Uninit) {}
    V() { variant_new_nil(data); }
    V(const V &x) { variant_new_copy(data, x.data); }
    V &operator=(const V &x) {
        if (this != &x) {
            variant_destroy(data);
            variant_new_copy(data, x.data);
        }
        return *this;
    }
    ~V() { variant_destroy(data); }
    V(const char *s) {
        Str t(s);
        get_variant_from_type_constructor(T(STRING))(data, &t.ptr);
    }
    V(const string &s) : V(s.c_str()) {}
    V(bool b) {
        GDExtensionBool x = b;
        get_variant_from_type_constructor(T(BOOL))(data, &x);
    }
    V(int64_t i) { get_variant_from_type_constructor(T(INT))(data, &i); }
    V(int i) : V(int64_t(i)) {}
    V(double f) { get_variant_from_type_constructor(T(FLOAT))(data, &f); }
    static V from(const void *p) {
        V x(Uninit{});
        variant_new_copy(x.data, p);
        return x;
    }
    static V object(void *p) {
        V x(Uninit{});
        get_variant_from_type_constructor(T(OBJECT))(x.data, &p);
        return x;
    }
    static V make(Type t, const vector<V> &a = {}) {
        vector<const void *> args;
        for (auto &v : a)
            args.push_back(v.data);
        V x(Uninit{});
        GDExtensionCallError err{};
        variant_construct(t, x.data, args.data(), int(args.size()), &err);
        if (err.error)
            throw Error("Invalid constructor arguments for Variant type " + std::to_string(t));
        return x;
    }
    Type type() const { return variant_get_type(data); }
    bool nil() const { return type() == T(NIL); }
    bool yes() const { return variant_booleanize(data); }
    bool equals(const V &other) const {
        GDExtensionBool valid = false;
        V value(Uninit{});
        variant_evaluate(GDEXTENSION_VARIANT_OP_EQUAL, data, other.data, value.data, &valid);
        return valid && value.yes();
    }
    string str() const {
        if (nil())
            return "";
        Str t;
        variant_stringify(data, &t.ptr);
        return t.value();
    }
    int64_t integer() const {
        int64_t i;
        get_variant_to_type_constructor(T(INT))(&i, data);
        return i;
    }
    double number() const {
        double f;
        get_variant_to_type_constructor(T(FLOAT))(&f, data);
        return f;
    }
    V invoke(const char *fn, const vector<V> &a) const {
        vector<const void *> args;
        for (auto &v : a)
            args.push_back(v.data);
        V x(Uninit{});
        GDExtensionCallError err{};
        variant_call(data, Name(fn), args.data(), int(args.size()), x.data, &err);
        if (err.error)
            throw Error(string("Godot call failed: ") + fn + " (code " + std::to_string(err.error) +
                        ", argument " + std::to_string(err.argument) + ")");
        return x;
    }
    template <class... Args> V operator()(const char *fn, const Args &...a) const {
        return invoke(fn, {a...});
    }
    V operator[](const V &key) const {
        V x(Uninit{});
        GDExtensionBool valid;
        variant_get(data, key.data, x.data, &valid);
        return valid ? x : V();
    }
    void put(const V &key, const V &value) const {
        GDExtensionBool valid;
        variant_set(data, key.data, value.data, &valid);
        if (!valid)
            throw Error("Invalid property or value: " + key.str());
    }
    string s(const char *k, string fallback = "") const {
        V x = (*this)[k];
        return x.nil() ? fallback : x.str();
    }
    int i(const char *k, int d = 0) const {
        V x = (*this)[k];
        return x.nil() ? d : int(x.integer());
    }
    bool has(const V &key) const { return (*this)("has", key).yes(); }
    int size() const { return nil() ? 0 : int((*this)("size").integer()); }
    void add(const V &x) const { (*this)("append", x); }
    vector<V> values() const {
        vector<V> a;
        int n = size();
        a.reserve(n);
        for (int j = 0; j < n; j++)
            a.push_back((*this)[j]);
        return a;
    }
    vector<V> keys() const { return nil() ? vector<V>() : (*this)("keys").values(); }
};
inline V singleton(const char *s) {
    void *p = global_get_singleton(Name(s));
    if (!p)
        throw Error(string("No singleton: ") + s);
    return V::object(p);
}
inline V dict(std::initializer_list<std::pair<V, V>> items = {}) {
    auto d = V::make(T(DICTIONARY));
    for (auto &p : items)
        d.put(p.first, p.second);
    return d;
}
inline V array(std::initializer_list<V> items = {}) {
    auto a = V::make(T(ARRAY));
    for (auto &v : items)
        a.add(v);
    return a;
}
inline V db() {
    return singleton("ClassDB");
}
inline V editor() {
    return singleton("EditorInterface");
}
inline V settings() {
    return singleton("ProjectSettings");
}
inline V loop() {
    return singleton("Engine")("get_main_loop");
}
inline V instance(V type, const string &base) {
    if (!db()("is_parent_class", type, base).yes() || !db()("can_instantiate", type).yes() ||
        db()("class_get_api_type", type).integer() != 0)
        throw Error("Invalid " + base + " class: " + type.str());
    return db()("instantiate", type);
}
inline V load(const string &p) {
    if (!p.starts_with("res://") || p.find("..") != string::npos)
        throw Error("Expected res:// resource");
    auto r = singleton("ResourceLoader")("load", p);
    if (!r.yes())
        throw Error("Cannot load " + p);
    return r;
}
inline V node(V root, const string &p) {
    if (!root.yes())
        throw Error("No active scene");
    if (p.empty() || p == ".")
        return root;
    if (p[0] == '/' || p.find("..") != string::npos || p.find(':') != string::npos)
        throw Error("Node path must be relative to scene root");
    V n = root("get_node_or_null", p);
    if (!n.yes() || (!root("is_ancestor_of", n).yes() && root.str() != n.str()))
        throw Error("Node not found: " + p);
    return n;
}
V decode(V value);
V inspect(V root, V a, bool tree);
V capture(V viewport, V a);
V editor_request(string tool, V a);
V runtime_request(string tool, V a);
V tick_test();
void clear_test();
} // namespace gd
