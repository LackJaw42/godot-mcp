#include "mcp_server.h"
#include "value.h"
#ifdef _WIN32
#include "transport_windows.h"
#define MCP_EXPORT __declspec(dllexport)
#else
#include "transport_linux.h"
#define MCP_EXPORT __attribute__((visibility("default")))
#endif

namespace gd {
static GDExtensionClassLibraryPtr lib;
static void *service = nullptr;
static constexpr auto classname = "GodotMCPBridge";

// One bridge per process. Never block an editor frame waiting on a client.
class Bridge {
    mcp::McpServer server;
    Transport transport;
    string rx, tx;
    size_t sent = 0;
    bool runtime = false;
    V test_id;

    static string stringify(const V &v) {
        return db()("class_call_static", "JSON", "stringify", v, "", false, true).str();
    }
    static V parse_variant(const string &s) {
        return db()("class_call_static", "JSON", "parse_string", s);
    }

    void start() {
        if (!singleton("Engine")("is_editor_hint").yes())
            throw Error("Start the server from the editor");
        if (server.active())
            throw Error("Already running");
        string root = settings()("globalize_path", "res://").str();
        string engine = singleton("OS")("get_executable_path").str();
        server.start(root, engine);
    }
    void shutdown() {
        server.stop();
        transport.shutdown();
        rx.clear();
        tx.clear();
        sent = 0;
    }
    void flush() {
        while (sent < tx.size()) {
            auto n = transport.write_some(tx.data() + sent, tx.size() - sent);
            if (!n)
                return;
            sent += n;
        }
        tx.clear();
        sent = 0;
    }
    void send(V msg) {
        if (!runtime) {
            if (!server.active())
                return;
            server.handle_control(mcp::parse_json(stringify(msg)));
            return;
        }
        string line = stringify(msg);
        if (line.size() > 30 * 1024 * 1024)
            line = "{\"id\":\"" + msg.s("id") +
                   "\",\"error\":\"Result too large. Reduce capture size or query limit.\"}";
        tx += line;
        tx += '\n';
        flush();
    }
    void answer(V id, V result) { send(dict({{"id", id}, {"result", result}})); }
    void fail(V id, string error) { send(dict({{"id", id}, {"error", error}})); }

    V poll_editor() {
        V events = array();
        if (!server.active())
            return events;
        for (auto &req : server.take_editor_calls(16)) {
            try {
                V args = parse_variant(mcp::dump_json(req->args));
                V result = editor_request(req->tool, args);
                string encoded = stringify(result);
                if (encoded.size() > 30 * 1024 * 1024)
                    mcp::McpServer::finish_editor_call(
                        req, mcp::Json(),
                        "Result too large. Reduce capture size or query limit.");
                else
                    mcp::McpServer::finish_editor_call(req, mcp::parse_json(encoded));
            } catch (const std::exception &e) {
                mcp::McpServer::finish_editor_call(req, mcp::Json(), e.what());
            }
        }
        for (const auto &ev : server.drain_events())
            events.add(parse_variant(mcp::dump_json(ev)));
        return events;
    }

    V poll_runtime() {
        V events = array();
        if (!transport.active())
            return events;
        flush();
        char buf[16384];
        for (int i = 0; i < 64; i++) {
            auto n = transport.read_some(buf, sizeof(buf));
            if (n < 0)
                break;
            if (n <= 0) {
                if (rx.find('\n') != string::npos)
                    break;
                shutdown();
                events.add(dict({{"event", "stopped"}}));
                return events;
            }
            rx.append(buf, n);
        }
        if (rx.size() > 32 * 1024 * 1024)
            throw Error("Message too large");
        if (!test_id.nil()) {
            try {
                V r = tick_test();
                if (!r.nil()) {
                    answer(test_id, r);
                    test_id = V();
                }
            } catch (const Error &e) {
                fail(test_id, e.what());
                clear_test();
                test_id = V();
            }
        }
        for (int j = 0; j < 16 && tx.size() < 1024 * 1024; j++) {
            auto end = rx.find('\n');
            if (end == string::npos)
                break;
            V msg = parse_variant(rx.substr(0, end));
            rx.erase(0, end + 1);
            auto tool = msg.s("tool");
            V id = msg["id"];
            if (tool.empty()) {
                events.add(msg);
                continue;
            }
            try {
                V result = runtime_request(tool, msg["args"]);
                if (result.nil())
                    test_id = id;
                else
                    answer(id, result);
            } catch (const std::exception &e) {
                fail(id, e.what());
            }
        }
        return events;
    }

