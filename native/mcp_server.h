#pragma once
#include "configure.h"
#include "json.h"
#include "platform.h"
#include "project_tools.h"
#include "sha256.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace mcp {

inline constexpr const char *kServerVersion = "0.7.0";
inline constexpr size_t kMaxHttpBody = 32u << 20;

struct ToolDef {
    const char *name;
    const char *description;
    const char *fields;
    bool read;
};

inline const std::vector<ToolDef> &tool_catalog() {
    static const std::vector<ToolDef> catalog = {
        {"get_project_info",
         "Engine version, project name, renderer, main scene, autoloads and input actions.", "",
         true},
        {"get_editor_state",
         "Open, active and unsaved scenes, selected nodes, unsaved scripts, import state and scene revision.",
         "", true},
        {"search_project",
         "Find files, script symbols, references or dependencies. Filter files by extension. Literal case-insensitive search.",
         "mode:files|references|symbols|dependencies query path extension limit:int offset:int",
         true},
        {"get_class_info", "Inspect the installed ClassDB. Filter members by query.",
         "class! query inherited:bool limit:int", true},
        {"get_scene_tree",
         "Inspect a bounded subtree of the active editor scene. Paths are relative to its root.",
         "path depth:int limit:int include_scripts:bool include_properties:bool", true},
        {"inspect_node",
         "Read stored properties, groups, script, signals and connections on an editor node.",
         "path! properties:strings", true},
        {"manage_scene",
         "Create a saved scene and open it, open an existing scene, save the current scene, or undo/redo its last action. Use res:// paths.",
         "action!:create|open|save|undo|redo path type name revision", false},
        {"apply_scene_changes",
         "One undoable batch on the active scene. Supply revision from get_editor_state. Use relative node paths and parent. Set properties with values like {position:{type:'Vector2',args:[5,9]},texture:{resource:'res://icon.svg'}}. Instantiate/attach use resource. Connect uses signal,target,method.",
         "revision! operations!:ops", false},
        {"manage_resource",
         "Create/update .tres, inspect a resource, reimport an asset or change import options. Animation tracks use {path,keys:[{time,value}]}. TileSet atlases use {resource,columns,rows}. AudioBusLayout supports bus/1/name and bus/1/volume_db.",
         "action!:create|update|inspect|reimport|import_options path! type properties:object tracks:objects atlases:objects",
         false},
        {"project_settings",
         "Read settings by key or prefix. Set or clear a key. Changes persist to project.godot. Supply expected value to detect conflicts.",
         "action!:get|list|set|clear key prefix value:any expected:any limit:int", false},
        {"input_map",
         "List, set or erase a persistent action. Events use {key:'Space'}, {mouse:1}, {button:0} or {axis:0,value:1}.",
         "action!:list|set|erase name events:objects deadzone:number", false},
        {"script",
         "Read, create, replace once, or restore last backup of .gd or .gdshader. Edits require revision from read. Paths start with res://.",
         "action!:read|create|replace|restore path! revision old text", false},
        {"validate_script",
         "Check GDScript via CLI or compile a .gdshader in a rendered editor and query shader uniforms. See editor diagnostics for compiler messages.",
         "path!", false},
        {"run_game",
         "Launch main or specific saved scene in a managed debug process. Supports runtime tools. Optional headless for CI.",
         "scene headless:bool", false},
        {"stop_game", "Stop the managed game.", "", false},
        {"pause_game", "Pause or resume the managed scene tree.", "paused!:bool", false},
        {"get_diagnostics", "Recent editor or game logs, errors, warnings and stack frames.",
         "source:editor|game errors_only:bool limit:int", true},
        {"inspect_runtime",
         "Read runtime tree, node properties or performance counters. Paths relative to game scene root.",
         "mode:tree|node|performance path properties:strings depth:int limit:int include_scripts:bool include_properties:bool",
         true},
        {"capture_game",
         "Capture PNG of running game, optional Control path or [x,y,width,height] crop.",
         "path rect:numbers width:int", true},
        {"editor_view",
         "Capture editor viewport, focus node or position the 3D editor camera. dimension is 2 or 3.",
         "action!:capture|focus|camera dimension:int path position:numbers target:numbers width:int",
         false},
        {"send_input", "Send action press/release, key, mouse motion, button or click to the game.",
         "kind!:press|release|key|move|button|click action key pressed:bool x:number y:number button:int",
         false},
        {"run_test_sequence",
         "Run steps on game frames. Input steps match send_input. Other kinds: wait (frames), until/assert (path,property,equals,frames timeout), sample (path,property), capture (name,width).",
         "steps!:steps", false},
        {"project_cli",
         "Run Godot import, a project test script or an existing export preset. Export target under builds/.",
         "action!:import|test|export path preset debug:bool", false},
    };
    return catalog;
}

