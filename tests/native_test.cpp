#include "../native/mcp_server.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace mcp;

namespace {

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        path = std::filesystem::temp_directory_path() / utf8_path("godot-mcp-test-" + random_hex(8));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::string str() const { return path_to_utf8(path); }
};

struct RawHttpReply {
    int status = 0;
    std::unordered_map<std::string, std::string> headers;
    std::string body;
};

RawHttpReply raw_http(uint16_t port, const std::string &request) {
    init_sockets();
#ifdef _WIN32
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    assert(s != INVALID_SOCKET);
#else
    int s = socket(AF_INET, SOCK_STREAM, 0);
    assert(s >= 0);
#endif
    SocketConn conn(s);
    conn.set_timeout(5);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    int r = connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
    assert(r == 0);
    assert(conn.write_all(request));

    std::string raw;
    char buf[4096];
    for (;;) {
        int n = conn.read_some(buf, sizeof(buf));
        if (n <= 0)
            break;
        raw.append(buf, static_cast<size_t>(n));
    }
    size_t sep = raw.find("\r\n\r\n");
    assert(sep != std::string::npos);
    std::string head = raw.substr(0, sep);
    RawHttpReply out;
    out.body = raw.substr(sep + 4);
    size_t nl = head.find("\r\n");
    std::string first = head.substr(0, nl);
    size_t sp1 = first.find(' ');
    assert(sp1 != std::string::npos);
    out.status = std::stoi(first.substr(sp1 + 1, 3));
    size_t pos = (nl == std::string::npos) ? head.size() : nl + 2;
    while (pos < head.size()) {
        size_t end = head.find("\r\n", pos);
        std::string line = head.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = (end == std::string::npos) ? head.size() : end + 2;
        size_t c = line.find(':');
        if (c == std::string::npos)
            continue;
        std::string k = ascii_lower(line.substr(0, c));
        std::string v = line.substr(c + 1);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
            v.erase(v.begin());
        out.headers[k] = v;
    }
    return out;
}

void test_catalog() {
    std::set<std::string> seen;
    const auto &schemas = tool_schemas();
    for (const auto &t : tool_catalog()) {
        assert(std::string(t.name).size() > 0);
        assert(seen.insert(t.name).second);
        std::string dumped = dump_json(schemas.at(t.name));
        assert(!dumped.empty());
    }
    assert(seen.size() == 23);
    std::vector<Json> bads = {
        Json::object({{"revision", "v"}}),
        Json::object({{"revision", "v"},
                      {"operations", Json::array({Json::object({{"op", "unknown"}})})}}),
        Json::object({{"revision", "v"},
                      {"operations", Json::array({Json::object({{"op", "set"}, {"path", true}})})}}),
    };
    for (const auto &bad : bads)
        assert(!validate_schema(bad, schemas.at("apply_scene_changes")).empty());
}

void test_confinement() {
    TempDir tmp;
    TempDir ext;
#ifndef _WIN32
    std::filesystem::create_directory_symlink(ext.path, tmp.path / "external");
#endif
    std::vector<std::string> bads = {
        "res://../test.gd",
        "res://.godot/a.gd",
        "res://addons/godot_mcp/plugin.gd",
        "/tmp/test",
        "res://a/../b.gd",
        "res://C:/escape.gd",
        "res://levels\\outside.gd",
        "res://levels/test.gd:stream",
        "res://levels./script.gd",
        "res://levels /script.gd",
        "res://Addons/Godot_MCP/plugin.gd",
        "res://addons/godot_mcp",
    };
#ifndef _WIN32
    bads.push_back("res://external/file.gd");
#endif
    for (const auto &b : bads) {
        bool threw = false;
        try {
            (void)resolve_local(tmp.str(), b);
        } catch (const std::exception &) {
            threw = true;
        }
        assert(threw);
    }
}

void test_conflict_and_recovery() {
    TempDir tmp;
    Json a = Json::object({{"path", "res://test.gd"}, {"action", "create"}, {"text", "extends Node"}});
    Json v = script_tool(tmp.str(), a, nullptr);
    assert(!v.str("revision").empty());

    a.set("action", "replace");
    a.set("old", "Node");
    a.set("text", "Node2D");
    a.set("revision", v.str("revision"));
    Json changed = script_tool(tmp.str(), a, nullptr);
    assert(changed.str("revision") != v.str("revision"));

    bool stale_rejected = false;
    try {
        (void)script_tool(tmp.str(), a, nullptr);
    } catch (const std::exception &) {
        stale_rejected = true;
    }
    assert(stale_rejected);

    a.set("action", "restore");
    a.set("revision", changed.str("revision"));
    Json restored = script_tool(tmp.str(), a, nullptr);
    assert(restored.str("revision") == v.str("revision"));
}

