#pragma once
#include "json.h"
#include "platform.h"
#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mcp {

inline const std::map<std::string, std::string> &client_files() {
    static const std::map<std::string, std::string> files = {
        {"Codex", ".codex/config.toml"},
        {"Claude Code", ".mcp.json"},
        {"Antigravity", ".agents/mcp_config.json"},
        {"Cursor", ".cursor/mcp.json"},
        {"VS Code", ".vscode/mcp.json"},
    };
    return files;
}

inline bool is_valid_activation_key(std::string_view s) {
    if (s.size() != 24)
        return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

inline bool is_managed_http_url(std::string_view url) {
    constexpr std::string_view prefix = "http://127.0.0.1:";
    constexpr std::string_view suffix = "/mcp";
    if (!url.starts_with(prefix) || !url.ends_with(suffix))
        return false;
    auto port_str = url.substr(prefix.size(), url.size() - prefix.size() - suffix.size());
    if (port_str.empty() || port_str.size() > 5)
        return false;
    for (char c : port_str)
        if (c < '0' || c > '9')
            return false;
    return true;
}

struct Registration {
    std::filesystem::path path;
    std::string original;
    std::string installed;
    bool created = false;

    static std::optional<std::string> read_config_safe(const std::filesystem::path &path) {
        auto dir = path.parent_path();
        if (!dir.empty()) {
            auto dinfo = lstat_path(dir);
            if (!dinfo.exists)
                return std::nullopt;
            if (dinfo.is_symlink || !dinfo.is_dir)
                throw std::runtime_error("expected a local configuration file under 2 MiB");
        }
        auto finfo = lstat_path(path);
        if (!finfo.exists)
            return std::nullopt;
        if (finfo.is_symlink || !finfo.is_regular || finfo.size > (2u << 20))
            throw std::runtime_error("expected a local configuration file under 2 MiB");
        return read_file_bytes(path);
    }

    std::string restore() const {
        try {
            auto current = read_config_safe(path);
            if (!current.has_value())
                return "";
            if (*current != installed)
                return path_to_utf8(path) + " changed, leaving it untouched";
            if (created) {
                std::error_code ec;
                std::filesystem::remove(path, ec);
                if (ec)
                    return ec.message();
                return "";
            }
            atomic_write_file(path, original);
            return "";
        } catch (const std::exception &e) {
            return e.what();
        }
    }
};

namespace detail {

inline std::string indent_raw_json(std::string_view raw, int base_spaces) {
    // Re-indent already-valid raw JSON without altering numeric tokens.
    std::string out;
    out.reserve(raw.size() + 32);
    int level = base_spaces / 2;
    bool in_str = false;
    bool esc = false;
    auto nl = [&](int lvl) {
        out.push_back('\n');
        out.append(static_cast<size_t>(lvl * 2), ' ');
    };
    for (size_t i = 0; i < raw.size(); i++) {
        char c = raw[i];
        if (in_str) {
            out.push_back(c);
            if (esc)
                esc = false;
            else if (c == '\\')
                esc = true;
            else if (c == '"')
                in_str = false;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        if (c == '"') {
            in_str = true;
            out.push_back(c);
        } else if (c == '{' || c == '[') {
            out.push_back(c);
            size_t j = i + 1;
            while (j < raw.size() &&
                   (raw[j] == ' ' || raw[j] == '\t' || raw[j] == '\r' || raw[j] == '\n'))
                j++;
            if (j < raw.size() && ((c == '{' && raw[j] == '}') || (c == '[' && raw[j] == ']'))) {
                out.push_back(raw[j]);
                i = j;
            } else {
                level++;
                nl(level);
            }
        } else if (c == '}' || c == ']') {
            level--;
            nl(level);
            out.push_back(c);
        } else if (c == ',') {
            out.push_back(',');
            nl(level);
        } else if (c == ':') {
            out += ": ";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

inline std::string serialize_raw_object(
    const std::vector<std::pair<std::string, std::string>> &fields, int base_spaces = 0) {
    if (fields.empty())
        return "{}";
    std::string out = "{\n";
    std::string pad(static_cast<size_t>(base_spaces + 2), ' ');
    for (size_t i = 0; i < fields.size(); i++) {
        if (i > 0)
            out += ",\n";
        out += pad;
        out += quote_json_string(fields[i].first);
        out += ": ";
        out += indent_raw_json(fields[i].second, base_spaces + 2);
    }
    out.push_back('\n');
    out.append(static_cast<size_t>(base_spaces), ' ');
    out.push_back('}');
    return out;
}

inline std::string codex_config(const std::string &data, const std::string &url,
                                const std::string &key) {
    static const std::string conflict_msg = "a different godot entry exists, left unchanged";
    std::string text = data;
    const std::string marker = "\n# Godot MCP (managed)\n[mcp_servers.godot]\n";
    if (size_t pos = text.find(marker); pos != std::string::npos) {
        std::string before = text.substr(0, pos);
        std::string after = text.substr(pos + marker.size());
        auto take_line = [&](std::string &rest) -> std::optional<std::string> {
            size_t nl = rest.find('\n');
            if (nl == std::string::npos)
                return std::nullopt;
            std::string line = rest.substr(0, nl);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            rest.erase(0, nl + 1);
            return line;
        };
        auto l1 = take_line(after);
        auto l2 = take_line(after);
        if (!l1 || !l2)
            throw std::runtime_error(conflict_msg);
        // Accept our managed HTTP entry (or a stale managed stdio entry on upgrade).
        bool ok_managed = false;
        if (l1->starts_with("url = \"") && l1->ends_with("\"") &&
            l2->starts_with("http_headers = { Authorization = \"Bearer ") && l2->ends_with("\" }")) {
            std::string old_url = l1->substr(7, l1->size() - 8);
            std::string old_key = l2->substr(41, l2->size() - 44);
            ok_managed = is_managed_http_url(old_url) && is_valid_activation_key(old_key);
        } else if (l1->starts_with("command = ") && l2->starts_with("args = ")) {
            auto l3 = take_line(after);
            if (l3 && l3->starts_with("env = { GODOT_MCP_ACTIVATION = \"") &&
                l3->ends_with("\" }")) {
                std::string old_key = l3->substr(32, l3->size() - 35);
                ok_managed = is_valid_activation_key(old_key);
            }
        }
        if (!ok_managed)
            throw std::runtime_error(conflict_msg);
        // Ensure no extra user keys were added under [mcp_servers.godot].
        size_t scan = 0;
        while (scan < after.size()) {
            size_t nl = after.find('\n', scan);
            std::string line =
                after.substr(scan, nl == std::string::npos ? std::string::npos : nl - scan);
            scan = (nl == std::string::npos) ? after.size() : nl + 1;
            size_t first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos || line[first] == '#')
                continue;
            std::string trimmed = line.substr(first);
            if (!trimmed.starts_with("[") || trimmed.starts_with("[mcp_servers.godot."))
                throw std::runtime_error(conflict_msg);
            break;
        }
        text = before + after;
    }
    // Check for any remaining conflicting godot entries.
    size_t scan = 0;
    while (scan <= text.size()) {
        size_t nl = text.find('\n', scan);
        std::string line =
            text.substr(scan, nl == std::string::npos ? std::string::npos : nl - scan);
        std::string norm;
        for (char c : line) {
            if (c != ' ' && c != '\t' && c != '\'' && c != '"' && c != '\r')
                norm.push_back(c);
        }
        if (norm.find("mcp_servers.godot") != std::string::npos ||
            norm.starts_with("mcp_servers=") || norm.starts_with("godot="))
            throw std::runtime_error(conflict_msg);
        if (nl == std::string::npos)
            break;
        scan = nl + 1;
    }
    std::string block = marker + "url = " + quote_json_string(url) + "\n" +
                        "http_headers = { Authorization = " + quote_json_string("Bearer " + key) +
                        " }\n";
    return text + block;
}

inline std::string json_config(const std::string &data, const std::string &label,
                               const std::string &url, const std::string &key) {
    static const std::string conflict_msg = "a different godot entry exists, left unchanged";
    const std::string section = (label == "VS Code") ? "servers" : "mcpServers";
    const std::string url_key = (label == "Antigravity") ? "serverUrl" : "url";
    const bool has_type = (label == "Claude Code" || label == "VS Code");

    auto doc = parse_raw_object(data);
    std::vector<std::pair<std::string, std::string>> servers;
    size_t section_idx = doc.size();
    for (size_t i = 0; i < doc.size(); i++) {
        if (doc[i].first == section) {
            section_idx = i;
            servers = parse_raw_object(doc[i].second);
            break;
        }
    }

    // Validate any existing "godot" entry so we never overwrite a user's custom entry.
    size_t godot_idx = servers.size();
    for (size_t i = 0; i < servers.size(); i++) {
        if (servers[i].first == "godot") {
            godot_idx = i;
            Json cur = parse_json(servers[i].second, true);
            if (!cur.is_object())
                throw std::runtime_error(conflict_msg);
            size_t expected_keys = has_type ? 3 : 2;
            if (cur.o.size() != expected_keys)
                throw std::runtime_error(conflict_msg);
            if (has_type && cur.str("type") != "http")
                throw std::runtime_error(conflict_msg);
            if (!is_managed_http_url(cur.str(url_key)))
                throw std::runtime_error(conflict_msg);
            const Json *hdrs = cur.find("headers");
            if (!hdrs || !hdrs->is_object() || hdrs->o.size() != 1)
                throw std::runtime_error(conflict_msg);
            std::string auth = hdrs->str("Authorization");
            if (!auth.starts_with("Bearer ") || !is_valid_activation_key(auth.substr(7)))
                throw std::runtime_error(conflict_msg);
            break;
        }
    }

    Json entry = Json::object();
    if (has_type)
        entry.set("type", "http");
    entry.set(url_key, url);
    entry.set("headers", Json::object({{"Authorization", "Bearer " + key}}));
    std::string raw_entry = dump_json(entry);

    if (godot_idx < servers.size())
        servers[godot_idx].second = raw_entry;
    else
        servers.emplace_back("godot", raw_entry);

    std::string raw_servers = serialize_raw_object(servers, 0);
    if (section_idx < doc.size())
        doc[section_idx].second = raw_servers;
    else
        doc.emplace_back(section, raw_servers);

    return serialize_raw_object(doc, 0) + "\n";
}

} // namespace detail

inline Registration register_client(const std::string &root, const std::string &label,
                                    const std::string &url, const std::string &key) {
    const auto &files = client_files();
    auto it = files.find(label);
    if (it == files.end())
        throw std::runtime_error("unsupported client");
    std::filesystem::path path = utf8_path(root) / utf8_path(it->second);
    auto existing = Registration::read_config_safe(path);
    bool missing = !existing.has_value();
    std::string orig = missing ? "" : *existing;
    std::string installed;
    if (label == "Codex") {
        installed = detail::codex_config(orig, url, key);
    } else {
        installed = detail::json_config(missing ? "{}" : orig, label, url, key);
    }
    mkdir_all_mode(path.parent_path(), true);
    auto current = Registration::read_config_safe(path);
    if (missing) {
        if (current.has_value())
            throw std::runtime_error("configuration changed, retry");
    } else if (!current.has_value() || *current != orig) {
        throw std::runtime_error("configuration changed, retry");
    }
    atomic_write_file(path, installed);
    Registration r;
    r.path = std::move(path);
    r.original = std::move(orig);
    r.installed = std::move(installed);
    r.created = missing;
    return r;
}

} // namespace mcp