inline Json build_schema(std::string_view fields) {
    Json props = Json::object();
    Json req = Json::array();
    std::istringstream iss{std::string(fields)};
    std::string part;
    while (iss >> part) {
        std::string key = part, t;
        if (size_t colon = part.find(':'); colon != std::string::npos) {
            key = part.substr(0, colon);
            t = part.substr(colon + 1);
        }
        if (!key.empty() && key.back() == '!') {
            key.pop_back();
            req.push(key);
        }
        Json s = Json::object();
        if (t == "any") {
        } else if (t == "bool") {
            s.set("type", "boolean");
        } else if (t == "int") {
            s.set("type", "integer");
        } else if (t == "object" || t == "number") {
            s.set("type", t);
        } else if (t == "ops" || t == "steps" || t == "objects" || t == "strings" ||
                   t == "numbers") {
            Json item = Json::object({{"type", "object"}});
            if (t == "strings")
                item.set("type", "string");
            else if (t == "numbers")
                item.set("type", "number");
            else if (t == "ops")
                item = build_schema(
                    "op!:add|remove|set|rename|reparent|instantiate|attach|connect|disconnect|group|ungroup|tile|bake|animation path parent name type properties:object resource signal target method cell:numbers atlas:numbers source:int");
            else if (t == "steps")
                item = build_schema(
                    "kind!:press|release|key|move|button|click|wait|until|assert|sample|capture action key pressed:bool x:number y:number button:int frames:int path property equals:any name width:int");
            s = Json::object({{"type", "array"}, {"items", std::move(item)}, {"maxItems", 256}});
        } else {
            s.set("type", "string");
            if (!t.empty()) {
                Json ev = Json::array();
                size_t pos = 0;
                while (pos <= t.size()) {
                    size_t bar = t.find('|', pos);
                    ev.push(t.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
                    if (bar == std::string::npos)
                        break;
                    pos = bar + 1;
                }
                s.set("enum", std::move(ev));
            }
        }
        props.set(std::move(key), std::move(s));
    }
    return Json::object({{"type", "object"},
                         {"properties", std::move(props)},
                         {"required", std::move(req)},
                         {"additionalProperties", false}});
}

inline const std::unordered_map<std::string, Json> &tool_schemas() {
    static const std::unordered_map<std::string, Json> index = []() {
        std::unordered_map<std::string, Json> m;
        for (const auto &t : tool_catalog())
            m.emplace(t.name, build_schema(t.fields));
        return m;
    }();
    return index;
}

inline std::string validate_schema(const Json &v, const Json &s) {
    std::string type = s.str("type");
    auto bad = [&]() { return "invalid " + dump_json(v) + ": expected " + type; };
    if (type.empty())
        return "";
    if (type == "string") {
        if (!v.is_string())
            return bad();
        if (const Json *ev = s.find("enum"); ev && ev->is_array()) {
            for (const auto &x : ev->a)
                if (x.is_string() && x.s == v.s)
                    return "";
            return "expected one of " + dump_json(*ev);
        }
        return "";
    }
    if (type == "integer") {
        if (!v.is_exact_int())
            return bad();
        return "";
    }
    if (type == "number") {
        if (!v.is_number())
            return bad();
        return "";
    }
    if (type == "boolean") {
        if (!v.is_bool())
            return bad();
        return "";
    }
    if (type == "array") {
        if (!v.is_array() || v.a.size() > 256)
            return bad();
        const Json *items = s.find("items");
        if (items) {
            for (const auto &x : v.a) {
                if (std::string e = validate_schema(x, *items); !e.empty())
                    return e;
            }
        }
        return "";
    }
    if (type == "object") {
        if (!v.is_object())
            return bad();
        if (const Json *req = s.find("required"); req && req->is_array()) {
            for (const auto &rk : req->a) {
                if (rk.is_string() && !v.has(rk.s))
                    return "missing " + rk.s;
            }
        }
        if (const Json *props = s.find("properties"); props && props->is_object()) {
            for (const auto &[k, val] : v.o) {
                const Json *ps = props->find(k);
                if (!ps)
                    return "unknown field " + k;
                if (std::string e = validate_schema(val, *ps); !e.empty())
                    return k + ": " + e;
            }
        }
        return "";
    }
    return "";
}

class McpServer {
  public:
    struct PendingEditorCall {
        std::string id;
        std::string tool;
        Json args;
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        Json result;
        std::string error;
    };

  private:
    struct Activation {
        std::string key;
        std::optional<Registration> config;
    };

    struct Session {
        std::string id;
        std::string label;
        std::string key;
        std::string access = "edit";
        bool initialized = false;
        std::string last_error;
        std::atomic<bool> cancelled{false};
    };

    struct HttpRequest {
        std::string method;
        std::string target;
        std::unordered_map<std::string, std::string> headers;
        std::string body;
        bool close_after = false;
    };

    std::string root_;
    std::string engine_;
    std::string url_;
    uint16_t port_ = 0;

    TcpListener listener_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};

    std::mutex mu_;
    std::mutex mutation_mu_;
    std::mutex config_mu_;
    std::unordered_map<std::string, std::shared_ptr<Activation>> active_;
    std::unordered_map<std::string, std::shared_ptr<Session>> sessions_;
    std::shared_ptr<ManagedGame> game_;
    std::shared_ptr<LogBuffer> logs_ = std::make_shared<LogBuffer>();

    std::mutex bridge_mu_;
    std::deque<Json> events_;
    std::deque<std::shared_ptr<PendingEditorCall>> editor_queue_;
    std::unordered_map<std::string, std::shared_ptr<PendingEditorCall>> plugin_pending_;

    struct Worker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
        std::shared_ptr<SocketConn> conn;
    };

    std::thread accept_thread_;
    std::mutex workers_mu_;
    std::vector<Worker> workers_;

    void reap_workers_locked() {
        for (auto it = workers_.begin(); it != workers_.end();) {
            if (it->done->load()) {
                if (it->thread.joinable())
                    it->thread.join();
                it = workers_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void emit_event(Json ev) {
        std::lock_guard<std::mutex> g(bridge_mu_);
        events_.push_back(std::move(ev));
    }

    void report_client_status(const std::shared_ptr<Session> &s, const std::string &message) {
        bool changed = false;
        {
            std::lock_guard<std::mutex> g(mu_);
            if (s->last_error != message) {
                s->last_error = message;
                changed = true;
            }
        }
        if (changed)
            emit_event(Json::object({{"event", "client_status"}, {"id", s->id}, {"message", message}}));
    }

    // Must be called with mu_ held.
    bool authorized_locked(const std::string &label, const std::string &key) const {
        auto it = active_.find(label);
        return it != active_.end() && it->second && !key.empty() && it->second->key == key;
    }

    // Returns matching profile label if bearer token matches an active profile.
    std::optional<std::string> authenticate_bearer(std::string_view auth_header) {
        constexpr std::string_view prefix = "Bearer ";
        if (!auth_header.starts_with(prefix))
            return std::nullopt;
        std::string_view token = auth_header.substr(prefix.size());
        if (!is_valid_activation_key(token))
            return std::nullopt;
        std::lock_guard<std::mutex> g(mu_);
        for (const auto &[label, act] : active_) {
            if (act && !act->key.empty() && act->key == token)
                return label;
        }
        return std::nullopt;
    }

    Json editor_call(const std::string &tool, const Json &args, const std::atomic<bool> &cancel,
                     bool via_plugin = false) {
        auto call = std::make_shared<PendingEditorCall>();
        call->id = random_hex(12);
        call->tool = tool;
        call->args = args;
        {
            std::lock_guard<std::mutex> g(bridge_mu_);
            if (stopping_.load())
                throw std::runtime_error("server stopped");
            if (via_plugin) {
                plugin_pending_[call->id] = call;
                events_.push_back(Json::object({{"id", call->id}, {"tool", tool}, {"args", args}}));
            } else {
                editor_queue_.push_back(call);
            }
        }
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
        std::unique_lock<std::mutex> lk(call->mu);
        while (!call->done) {
            if (cancel.load() || stopping_.load()) {
                if (via_plugin) {
                    std::lock_guard<std::mutex> g(bridge_mu_);
                    plugin_pending_.erase(call->id);
                }
                throw std::runtime_error("cancelled");
            }
            if (call->cv.wait_for(lk, std::chrono::milliseconds(50)) == std::cv_status::timeout &&
                std::chrono::steady_clock::now() >= deadline) {
                if (via_plugin) {
                    std::lock_guard<std::mutex> g(bridge_mu_);
                    plugin_pending_.erase(call->id);
                }
                throw std::runtime_error("editor request timed out");
            }
        }
        if (!call->error.empty())
            throw std::runtime_error(call->error);
        if (!call->result.is_object())
            throw std::runtime_error("missing bridge result");
        return call->result;
    }

    Json start_game(const Json &a, const std::atomic<bool> &cancel) {
        std::string scene = a.str("scene");
        if (!scene.empty() && !scene.ends_with(".tscn") && !scene.ends_with(".scn"))
            throw std::runtime_error("expected .tscn or .scn");
        (void)editor_call("check_run", a, cancel);
        std::shared_ptr<ManagedGame> next;
        {
            std::lock_guard<std::mutex> g(mu_);
            if (game_)
                throw std::runtime_error("stop current game first");
            auto weak_self = this;
            next = std::make_shared<ManagedGame>(logs_, [weak_self]() {
                std::shared_ptr<ManagedGame> old;
                {
                    std::lock_guard<std::mutex> lg(weak_self->mu_);
                    old = weak_self->game_;
                    weak_self->game_.reset();
                }
                if (old && !weak_self->stopping_.load())
                    weak_self->emit_event(Json::object({{"event", "game"}, {"playing", false}}));
            });
            next->start(engine_, root_, scene, a.flag("headless"));
            game_ = next;
        }
        emit_event(Json::object({{"event", "game"}, {"playing", true}}));
        return Json::object({{"pid", next->pid()}, {"launched", true}});
    }

    void stop_game_sync() {
        std::shared_ptr<ManagedGame> g;
        {
            std::lock_guard<std::mutex> lk(mu_);
            g = game_;
            game_.reset();
        }
        if (g) {
            g->stop();
            if (!stopping_.load())
                emit_event(Json::object({{"event", "game"}, {"playing", false}}));
        }
    }

    Json runtime_call(const std::string &name, const Json &a, const std::atomic<bool> &cancel) {
        std::shared_ptr<ManagedGame> g;
        {
            std::lock_guard<std::mutex> lk(mu_);
            g = game_;
        }
        if (!g)
            throw std::runtime_error("no managed game running, check diagnostics");
        return g->request(name, a, cancel);
    }

    Json dispatch_tool(const std::shared_ptr<Session> &s, const std::string &name, const Json &a) {
        const ToolDef *def = nullptr;
        for (const auto &t : tool_catalog()) {
            if (name == t.name) {
                def = &t;
                break;
            }
        }
        if (!def)
            throw std::runtime_error("unknown tool: " + name);
        if (std::string err = validate_schema(a, tool_schemas().at(name)); !err.empty())
            throw std::runtime_error(err);
        std::string action = a.str("action");
        bool is_read = def->read || (name == "script" && action == "read") ||
                       (name == "project_settings" && (action == "get" || action == "list")) ||
                       (name == "input_map" && action == "list") ||
                       (name == "editor_view" && action == "capture") ||
                       (name == "manage_resource" && action == "inspect");
        std::unique_lock<std::mutex> mut_lk(mutation_mu_, std::defer_lock);
        if (!is_read && name != "stop_game")
            mut_lk.lock();

        std::string access;
        {
            std::lock_guard<std::mutex> g(mu_);
            access = s->access;
        }
        if (access != "edit" && !(is_read && access == "read"))
            throw std::runtime_error("access " + access + ": grant permission in Godot MCP panel");
        if (s->cancelled.load() || stopping_.load())
            throw std::runtime_error("cancelled");
        validate_paths(root_, a);

        auto ed_cb = [&](const std::string &tool, const Json &args) {
            return editor_call(tool, args, s->cancelled);
        };
        if (name == "search_project")
            return search_project(root_, a);
        if (name == "script")
            return script_tool(root_, a, ed_cb);
        if (name == "validate_script" || name == "project_cli")
            return cli_tool(root_, engine_, name, a, s->cancelled, ed_cb);
        if (name == "run_game")
            return start_game(a, s->cancelled);
        if (name == "stop_game") {
            stop_game_sync();
            return Json::object({{"stopped", true}});
        }
        if (name == "get_diagnostics") {
            if (a.str("source") != "editor")
                return logs_->query(a.flag("errors_only"), a.num("limit", 100));
            return editor_call("get_diagnostics", a, s->cancelled, true);
        }
        if (name == "pause_game" || name == "send_input" || name == "run_test_sequence" ||
            name == "capture_game" || name == "inspect_runtime")
            return runtime_call(name, a, s->cancelled);
        return editor_call(name, a, s->cancelled);
    }

    static std::string http_response(int code, const char *reason, std::string_view body,
                                     const std::vector<std::pair<std::string, std::string>> &extra = {}) {
        std::string out = "HTTP/1.1 " + std::to_string(code) + " " + reason + "\r\n";
        if (!body.empty())
            out += "Content-Type: application/json\r\n";
        out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        out += "Cache-Control: no-store\r\n";
        for (const auto &[k, v] : extra)
            out += k + ": " + v + "\r\n";
        out += "\r\n";
        out.append(body.data(), body.size());
        return out;
    }

    static bool read_http_request(SocketConn &conn, std::string &buf, HttpRequest &req) {
        req = {};
        auto fill = [&]() -> bool {
            char chunk[8192];
            int n = conn.read_some(chunk, sizeof(chunk));
            if (n <= 0)
                return false;
            buf.append(chunk, static_cast<size_t>(n));
            return true;
        };
        size_t hdr_end = std::string::npos;
        while ((hdr_end = buf.find("\r\n\r\n")) == std::string::npos) {
            if (buf.size() > 65536 || !fill())
                return false;
        }
        std::string head = buf.substr(0, hdr_end);
        buf.erase(0, hdr_end + 4);

        size_t line_end = head.find("\r\n");
        std::string first = head.substr(0, line_end);
        size_t sp1 = first.find(' ');
        size_t sp2 = (sp1 == std::string::npos) ? std::string::npos : first.find(' ', sp1 + 1);
        if (sp1 == std::string::npos || sp2 == std::string::npos)
            return false;
        req.method = first.substr(0, sp1);
        req.target = first.substr(sp1 + 1, sp2 - sp1 - 1);
        std::string version = first.substr(sp2 + 1);
        if (version == "HTTP/1.0")
            req.close_after = true;

        size_t pos = (line_end == std::string::npos) ? head.size() : line_end + 2;
        while (pos < head.size()) {
            size_t nl = head.find("\r\n", pos);
            std::string line =
                head.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = (nl == std::string::npos) ? head.size() : nl + 2;
            size_t colon = line.find(':');
            if (colon == std::string::npos)
                continue;
            std::string k = ascii_lower(line.substr(0, colon));
            std::string v = line.substr(colon + 1);
            size_t vs = v.find_first_not_of(" \t");
            size_t ve = v.find_last_not_of(" \t");
            v = (vs == std::string::npos) ? "" : v.substr(vs, ve - vs + 1);
            req.headers[std::move(k)] = std::move(v);
        }
        if (auto it = req.headers.find("connection");
            it != req.headers.end() && ascii_lower(it->second).find("close") != std::string::npos)
            req.close_after = true;

        if (auto it = req.headers.find("transfer-encoding");
            it != req.headers.end() &&
            ascii_lower(it->second).find("chunked") != std::string::npos) {
            for (;;) {
                size_t crlf = std::string::npos;
                while ((crlf = buf.find("\r\n")) == std::string::npos) {
                    if (buf.size() > 1024 || !fill())
                        return false;
                }
                std::string sz_str = buf.substr(0, crlf);
                if (size_t semi = sz_str.find(';'); semi != std::string::npos)
                    sz_str.resize(semi);
                size_t chunk_len = 0;
                try {
                    chunk_len = std::stoull(sz_str, nullptr, 16);
                } catch (...) {
                    return false;
                }
                buf.erase(0, crlf + 2);
                if (chunk_len == 0) {
                    // Drain trailing CRLF / optional trailers.
                    while (buf.size() < 2) {
                        if (!fill())
                            return false;
                    }
                    if (buf.starts_with("\r\n"))
                        buf.erase(0, 2);
                    else {
                        size_t tend = std::string::npos;
                        while ((tend = buf.find("\r\n\r\n")) == std::string::npos) {
                            if (buf.size() > 16384 || !fill())
                                return false;
                        }
                        buf.erase(0, tend + 4);
                    }
                    break;
                }
                if (req.body.size() + chunk_len > kMaxHttpBody)
                    return false;
                while (buf.size() < chunk_len + 2) {
                    if (!fill())
                        return false;
                }
                req.body.append(buf, 0, chunk_len);
                if (buf[chunk_len] != '\r' || buf[chunk_len + 1] != '\n')
                    return false;
                buf.erase(0, chunk_len + 2);
            }
        } else if (auto cl = req.headers.find("content-length"); cl != req.headers.end()) {
            size_t len = 0;
            try {
                len = std::stoull(cl->second);
            } catch (...) {
                return false;
            }
            if (len > kMaxHttpBody)
                return false;
            while (buf.size() < len) {
                if (!fill())
                    return false;
            }
            req.body.assign(buf, 0, len);
            buf.erase(0, len);
        }
        return true;
    }

    void handle_connection(SocketConn &conn) {
        conn.set_timeout(130);
        std::string buf;
        const std::string allowed_host_ip = "127.0.0.1:" + std::to_string(port_);
        const std::string allowed_host_name = "localhost:" + std::to_string(port_);
        while (!stopping_.load()) {
            HttpRequest req;
            if (!read_http_request(conn, buf, req))
                break;

            auto send_and_check = [&](std::string resp) {
                if (!conn.write_all(resp))
                    req.close_after = true;
            };

            // DNS-rebinding and browser CSRF protection.
            auto host_it = req.headers.find("host");
            if (host_it == req.headers.end() ||
                (ascii_lower(host_it->second) != allowed_host_ip &&
                 ascii_lower(host_it->second) != allowed_host_name)) {
                send_and_check(http_response(403, "Forbidden", R"({"error":"invalid host"})"));
                break;
            }
            if (auto orig = req.headers.find("origin");
                orig != req.headers.end() && !orig->second.empty()) {
                send_and_check(http_response(403, "Forbidden", R"({"error":"origin rejected"})"));
                break;
            }
            if (req.target != "/mcp" && req.target != "/mcp/") {
                send_and_check(http_response(404, "Not Found", R"({"error":"not found"})"));
                if (req.close_after)
                    break;
                continue;
            }

            // Require per-profile Bearer activation key on all MCP requests.
            auto auth_it = req.headers.find("authorization");
            auto label_opt = (auth_it == req.headers.end())
                                 ? std::nullopt
                                 : authenticate_bearer(auth_it->second);
            if (!label_opt.has_value()) {
                send_and_check(http_response(
                    403, "Forbidden",
                    R"({"error":"select client and start it from the Godot MCP dashboard"})"));
                if (req.close_after)
                    break;
                continue;
            }
            const std::string label = *label_opt;
            const std::string token = auth_it->second.substr(7);

            if (req.method == "GET") {
                send_and_check(http_response(405, "Method Not Allowed", "",
                                             {{"Allow", "POST, DELETE"}}));
                if (req.close_after)
                    break;
                continue;
            }

            std::string sid;
            if (auto sit = req.headers.find("mcp-session-id"); sit != req.headers.end())
                sid = sit->second;

            if (req.method == "DELETE") {
                std::shared_ptr<Session> removed;
                {
                    std::lock_guard<std::mutex> g(mu_);
                    auto it = sessions_.find(sid);
                    if (it != sessions_.end() && it->second->label == label &&
                        it->second->key == token) {
                        removed = it->second;
                        removed->cancelled.store(true);
                        sessions_.erase(it);
                    }
                }
                if (!removed) {
                    send_and_check(
                        http_response(404, "Not Found", R"({"error":"unknown session"})"));
                } else {
                    emit_event(Json::object({{"event", "disconnect"}, {"id", removed->id}}));
                    send_and_check(http_response(204, "No Content", ""));
                }
                if (req.close_after)
                    break;
                continue;
            }

            if (req.method != "POST") {
                send_and_check(http_response(405, "Method Not Allowed", "",
                                             {{"Allow", "POST, DELETE"}}));
                if (req.close_after)
                    break;
                continue;
            }

            Json rpc;
            try {
                rpc = parse_json(req.body);
                if (!rpc.is_object())
                    throw std::runtime_error("expected object");
            } catch (...) {
                if (!sid.empty()) {
                    std::shared_ptr<Session> s;
                    {
                        std::lock_guard<std::mutex> g(mu_);
                        if (auto it = sessions_.find(sid); it != sessions_.end())
                            s = it->second;
                    }
                    if (s)
                        report_client_status(s, "Invalid JSON from client");
                }
                Json err = Json::object({{"jsonrpc", "2.0"},
                                         {"id", nullptr},
                                         {"error", Json::object({{"code", -32700},
                                                                 {"message", "invalid JSON"}})}});
                send_and_check(http_response(400, "Bad Request", dump_json(err)));
                if (req.close_after)
                    break;
                continue;
            }

            const Json *id_field = rpc.find("id");
            std::string method = rpc.str("method");
            Json params = Json::object();
            if (const Json *pf = rpc.find("params"); pf && pf->is_object())
                params = *pf;

            // JSON-RPC notifications (no "id") return 202 Accepted.
            if (!id_field) {
                if (!sid.empty()) {
                    bool ok = false;
                    {
                        std::lock_guard<std::mutex> g(mu_);
                        auto it = sessions_.find(sid);
                        ok = (it != sessions_.end() && it->second->label == label &&
                              it->second->key == token && authorized_locked(label, token));
                    }
                    if (!ok) {
                        send_and_check(
                            http_response(404, "Not Found", R"({"error":"session expired"})"));
                        if (req.close_after)
                            break;
                        continue;
                    }
                }
                send_and_check(http_response(202, "Accepted", ""));
                if (req.close_after)
                    break;
                continue;
            }

            Json resp = Json::object({{"jsonrpc", "2.0"}, {"id", *id_field}});
            std::string resp_sid = sid;

            if (method == "initialize") {
                std::string version = params.str("protocolVersion");
                if (version != "2024-11-05" && version != "2025-03-26" &&
                    version != "2025-06-18" && version != "2025-11-25")
                    version = "2025-11-25";

                auto s = std::make_shared<Session>();
                s->id = random_hex(12);
                s->label = label;
                s->key = token;
                s->access = "edit";
                s->initialized = true;
                {
                    std::lock_guard<std::mutex> g(mu_);
                    if (!authorized_locked(label, token)) {
                        send_and_check(http_response(
                            403, "Forbidden",
                            R"({"error":"select client and start it from the Godot MCP dashboard"})"));
                        if (req.close_after)
                            break;
                        continue;
                    }
                    sessions_[s->id] = s;
                }
                resp_sid = s->id;

                std::string cname, cver;
                if (const Json *ci = params.find("clientInfo"); ci && ci->is_object()) {
                    cname = ci->str("name").substr(0, 64);
                    cver = ci->str("version").substr(0, 32);
                }
                emit_event(Json::object({{"event", "connect"}, {"id", s->id}, {"label", s->label}}));
                emit_event(Json::object({{"event", "initialized"},
                                         {"id", s->id},
                                         {"access", s->access},
                                         {"name", cname},
                                         {"version", cver}}));
                resp.set(
                    "result",
                    Json::object(
                        {{"protocolVersion", version},
                         {"capabilities", Json::object({{"tools", Json::object()}})},
                         {"serverInfo",
                          Json::object({{"name", "godot-mcp"}, {"version", kServerVersion}})},
                         {"instructions",
                          "Read editor state before edits. Save before launching. Use res:// paths and relative node paths."}}));
                send_and_check(http_response(200, "OK", dump_json(resp),
                                             {{"Mcp-Session-Id", resp_sid}}));
                if (req.close_after)
                    break;
                continue;
            }

            // All post-initialize requests require a live session belonging to this profile.
            std::shared_ptr<Session> s;
            {
                std::lock_guard<std::mutex> g(mu_);
                auto it = sessions_.find(sid);
                if (it != sessions_.end() && it->second->label == label &&
                    it->second->key == token && authorized_locked(label, token))
                    s = it->second;
            }
            if (!s) {
                send_and_check(
                    http_response(404, "Not Found", R"({"error":"unknown or closed session"})"));
                if (req.close_after)
                    break;
                continue;
            }

            if (method == "ping") {
                resp.set("result", Json::object());
            } else if (method == "tools/list") {
                Json list = Json::array();
                const auto &schemas = tool_schemas();
                for (const auto &t : tool_catalog()) {
                    list.push(Json::object({{"name", t.name},
                                            {"description", t.description},
                                            {"inputSchema", schemas.at(t.name)}}));
                }
                resp.set("result", Json::object({{"tools", std::move(list)}}));
            } else if (method == "tools/call") {
                std::string tname = params.str("name");
                Json args = Json::object();
                if (const Json *af = params.find("arguments"); af && af->is_object())
                    args = *af;
                try {
                    Json v = dispatch_tool(s, tname, args);
                    report_client_status(s, "");
                    Json content = Json::array();
                    if (Json *imgs = v.find("images"); imgs && imgs->is_array()) {
                        for (const auto &img : imgs->a) {
                            content.push(Json::object({{"type", "image"},
                                                       {"mimeType", "image/png"},
                                                       {"data", img}}));
                        }
                        v.erase("images");
                    }
                    content.push(Json::object({{"type", "text"}, {"text", dump_json(v)}}));
                    resp.set("result", Json::object({{"content", std::move(content)},
                                                     {"structuredContent", std::move(v)}}));
                } catch (const std::exception &e) {
                    bool approved = false;
                    {
                        std::lock_guard<std::mutex> g(mu_);
                        approved = (s->access != "pending");
                    }
                    if (approved) {
                        std::string err_s = e.what();
                        report_client_status(
                            s, tname.substr(0, 64) + ": " + err_s.substr(0, 200));
                    }
                    resp.set("result",
                             Json::object(
                                 {{"isError", true},
                                  {"content", Json::array({Json::object(
                                                  {{"type", "text"}, {"text", e.what()}})})}}));
                }
            } else {
                resp.set("error", Json::object({{"code", -32601}, {"message", "method not found"}}));
            }

            send_and_check(
                http_response(200, "OK", dump_json(resp), {{"Mcp-Session-Id", s->id}}));
            if (req.close_after)
                break;
        }
    }

  public:
    McpServer() = default;
    ~McpServer() { stop(); }

    bool active() const { return running_.load(); }
    uint16_t port() const { return port_; }
    const std::string &url() const { return url_; }

    void start(std::string root, std::string engine) {
        if (running_.load())
            throw std::runtime_error("Already running");
        stopping_.store(false);
        root_ = std::move(root);
        while (root_.size() > 1 && (root_.back() == '/' || root_.back() == '\\'))
            root_.pop_back();
        engine_ = std::move(engine);
        port_ = listener_.bind_loopback();
        url_ = "http://127.0.0.1:" + std::to_string(port_) + "/mcp";
        running_.store(true);
        emit_event(Json::object({{"event", "ready"}, {"url", url_}}));

        accept_thread_ = std::thread([this]() {
            while (!stopping_.load()) {
                SocketConn conn = listener_.accept_client();
                if (!conn.valid() || stopping_.load())
                    break;
                auto shared_conn = std::make_shared<SocketConn>(std::move(conn));
                auto done = std::make_shared<std::atomic<bool>>(false);
                std::lock_guard<std::mutex> g(workers_mu_);
                reap_workers_locked();
                if (stopping_.load()) {
                    shared_conn->shutdown_io();
                    break;
                }
                Worker w;
                w.done = done;
                w.conn = shared_conn;
                w.thread = std::thread([this, shared_conn, done]() {
                    handle_connection(*shared_conn);
                    shared_conn->close();
                    done->store(true);
                });
                workers_.push_back(std::move(w));
            }
        });
    }

    void select_profiles(const std::vector<std::string> &labels) {
        std::lock_guard<std::mutex> cfg_lk(config_mu_);
        std::unordered_map<std::string, bool> wanted;
        for (const auto &l : labels)
            wanted[l] = true;

        std::vector<std::pair<std::string, std::shared_ptr<Activation>>> removed;
        std::vector<std::string> disconnected_ids;
        {
            std::lock_guard<std::mutex> g(mu_);
            for (auto it = active_.begin(); it != active_.end();) {
                if (!wanted[it->first]) {
                    removed.emplace_back(it->first, it->second);
                    it = active_.erase(it);
                } else {
                    ++it;
                }
            }
            for (auto it = sessions_.begin(); it != sessions_.end();) {
                if (!wanted[it->second->label]) {
                    it->second->access = "pending";
                    it->second->cancelled.store(true);
                    disconnected_ids.push_back(it->first);
                    it = sessions_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (const auto &sid : disconnected_ids)
            emit_event(Json::object({{"event", "disconnect"}, {"id", sid}}));
        for (const auto &[label, act] : removed) {
            if (act && act->config.has_value()) {
                std::string err = act->config->restore();
                if (!err.empty())
                    std::fprintf(stderr, "Godot MCP %s: %s\n", label.c_str(), err.c_str());
            }
        }
        for (const auto &label : labels) {
            std::shared_ptr<Activation> act;
            {
                std::lock_guard<std::mutex> g(mu_);
                if (active_.count(label))
                    continue;
                act = std::make_shared<Activation>();
                active_[label] = act;
            }
            std::string key = random_hex(12);
            try {
                Registration reg = register_client(root_, label, url_, key);
                {
                    std::lock_guard<std::mutex> g(mu_);
                    act->key = std::move(key);
                    act->config = std::move(reg);
                }
                emit_event(Json::object({{"event", "registration"},
                                         {"label", label},
                                         {"state", "waiting"},
                                         {"error", ""}}));
            } catch (const std::exception &e) {
                emit_event(Json::object({{"event", "registration"},
                                         {"label", label},
                                         {"state", "error"},
                                         {"error", e.what()}}));
            }
        }
    }

    void handle_control(const Json &msg) {
        if (!running_.load())
            return;
        std::string ctrl = msg.str("control");
        if (ctrl == "stop_game") {
            auto done = std::make_shared<std::atomic<bool>>(false);
            std::lock_guard<std::mutex> g(workers_mu_);
            reap_workers_locked();
            if (!stopping_.load()) {
                Worker w;
                w.done = done;
                w.thread = std::thread([this, done]() {
                    stop_game_sync();
                    done->store(true);
                });
                workers_.push_back(std::move(w));
            }
            return;
        }
        if (ctrl == "select") {
            std::vector<std::string> labels;
            Json echo = Json::array();
            if (const Json *cl = msg.find("clients"); cl && cl->is_array()) {
                for (const auto &v : cl->a) {
                    if (v.is_string()) {
                        labels.push_back(v.s);
                        echo.push(v.s);
                    }
                }
            }
            select_profiles(labels);
            emit_event(Json::object({{"event", "selection"}, {"clients", std::move(echo)}}));
            return;
        }
        std::string id = msg.str("id");
        if (id.empty())
            return;

        // Check if this is a session access/disconnect command.
        std::string acc = msg.str("access");
        if (!acc.empty()) {
            bool emit_acc = false, emit_disc = false;
            {
                std::lock_guard<std::mutex> g(mu_);
                if (auto it = sessions_.find(id); it != sessions_.end()) {
                    auto &s = it->second;
                    if (acc == "read" || acc == "edit" || acc == "pending") {
                        if (authorized_locked(s->label, s->key) && s->initialized) {
                            s->access = acc;
                            emit_acc = true;
                        }
                    } else if (acc == "disconnect") {
                        s->access = "pending";
                        s->cancelled.store(true);
                        sessions_.erase(it);
                        emit_disc = true;
                    }
                }
            }
            if (emit_acc)
                emit_event(Json::object({{"event", "access"}, {"id", id}, {"access", acc}}));
            if (emit_disc)
                emit_event(Json::object({{"event", "disconnect"}, {"id", id}}));
            return;
        }

        // Otherwise, resolve a pending plugin-side tool response (e.g. get_diagnostics).
        std::shared_ptr<PendingEditorCall> call;
        {
            std::lock_guard<std::mutex> g(bridge_mu_);
            auto it = plugin_pending_.find(id);
            if (it != plugin_pending_.end()) {
                call = it->second;
                plugin_pending_.erase(it);
            }
        }
        if (call) {
            std::lock_guard<std::mutex> cg(call->mu);
            call->error = msg.str("error");
            if (const Json *r = msg.find("result"))
                call->result = *r;
            call->done = true;
            call->cv.notify_all();
        }
    }

    // Drains up to max_calls pending editor requests (called on Godot's main thread).
    std::vector<std::shared_ptr<PendingEditorCall>> take_editor_calls(size_t max_calls = 16) {
        std::vector<std::shared_ptr<PendingEditorCall>> batch;
        std::lock_guard<std::mutex> g(bridge_mu_);
        while (!editor_queue_.empty() && batch.size() < max_calls) {
            batch.push_back(std::move(editor_queue_.front()));
            editor_queue_.pop_front();
        }
        return batch;
    }

    static void finish_editor_call(const std::shared_ptr<PendingEditorCall> &call, Json result,
                                   std::string error = "") {
        std::lock_guard<std::mutex> g(call->mu);
        call->result = std::move(result);
        call->error = std::move(error);
        call->done = true;
        call->cv.notify_all();
    }

    std::vector<Json> drain_events() {
        std::vector<Json> out;
        std::lock_guard<std::mutex> g(bridge_mu_);
        while (!events_.empty()) {
            out.push_back(std::move(events_.front()));
            events_.pop_front();
        }
        return out;
    }

    void stop() {
        if (!running_.exchange(false))
            return;
        stopping_.store(true);
        listener_.close();

        // Cancel all active sessions and wake any pending editor/plugin calls.
        {
            std::lock_guard<std::mutex> g(mu_);
            for (auto &[id, s] : sessions_)
                s->cancelled.store(true);
            sessions_.clear();
        }
        {
            std::lock_guard<std::mutex> g(bridge_mu_);
            for (auto &c : editor_queue_)
                finish_editor_call(c, Json(), "server stopped");
            editor_queue_.clear();
            for (auto &[id, c] : plugin_pending_)
                finish_editor_call(c, Json(), "server stopped");
            plugin_pending_.clear();
            events_.clear();
        }

        if (accept_thread_.joinable())
            accept_thread_.join();
        std::vector<Worker> to_join;
        {
            std::lock_guard<std::mutex> g(workers_mu_);
            for (auto &w : workers_) {
                if (w.conn)
                    w.conn->shutdown_io();
            }
            to_join.swap(workers_);
        }
        for (auto &w : to_join)
            if (w.thread.joinable())
                w.thread.join();

        stop_game_sync();
        select_profiles({});
        url_.clear();
        port_ = 0;
    }
};

} // namespace mcp
