#pragma once
#include "json.h"
#include "platform.h"
#include "sha256.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mcp {

using EditorCallback = std::function<Json(const std::string &tool, const Json &args)>;

inline std::string ascii_lower(std::string_view s) {
    std::string out(s);
    for (char &c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

inline bool is_addon_path(std::string_view p) {
    constexpr std::string_view dir = "addons/godot_mcp";
    if (p.size() < dir.size())
        return false;
    for (size_t i = 0; i < dir.size(); i++) {
        if (std::tolower(static_cast<unsigned char>(p[i])) != dir[i])
            return false;
    }
    return p.size() == dir.size() || p[dir.size()] == '/';
}

inline std::string resolve_local(const std::string &root, const std::string &path) {
    constexpr std::string_view prefix = "res://";
    if (!path.starts_with(prefix))
        throw std::runtime_error("expected a local res:// project path: \"" + path + "\"");
    std::string p = path.substr(prefix.size());
    if (p.empty() || p == "." || p.front() == '/' || p.back() == '/')
        throw std::runtime_error("expected a local res:// project path: \"" + path + "\"");
    for (char c : p) {
        if (c == '\\' || c == ':' || c == '\0')
            throw std::runtime_error("expected a local res:// project path: \"" + path + "\"");
    }
    // Split segments and verify canonical local form without "." or "..".
    std::vector<std::string> segs;
    size_t pos = 0;
    while (pos <= p.size()) {
        size_t slash = p.find('/', pos);
        std::string seg =
            p.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (seg.empty() || seg == "." || seg == "..")
            throw std::runtime_error("expected a local res:// project path: \"" + path + "\"");
        segs.push_back(std::move(seg));
        if (slash == std::string::npos)
            break;
        pos = slash + 1;
    }
    if (is_addon_path(p))
        throw std::runtime_error("expected a local res:// project path: \"" + path + "\"");

    std::filesystem::path cur = utf8_path(root);
    for (const auto &s : segs) {
        if (s.front() == '.' || s.back() == '.' || s.back() == ' ')
            throw std::runtime_error("hidden or ambiguous paths excluded");
        cur /= utf8_path(s);
        auto info = lstat_path(cur);
        if (info.exists && info.is_symlink)
            throw std::runtime_error("symlinks excluded");
    }
    return p;
}

inline void validate_paths(const std::string &root, const Json &v) {
    switch (v.kind) {
    case Json::Kind::Object:
        for (const auto &[k, val] : v.o) {
            if (k == "text" || k == "old")
                continue;
            if (k == "resource" || k == "scene") {
                if (!val.is_string())
                    throw std::runtime_error("expected a local res:// project path: \"\"");
                (void)resolve_local(root, val.s);
            }
            validate_paths(root, val);
        }
        break;
    case Json::Kind::Array:
        for (const auto &item : v.a)
            validate_paths(root, item);
        break;
    case Json::Kind::String:
        if (v.s.find('\0') != std::string::npos)
            throw std::runtime_error("embedded NUL excluded");
        if (v.s.starts_with("res://"))
            (void)resolve_local(root, v.s);
        break;
    default:
        break;
    }
}

inline std::string file_ext(std::string_view p) {
    size_t slash = p.rfind('/');
    size_t dot = p.rfind('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
        return "";
    return std::string(p.substr(dot));
}

inline Json search_project(const std::string &root, const Json &a) {
    std::string mode = a.str("mode");
    std::string q = ascii_lower(a.str("query"));
    std::string ext = a.str("extension");
    if (!ext.empty() && ext.front() != '.')
        ext = "." + ext;
    int limit = std::clamp(a.num("limit", 60), 1, 500);
    int skip = std::max(0, a.num("offset", 0));

    Json matches = Json::array();
    auto add = [&](Json item) -> bool {
        if (skip > 0) {
            skip--;
            return false;
        }
        matches.push(std::move(item));
        return static_cast<int>(matches.a.size()) >= limit;
    };

    std::filesystem::path base = utf8_path(root);
    std::filesystem::path walk_root = base;
    if (std::string path = a.str("path"); !path.empty())
        walk_root = base / utf8_path(resolve_local(root, path));

    static const std::regex symbols_re(
        R"(^\s*(@\w+(\(.*\))?\s+)*(static\s+)?(func|var|signal|class_name|class|const|enum)\s+)");
    static const std::regex dep_re(R"((res|uid)://[^"\s')]+)");

    // Deterministic sorted DFS walk mirroring filepath.WalkDir.
    bool stop = false;
    std::function<void(const std::filesystem::path &, const std::string &)> walk =
        [&](const std::filesystem::path &dir, const std::string &rel_prefix) {
            if (stop)
                return;
            std::error_code ec;
            auto info = lstat_path(dir);
            if (!info.exists || info.is_symlink)
                return;
            if (info.is_regular) {
                std::string p = rel_prefix;
                if (p.empty() || is_addon_path(p) || p == "builds")
                    return;
                if (!ext.empty() && file_ext(p) != ext)
                    return;
                if (mode.empty() || mode == "files") {
                    if (ascii_lower(p).find(q) != std::string::npos &&
                        add(Json::object({{"path", "res://" + p}})))
                        stop = true;
                    return;
                }
                std::string e = file_ext(p);
                if (e != ".gd" && e != ".cs" && e != ".godot" && e != ".tscn" && e != ".tres" &&
                    e != ".gdshader" && e != ".cfg")
                    return;
                if (info.size > (4u << 20))
                    return;
                std::string data = read_file_bytes(dir);
                int line_no = 0;
                size_t pos = 0;
                while (pos <= data.size()) {
                    size_t nl = data.find('\n', pos);
                    std::string line =
                        data.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
                    line_no++;
                    if (ascii_lower(line).find(q) != std::string::npos &&
                        (mode != "symbols" || std::regex_search(line, symbols_re))) {
                        std::vector<std::string> found;
                        if (mode == "dependencies") {
                            for (std::sregex_iterator it(line.begin(), line.end(), dep_re), end;
                                 it != end; ++it)
                                found.push_back((*it)[0].str());
                        } else {
                            size_t s = line.find_first_not_of(" \t\r\n");
                            size_t f = line.find_last_not_of(" \t\r\n");
                            found.push_back(s == std::string::npos ? "" : line.substr(s, f - s + 1));
                        }
                        for (const auto &m : found) {
                            if (add(Json::object({{"path", "res://" + p},
                                                  {"line", line_no},
                                                  {"match", m.substr(0, std::min<size_t>(360, m.size()))}}))) {
                                stop = true;
                                return;
                            }
                        }
                    }
                    if (nl == std::string::npos)
                        break;
                    pos = nl + 1;
                }
                return;
            }
            if (!info.is_dir)
                return;
            std::vector<std::filesystem::directory_entry> entries;
            for (const auto &de : std::filesystem::directory_iterator(dir, ec))
                entries.push_back(de);
            if (ec)
                return;
            std::sort(entries.begin(), entries.end(), [](const auto &x, const auto &y) {
                return path_to_utf8(x.path().filename()) < path_to_utf8(y.path().filename());
            });
            for (const auto &de : entries) {
                if (stop)
                    return;
                std::string name = path_to_utf8(de.path().filename());
                std::string rel = rel_prefix.empty() ? name : (rel_prefix + "/" + name);
                if (name.empty() || name.front() == '.' || is_addon_path(rel) || rel == "builds")
                    continue;
                walk(de.path(), rel);
            }
        };

    std::string init_rel;
    if (std::string path = a.str("path"); !path.empty())
        init_rel = resolve_local(root, path);
    walk(walk_root, init_rel);
    return Json::object({{"matches", matches},
                         {"limit_reached", static_cast<int>(matches.a.size()) == limit}});
}

inline Json script_tool(const std::string &root, const Json &a, const EditorCallback &editor_call) {
    std::string res_path = a.str("path");
    std::string p = resolve_local(root, res_path);
    std::string ext = file_ext(p);
    if (ext != ".gd" && ext != ".gdshader")
        throw std::runtime_error("expected .gd or .gdshader");
    std::string action = a.str("action");
    std::filesystem::path full = utf8_path(root) / utf8_path(p);
    auto info = lstat_path(full);
    if (info.exists && (!info.is_regular || info.size > (4u << 20)))
        throw std::runtime_error("invalid or large script");
    std::string old;
    if (action == "create") {
        if (info.exists)
            throw std::runtime_error("file already exists or unavailable");
    } else {
        if (!info.exists)
            throw std::runtime_error("file does not exist: " + res_path);
        old = read_file_bytes(full);
    }
    if (action == "read")
        return Json::object({{"text", old}, {"revision", sha256_hex(old)}});
    if (editor_call)
        (void)editor_call("check_script", Json::object({{"path", res_path}}));
    if (!a.has("text") && action != "restore")
        throw std::runtime_error("provide text");
    std::string data = a.str("text");
    if (data.size() > (4u << 20))
        throw std::runtime_error("script exceeds 4 MiB");

    std::filesystem::path base = utf8_path(root);
    std::filesystem::path dot_godot = base / ".godot";
    std::filesystem::path backup_dir = dot_godot / "mcp-backups";
    std::filesystem::path backup = backup_dir / utf8_path(sha256_hex(p));
    if (action != "create") {
        if (a.str("revision") != sha256_hex(old))
            throw std::runtime_error("stale script revision, read again");
        if (action == "restore") {
            for (const auto &chk : {dot_godot, backup_dir, backup}) {
                auto ci = lstat_path(chk);
                if (!ci.exists || ci.is_symlink)
                    throw std::runtime_error("no local backup");
            }
            if (!lstat_path(backup).is_regular)
                throw std::runtime_error("no local backup");
            data = read_file_bytes(backup);
        } else {
            std::string needle = a.str("old");
            if (needle.empty())
                throw std::runtime_error("old must match exactly once");
            size_t first = old.find(needle);
            if (first == std::string::npos || old.find(needle, first + 1) != std::string::npos)
                throw std::runtime_error("old must match exactly once");
            std::string next;
            next.reserve(old.size() - needle.size() + data.size());
            next.append(old, 0, first);
            next.append(data);
            next.append(old, first + needle.size(), std::string::npos);
            data = std::move(next);
        }
        if (data.size() > (4u << 20))
            throw std::runtime_error("script exceeds 4 MiB");
        for (const auto &chk : {dot_godot, backup_dir, backup}) {
            auto ci = lstat_path(chk);
            if (ci.exists && ci.is_symlink)
                throw std::runtime_error("backup symlinks excluded");
        }
        mkdir_all_mode(backup_dir, true);
        atomic_write_file(backup, old);
        std::string current = read_file_bytes(full);
        if (sha256_hex(current) != sha256_hex(old))
            throw std::runtime_error("concurrent script edit");
        atomic_write_file(full, data);
    } else {
        mkdir_all_mode(full.parent_path(), false);
        write_file_exclusive(full, data);
    }
    Json result = Json::object({{"revision", sha256_hex(data)}, {"path", res_path}});
    if (editor_call) {
        try {
            (void)editor_call("refresh_script", Json::object({{"path", res_path}}));
        } catch (const std::exception &e) {
            result.set("warning", e.what());
        }
    }
    return result;
}

inline Json cli_tool(const std::string &root, const std::string &engine, const std::string &name,
                     const Json &a, const std::atomic<bool> &cancel,
                     const EditorCallback &editor_call) {
    if (name == "validate_script" && a.str("path").ends_with(".gdshader")) {
        (void)resolve_local(root, a.str("path"));
        return editor_call("validate_shader", a);
    }
    std::vector<std::string> args = {"--headless", "--path", root};
    std::string action = a.str("action");
    if (name == "validate_script" || action == "test") {
        std::string p = resolve_local(root, a.str("path"));
        if (file_ext(p) != ".gd")
            throw std::runtime_error("expected res:// script.gd");
        args.push_back("--script");
        args.push_back(a.str("path"));
        if (name == "validate_script")
            args.push_back("--check-only");
    } else if (action == "import") {
        args.push_back("--import");
    } else {
        std::string p = resolve_local(root, a.str("path"));
        std::string preset = a.str("preset");
        if (!p.starts_with("builds/") || preset.empty())
            throw std::runtime_error("provide export preset and res://builds/... output");
        std::filesystem::path out = utf8_path(root) / utf8_path(p);
        mkdir_all_mode(out.parent_path(), false);
        args.push_back(a.flag("debug") ? "--export-debug" : "--export-release");
        args.push_back(preset);
        args.push_back(path_to_utf8(out));
    }
    CliResult r = run_cli_process(engine, args, root, 120000, cancel);
    Json v = std::move(r.logs);
    v.set("success", r.success);
    if (!r.success && !r.error.empty())
        v.set("error", r.error);
    return v;
}

} // namespace mcp
