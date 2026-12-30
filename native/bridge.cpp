#include "value.h"
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace gd {
static GDExtensionClassLibraryPtr lib;
static void *service = nullptr;
static constexpr auto classname = "GodotMCPBridge";

// One bridge per process. Never block an editor frame waiting on a client.
class Bridge {
    int input = -1, output = -1;
    pid_t child = -1;
    string rx, tx;
    size_t sent = 0;
    bool runtime = false;
    V test_id;
    void open(int in, int out) {
        input = in;
        output = out;
        for (int fd : {in, out}) {
            if (fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) < 0)
                throw Error("Cannot open IPC");
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
    }
    void start() {
        if (!singleton("Engine")("is_editor_hint").yes())
            throw Error("Start the server from the editor");
        if (input != -1)
            throw Error("Already running");
        string exe = settings()("globalize_path", "res://addons/godot_mcp/bin/godot-mcp").str();
        string root = settings()("globalize_path", "res://").str();
        string engine = singleton("OS")("get_executable_path").str();
        if (access(exe.c_str(), X_OK))
            throw Error("Server missing or not executable. Check installation.");
        int in[2], out[2];
        if (pipe2(in, O_CLOEXEC))
            throw Error("pipe failed");
        if (pipe2(out, O_CLOEXEC)) {
            close(in[0]);
            close(in[1]);
            throw Error("pipe failed");
        }
        posix_spawn_file_actions_t io;
        posix_spawn_file_actions_init(&io);
        posix_spawn_file_actions_adddup2(&io, in[0], 0);
        posix_spawn_file_actions_adddup2(&io, out[1], 1);
        char *argv[] = {exe.data(),  (char *)"--mode=editor", (char *)"--project",
                        root.data(), (char *)"--godot",       engine.data(),
                        nullptr};
        int e = posix_spawn(&child, exe.c_str(), &io, nullptr, argv, environ);
        posix_spawn_file_actions_destroy(&io);
        close(in[0]);
        close(out[1]);
        if (e) {
            close(out[0]);
            close(in[1]);
            child = -1;
            throw Error(strerror(e));
        }
        open(out[0], in[1]);
    }
    void shutdown() {
        // Keep the broker's stdout open while EOF on stdin triggers cleanup.
        // A session closing concurrently may still emit a disconnect event.
        const int read_end = input;
        if (output >= 0)
            close(output);
        input = output = -1;
        rx.clear();
        tx.clear();
        sent = 0;
        if (child > 0) {
            for (int j = 0; j < 200; j++) {
                if (waitpid(child, nullptr, WNOHANG) != 0) {
                    child = -1;
                    break;
                }
                usleep(1000);
            }
            if (child > 0) {
                kill(child, SIGTERM);
                waitpid(child, nullptr, 0);
                child = -1;
            }
        }
        if (read_end >= 0)
            close(read_end);
    }
    void flush() {
        while (sent < tx.size()) {
            auto n = write(output, tx.data() + sent, tx.size() - sent);
            if (n < 0 && errno == EAGAIN)
                return;
            if (n <= 0)
                throw Error("MCP pipe closed");
            sent += size_t(n);
        }
        tx.clear();
        sent = 0;
    }
    void send(V msg) {
        string line = db()("class_call_static", "JSON", "stringify", msg, "", false, true).str();
        if (line.size() > 30 * 1024 * 1024)
            line = "{\"id\":\"" + msg.s("id") +
                   "\",\"error\":\"Result too large. Reduce capture size or query limit.\"}";
        tx += line;
        tx += '\n';
        flush();
    }
    void answer(V id, V result) { send(dict({{"id", id}, {"result", result}})); }
    void fail(V id, string error) { send(dict({{"id", id}, {"error", error}})); }
    V poll() {
        V events = array();
        if (input < 0)
            return events;
        flush();
        char buf[16384];
        for (int i = 0; i < 64; i++) {
            auto n = read(input, buf, sizeof(buf));
            if (n < 0 && errno == EAGAIN)
                break;
            if (n <= 0) {
                // Deliver any final status (e.g. startup failure) before EOF.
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
        if (runtime && !test_id.nil()) {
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
            V msg = db()("class_call_static", "JSON", "parse_string", rx.substr(0, end));
            rx.erase(0, end + 1);
            auto tool = msg.s("tool");
            V id = msg["id"];
            if (tool.empty() || tool == "get_diagnostics") {
                events.add(msg);
                continue;
            }
            try {
                V result = runtime ? runtime_request(tool, msg["args"]) : editor_request(tool, msg["args"]);
                if (result.nil() && runtime)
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
            open(3, 4);
        } else if (op == "stop")
            shutdown();
        else if (op == "send")
            send(arg);
        else if (op == "poll")
            return poll();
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
extern "C" __attribute__((visibility("default"))) GDExtensionBool
godot_mcp_init(GDExtensionInterfaceGetProcAddress proc, GDExtensionClassLibraryPtr library,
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