void test_per_client_setup() {
    const std::string url = "http://127.0.0.1:43210/mcp";
    for (const auto &[label, rel] : client_files()) {
        TempDir tmp;
        auto full = tmp.path / utf8_path(rel);
        mkdir_all_mode(full.parent_path(), true);
        std::string orig = "# Existing notes\n[mcp_servers.other]\ncommand = \"other\"\n";
        if (label != "Codex")
            orig = R"({"number":9007199254740993,"mcpServers":{"other":{"command":"a"}},"servers":{"extra":{"command":"b"}}})";
        atomic_write_file(full, orig);

        std::string key = random_hex(12);
        Registration reg = register_client(tmp.str(), label, url, key);
        std::string before = read_file_bytes(full);
        assert(before.find(url) != std::string::npos);
        assert(before.find(key) != std::string::npos);
        if (label == "Antigravity")
            assert(before.find("\"serverUrl\"") != std::string::npos);
        if (label == "VS Code")
            assert(before.find("\"servers\"") != std::string::npos);

        // Idempotent re-registration with same key produces identical bytes.
        (void)register_client(tmp.str(), label, url, key);
        assert(read_file_bytes(full) == before);

        // Other client files remain untouched.
        for (const auto &[other, orel] : client_files()) {
            if (other != label)
                assert(!std::filesystem::exists(tmp.path / utf8_path(orel)));
        }

        assert(reg.restore().empty());
        std::string after = read_file_bytes(full);
        if (label == "Codex") {
            assert(after == orig);
        } else {
            assert(after.find("9007199254740993") != std::string::npos);
            assert(after.find("other") != std::string::npos);
            assert(after.find("extra") != std::string::npos);
            assert(after.find(url) == std::string::npos);
        }
    }
}

void test_setup_rejects_conflicts() {
    TempDir tmp;
    const std::string url = "http://127.0.0.1:43210/mcp";
    std::vector<std::string> bad_json = {
        R"({"mcpServers":{"godot":{"command":"existing"}}})",
        R"({"mcpServers":0,"mcpServers":{}})",
        R"({"mcpServers":null})",
        R"({bad)",
    };
    for (const auto &input : bad_json) {
        auto p = tmp.path / ".mcp.json";
        atomic_write_file(p, input);
        bool threw = false;
        try {
            (void)register_client(tmp.str(), "Claude Code", url, random_hex(12));
        } catch (const std::exception &) {
            threw = true;
        }
        assert(threw);
        assert(read_file_bytes(p) == input);
    }
#ifndef _WIN32
    TempDir ext;
    std::filesystem::create_directory_symlink(ext.path, tmp.path / ".cursor");
    bool symlink_rejected = false;
    try {
        (void)register_client(tmp.str(), "Cursor", url, random_hex(12));
    } catch (const std::exception &) {
        symlink_rejected = true;
    }
    assert(symlink_rejected);
#endif
    mkdir_all_mode(tmp.path / ".codex", true);
    atomic_write_file(tmp.path / ".codex/config.toml", "[mcp_servers.godot]\ncommand = 'other'\n");
    bool toml_rejected = false;
    try {
        (void)register_client(tmp.str(), "Codex", url, random_hex(12));
    } catch (const std::exception &) {
        toml_rejected = true;
    }
    assert(toml_rejected);
}

void test_preserve_concurrent_changes() {
    TempDir tmp;
    const std::string url = "http://127.0.0.1:43210/mcp";
    for (const auto &[label, _] : client_files()) {
        Registration r = register_client(tmp.str(), label, url, random_hex(12));
        std::string changed = r.installed + "\n";
        atomic_write_file(r.path, changed);
        assert(!r.restore().empty());
        assert(read_file_bytes(r.path) == changed);
    }
}

void test_nested_paths_and_search() {
    TempDir tmp;
    std::string path = "res://levels/space room/玩家.gd";
    Json created =
        script_tool(tmp.str(),
                    Json::object({{"path", path}, {"action", "create"}, {"text", "extends Node"}}),
                    nullptr);
    assert(created.str("path") == path);
    for (const char *d : {"addons/godot_mcp", "builds", ".godot"}) {
        auto dir = tmp.path / utf8_path(d);
        mkdir_all_mode(dir, false);
        atomic_write_file(dir / "generated.gd", "extends Node");
    }
    for (const auto &q : {Json::object({{"extension", "gd"}}),
                          Json::object({{"mode", "references"}, {"query", "extends"}}),
                          Json::object({{"path", "res://levels/space room"}})}) {
        Json res = search_project(tmp.str(), q);
        const Json *matches = res.find("matches");
        assert(matches && matches->is_array() && matches->a.size() == 1);
        assert(matches->a[0].str("path") == path);
    }
}