  public:
    ~Bridge() {
        shutdown();
        if (runtime)
            clear_test();
    }
    V call(string op, V arg) {
        if (op == "start")
            start();
        else if (op == "runtime") {
            if (singleton("OS")("get_environment", "GODOT_MCP_MANAGED").str() != "1")
                throw Error("No managed runtime");
            runtime = true;
            transport.open_runtime();
        } else if (op == "stop")
            shutdown();
        else if (op == "send")
            send(arg);
        else if (op == "poll")
            return runtime ? poll_runtime() : poll_editor();
        else
            throw Error("Unknown bridge command");
        return dict();
    }
};
static void invoke(void *, void *instance, const void *const *args, int64_t count, void *out,
                   GDExtensionCallError *err) {
    err->error = GDEXTENSION_CALL_OK;
    V result;
    try {
        if (count < 1)
            throw Error("Missing command");
        result =
            static_cast<Bridge *>(instance)->call(V::from(args[0]).str(), count > 1 ? V::from(args[1]) : V());
    } catch (const std::exception &e) {
        result = dict({{"error", e.what()}});
    }
    variant_destroy(out);
    variant_new_copy(out, result.data);
}
static void init(void *, GDExtensionInitializationLevel level) {
    if (level != GDEXTENSION_INITIALIZATION_SCENE)
        return;
    GDExtensionClassCreationInfo6 info{};
    // A private service avoids scene-node registration in the editor's class picker.
    info.is_exposed = false;
    info.create_instance_func = [](void *, GDExtensionBool notify) {
        void *o = classdb_construct_object3(Name("Object"));
        object_set_instance(o, Name(classname), new Bridge());
        if (notify)
            V::object(o)("notification", 0);
        return o;
    };
    info.free_instance_func = [](void *, void *p) { delete static_cast<Bridge *>(p); };
    Name cls(classname), method("dispatch"), empty("");
    classdb_register_extension_class6(lib, cls, Name("Object"), &info);
    Str hint;
    GDExtensionPropertyInfo ret{T(NIL), empty, empty, 0, &hint.ptr, 131072};
    GDExtensionClassMethodInfo m{};
    m.name = method;
    m.call_func = invoke;
    m.method_flags = GDEXTENSION_METHOD_FLAG_NORMAL | GDEXTENSION_METHOD_FLAG_VARARG;
    m.has_return_value = true;
    m.return_value_info = &ret;
    classdb_register_extension_class_method(lib, cls, &m);
    service = info.create_instance_func(nullptr, true);
    singleton("Engine")("register_singleton", "GodotMCPService", V::object(service));
}
static void deinit(void *, GDExtensionInitializationLevel level) {
    if (level == GDEXTENSION_INITIALIZATION_SCENE && service) {
        singleton("Engine")("unregister_singleton", "GodotMCPService");
        object_destroy(service);
        service = nullptr;
        classdb_unregister_extension_class(lib, Name(classname));
    }
}
} // namespace gd
extern "C" MCP_EXPORT GDExtensionBool godot_mcp_init(GDExtensionInterfaceGetProcAddress proc,
                                                     GDExtensionClassLibraryPtr library,
                                                     GDExtensionInitialization *api) {
    using namespace gd;
#define GET(t, n)                                                                                            \
    n = reinterpret_cast<GDExtensionInterface##t>(proc(#n));                                                 \
    if (!n)                                                                                                  \
        return false;
    FUNCTIONS(GET)
    lib = library;
    api->initialize = init;
    api->deinitialize = deinit;
    api->minimum_initialization_level = GDEXTENSION_INITIALIZATION_SCENE;
    return true;
}