void test_streamable_http_protocol() {
    TempDir tmp;
    atomic_write_file(tmp.path / "project.godot", "config_version=5\n");
    McpServer srv;
    srv.start(tmp.str(), "godot");
    uint16_t port = srv.port();
    assert(port > 0);
    srv.select_profiles({"Cursor"});

    // Read bearer token written into .cursor/mcp.json.
    Json cfg = parse_json(read_file_bytes(tmp.path / ".cursor/mcp.json"));
    const Json *godot_entry = cfg.find("mcpServers")->find("godot");
    assert(godot_entry->str("url") == srv.url());
    std::string auth = godot_entry->find("headers")->str("Authorization");
    assert(auth.starts_with("Bearer "));

    // 1. DNS rebinding host rejection -> 403.
    auto bad_host = raw_http(port, "POST /mcp HTTP/1.1\r\nHost: evil.example\r\nAuthorization: " +
                                       auth + "\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
    assert(bad_host.status == 403);

    // 2. Browser Origin rejection -> 403.
    auto bad_origin = raw_http(port, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                         "\r\nOrigin: https://evil.example\r\nAuthorization: " +
                                         auth + "\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
    assert(bad_origin.status == 403);

    // 3. Missing / wrong bearer token -> 403.
    auto bad_auth = raw_http(port, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                       "\r\nAuthorization: Bearer 000000000000000000000000\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
    assert(bad_auth.status == 403);

    // 4. GET /mcp -> 405 Method Not Allowed with Allow: POST, DELETE.
    auto get_r = raw_http(port, "GET /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                    "\r\nAuthorization: " + auth + "\r\nConnection: close\r\n\r\n");
    assert(get_r.status == 405);
    assert(get_r.headers["allow"].find("POST") != std::string::npos);

    // 5. POST initialize -> 200 with Mcp-Session-Id.
    std::string init_body =
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","clientInfo":{"name":"Cursor","version":"1.0"}}})";
    auto init_r = raw_http(port, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                     "\r\nAuthorization: " + auth + "\r\nContent-Length: " +
                                     std::to_string(init_body.size()) +
                                     "\r\nConnection: close\r\n\r\n" + init_body);
    assert(init_r.status == 200);
    std::string sid = init_r.headers["mcp-session-id"];
    assert(is_valid_activation_key(sid));
    Json init_json = parse_json(init_r.body);
    assert(init_json.find("result")->find("serverInfo")->str("version") == kServerVersion);

    // 6. Notification -> 202 Accepted.
    std::string notif = R"({"jsonrpc":"2.0","method":"notifications/initialized"})";
    auto notif_r = raw_http(port, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                      "\r\nAuthorization: " + auth + "\r\nMcp-Session-Id: " + sid +
                                      "\r\nContent-Length: " + std::to_string(notif.size()) +
                                      "\r\nConnection: close\r\n\r\n" + notif);
    assert(notif_r.status == 202);

    // 7. Chunked tools/list -> 200 with all 23 tools.
    std::string list_body = R"({"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}})";
    std::ostringstream chunked;
    chunked << std::hex << list_body.size() << "\r\n" << list_body << "\r\n0\r\n\r\n";
    auto list_r = raw_http(port, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                     "\r\nAuthorization: " + auth + "\r\nMcp-Session-Id: " + sid +
                                     "\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n" +
                                     chunked.str());
    assert(list_r.status == 200);
    Json list_json = parse_json(list_r.body);
    assert(list_json.find("result")->find("tools")->a.size() == 23);

    // 8. Access control: set to read-only, then try a write tool -> isError: true.
    srv.handle_control(Json::object({{"id", sid}, {"access", "read"}}));
    std::string write_body =
        R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"project_settings","arguments":{"action":"set","key":"a/b","value":true}}})";
    auto write_r = raw_http(port, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                      "\r\nAuthorization: " + auth + "\r\nMcp-Session-Id: " + sid +
                                      "\r\nContent-Length: " + std::to_string(write_body.size()) +
                                      "\r\nConnection: close\r\n\r\n" + write_body);
    assert(write_r.status == 200);
    assert(parse_json(write_r.body).find("result")->flag("isError"));

    // 9. DELETE /mcp terminates session -> subsequent POST gets 404.
    auto del_r = raw_http(port, "DELETE /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                    "\r\nAuthorization: " + auth + "\r\nMcp-Session-Id: " + sid +
                                    "\r\nConnection: close\r\n\r\n");
    assert(del_r.status == 204);
    auto after_del = raw_http(port, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                        "\r\nAuthorization: " + auth + "\r\nMcp-Session-Id: " +
                                        sid + "\r\nContent-Length: " +
                                        std::to_string(list_body.size()) +
                                        "\r\nConnection: close\r\n\r\n" + list_body);
    assert(after_del.status == 404);

    // 10. Stopping server cleans up temporary client config.
    srv.stop();
    assert(!std::filesystem::exists(tmp.path / ".cursor/mcp.json"));
}

} // namespace

int main() {
    test_catalog();
    test_confinement();
    test_conflict_and_recovery();
    test_per_client_setup();
    test_setup_rejects_conflicts();
    test_preserve_concurrent_changes();
    test_nested_paths_and_search();
    test_streamable_http_protocol();
    std::cout << "All native C++ unit tests passed\n";
    return 0;
}
