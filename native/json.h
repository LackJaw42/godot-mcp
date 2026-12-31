#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mcp {

struct Json {
    enum class Kind { Null, Bool, Int, Float, String, Array, Object };

    Kind kind = Kind::Null;
    bool b = false;
    int64_t i = 0;
    double f = 0.0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    Json() = default;
    Json(std::nullptr_t) : kind(Kind::Null) {}
    Json(bool v) : kind(Kind::Bool), b(v) {}
    Json(int v) : kind(Kind::Int), i(v) {}
    Json(int64_t v) : kind(Kind::Int), i(v) {}
    Json(size_t v) : kind(Kind::Int), i(static_cast<int64_t>(v)) {}
    Json(double v) : kind(Kind::Float), f(v) {}
    Json(const char *v) : kind(Kind::String), s(v ? v : "") {}
    Json(std::string v) : kind(Kind::String), s(std::move(v)) {}
    Json(std::string_view v) : kind(Kind::String), s(v) {}

    static Json array(std::initializer_list<Json> items = {}) {
        Json j;
        j.kind = Kind::Array;
        j.a.assign(items.begin(), items.end());
        return j;
    }
    static Json object(std::initializer_list<std::pair<std::string, Json>> items = {}) {
        Json j;
        j.kind = Kind::Object;
        for (const auto &[k, v] : items)
            j.set(k, v);
        return j;
    }

    bool is_null() const { return kind == Kind::Null; }
    bool is_bool() const { return kind == Kind::Bool; }
    bool is_int() const { return kind == Kind::Int; }
    bool is_float() const { return kind == Kind::Float; }
    bool is_number() const { return kind == Kind::Int || kind == Kind::Float; }
    bool is_string() const { return kind == Kind::String; }
    bool is_array() const { return kind == Kind::Array; }
    bool is_object() const { return kind == Kind::Object; }

    double as_double() const { return kind == Kind::Int ? static_cast<double>(i) : f; }
    int64_t as_int(int64_t fallback = 0) const {
        if (kind == Kind::Int)
            return i;
        if (kind == Kind::Float && std::isfinite(f) && std::trunc(f) == f &&
            f >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
            f <= static_cast<double>(std::numeric_limits<int64_t>::max()))
            return static_cast<int64_t>(f);
        return fallback;
    }
    bool is_exact_int() const {
        if (kind == Kind::Int)
            return true;
        return kind == Kind::Float && std::isfinite(f) && std::trunc(f) == f &&
               f >= -9007199254740992.0 && f <= 9007199254740992.0;
    }

    const Json *find(std::string_view key) const {
        if (kind != Kind::Object)
            return nullptr;
        for (const auto &[k, v] : o)
            if (k == key)
                return &v;
        return nullptr;
    }
    Json *find(std::string_view key) {
        if (kind != Kind::Object)
            return nullptr;
        for (auto &[k, v] : o)
            if (k == key)
                return &v;
        return nullptr;
    }
    bool has(std::string_view key) const { return find(key) != nullptr; }

    std::string str(std::string_view key, std::string fallback = "") const {
        if (const auto *v = find(key); v && v->is_string())
            return v->s;
        return fallback;
    }
    int num(std::string_view key, int fallback = 0) const {
        if (const auto *v = find(key); v && v->is_number())
            return static_cast<int>(v->as_double());
        return fallback;
    }
    bool flag(std::string_view key, bool fallback = false) const {
        if (const auto *v = find(key); v && v->is_bool())
            return v->b;
        return fallback;
    }

    Json &set(std::string key, Json value) {
        if (kind != Kind::Object) {
            kind = Kind::Object;
            o.clear();
        }
        for (auto &[k, v] : o) {
            if (k == key) {
                v = std::move(value);
                return v;
            }
        }
        o.emplace_back(std::move(key), std::move(value));
        return o.back().second;
    }
    void erase(std::string_view key) {
        if (kind != Kind::Object)
            return;
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (it->first == key) {
                o.erase(it);
                return;
            }
        }
    }
    void push(Json value) {
        if (kind != Kind::Array) {
            kind = Kind::Array;
            a.clear();
        }
        a.push_back(std::move(value));
    }

    bool operator==(const Json &other) const {
        if (kind != other.kind) {
            if (is_number() && other.is_number())
                return as_double() == other.as_double();
            return false;
        }
        switch (kind) {
        case Kind::Null:
            return true;
        case Kind::Bool:
            return b == other.b;
        case Kind::Int:
            return i == other.i;
        case Kind::Float:
            return f == other.f;
        case Kind::String:
            return s == other.s;
        case Kind::Array:
            return a == other.a;
        case Kind::Object:
            if (o.size() != other.o.size())
                return false;
            for (const auto &[k, v] : o) {
                const auto *ov = other.find(k);
                if (!ov || !(*ov == v))
                    return false;
            }
            return true;
        }
        return false;
    }
};

namespace detail {

inline void append_utf8(std::string &out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        throw std::runtime_error("invalid unicode codepoint");
    }
}

class JsonParser {
    std::string_view src_;
    size_t pos_ = 0;
    bool strict_keys_ = false;
    int depth_ = 0;

    void skip_ws() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                pos_++;
            else
                break;
        }
    }
    char peek() const { return pos_ < src_.size() ? src_[pos_] : '\0'; }
    char get() {
        if (pos_ >= src_.size())
            throw std::runtime_error("unexpected end of JSON");
        return src_[pos_++];
    }
    uint32_t parse_hex4() {
        if (pos_ + 4 > src_.size())
            throw std::runtime_error("truncated unicode escape");
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) {
            char c = src_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9')
                v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                v |= static_cast<uint32_t>(c - 'A' + 10);
            else
                throw std::runtime_error("invalid unicode escape");
        }
        return v;
    }

  public:
    JsonParser(std::string_view src, bool strict_keys) : src_(src), strict_keys_(strict_keys) {}

    std::string parse_string() {
        if (get() != '"')
            throw std::runtime_error("expected string");
        std::string out;
        while (pos_ < src_.size()) {
            unsigned char c = static_cast<unsigned char>(src_[pos_++]);
            if (c == '"')
                return out;
            if (c < 0x20)
                throw std::runtime_error("unescaped control character in JSON string");
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            char esc = get();
            switch (esc) {
            case '"':
            case '\\':
            case '/':
                out.push_back(esc);
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                uint32_t cp = parse_hex4();
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 2 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u')
                        throw std::runtime_error("unpaired high surrogate");
                    pos_ += 2;
                    uint32_t low = parse_hex4();
                    if (low < 0xDC00 || low > 0xDFFF)
                        throw std::runtime_error("invalid low surrogate");
                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    throw std::runtime_error("unexpected low surrogate");
                }
                append_utf8(out, cp);
                break;
            }
            default:
                throw std::runtime_error("invalid escape in JSON string");
            }
        }
        throw std::runtime_error("unterminated JSON string");
    }

    Json parse_number() {
        size_t start = pos_;
        if (peek() == '-')
            pos_++;
        if (pos_ >= src_.size())
            throw std::runtime_error("invalid number");
        if (src_[pos_] == '0') {
            pos_++;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
                pos_++;
        } else {
            throw std::runtime_error("invalid number");
        }
        bool is_float = false;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            is_float = true;
            pos_++;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9')
                throw std::runtime_error("invalid number fraction");
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
                pos_++;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            is_float = true;
            pos_++;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-'))
                pos_++;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9')
                throw std::runtime_error("invalid number exponent");
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
                pos_++;
        }
        std::string token(src_.substr(start, pos_ - start));
        if (!is_float) {
            char *end = nullptr;
            errno = 0;
            long long v = std::strtoll(token.c_str(), &end, 10);
            if (errno == 0 && end == token.c_str() + token.size())
                return Json(static_cast<int64_t>(v));
        }
        char *end = nullptr;
        errno = 0;
        double d = std::strtod(token.c_str(), &end);
        if (errno != 0 || end != token.c_str() + token.size() || !std::isfinite(d))
            throw std::runtime_error("number out of range");
        return Json(d);
    }

    Json parse_value() {
        skip_ws();
        if (pos_ >= src_.size())
            throw std::runtime_error("unexpected end of JSON");
        char c = peek();
        if (c == '"')
            return Json(parse_string());
        if (c == '-' || (c >= '0' && c <= '9'))
            return parse_number();
        if (c == 't') {
            if (src_.substr(pos_, 4) != "true")
                throw std::runtime_error("invalid literal");
            pos_ += 4;
            return Json(true);
        }
        if (c == 'f') {
            if (src_.substr(pos_, 5) != "false")
                throw std::runtime_error("invalid literal");
            pos_ += 5;
            return Json(false);
        }
        if (c == 'n') {
            if (src_.substr(pos_, 4) != "null")
                throw std::runtime_error("invalid literal");
            pos_ += 4;
            return Json(nullptr);
        }
        if (c == '[') {
            if (++depth_ > 64)
                throw std::runtime_error("JSON nesting too deep");
            pos_++;
            Json arr = Json::array();
            skip_ws();
            if (peek() == ']') {
                pos_++;
                depth_--;
                return arr;
            }
            for (;;) {
                arr.push(parse_value());
                skip_ws();
                char sep = get();
                if (sep == ']')
                    break;
                if (sep != ',')
                    throw std::runtime_error("expected ',' or ']' in array");
            }
            depth_--;
            return arr;
        }
        if (c == '{') {
            if (++depth_ > 64)
                throw std::runtime_error("JSON nesting too deep");
            pos_++;
            Json obj = Json::object();
            skip_ws();
            if (peek() == '}') {
                pos_++;
                depth_--;
                return obj;
            }
            for (;;) {
                skip_ws();
                std::string k = parse_string();
                if (strict_keys_ && obj.has(k))
                    throw std::runtime_error("duplicate key in client configuration");
                skip_ws();
                if (get() != ':')
                    throw std::runtime_error("expected ':' in object");
                Json v = parse_value();
                obj.set(std::move(k), std::move(v));
                skip_ws();
                char sep = get();
                if (sep == '}')
                    break;
                if (sep != ',')
                    throw std::runtime_error("expected ',' or '}' in object");
            }
            depth_--;
            return obj;
        }
        throw std::runtime_error("unexpected token in JSON");
    }

    std::vector<std::pair<std::string, std::string>> parse_raw_object() {
        skip_ws();
        if (get() != '{')
            throw std::runtime_error("expected a JSON object without comments or trailing commas");
        std::vector<std::pair<std::string, std::string>> fields;
        skip_ws();
        if (peek() == '}') {
            pos_++;
            skip_ws();
            if (pos_ != src_.size())
                throw std::runtime_error("trailing data in JSON");
            return fields;
        }
        for (;;) {
            skip_ws();
            std::string k = parse_string();
            for (const auto &[ek, _] : fields)
                if (ek == k)
                    throw std::runtime_error("duplicate key in client configuration");
            skip_ws();
            if (get() != ':')
                throw std::runtime_error("expected ':' in object");
            skip_ws();
            size_t vstart = pos_;
            (void)parse_value();
            size_t vend = pos_;
            fields.emplace_back(std::move(k), std::string(src_.substr(vstart, vend - vstart)));
            skip_ws();
            char sep = get();
            if (sep == '}')
                break;
            if (sep != ',')
                throw std::runtime_error("expected ',' or '}' in object");
        }
        skip_ws();
        if (pos_ != src_.size())
            throw std::runtime_error("trailing data in JSON");
        return fields;
    }

    void finish() {
        skip_ws();
        if (pos_ != src_.size())
            throw std::runtime_error("trailing data in JSON");
    }
};

inline void escape_json_string(std::string &out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                char buf[7];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

inline void dump_json_impl(std::string &out, const Json &v, int indent, int level) {
    auto nl = [&](int lvl) {
        if (indent >= 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(lvl * indent), ' ');
        }
    };
    switch (v.kind) {
    case Json::Kind::Null:
        out += "null";
        break;
    case Json::Kind::Bool:
        out += v.b ? "true" : "false";
        break;
    case Json::Kind::Int:
        out += std::to_string(v.i);
        break;
    case Json::Kind::Float: {
        if (!std::isfinite(v.f)) {
            out += "null";
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.17g", v.f);
            out += buf;
        }
        break;
    }
    case Json::Kind::String:
        escape_json_string(out, v.s);
        break;
    case Json::Kind::Array:
        out.push_back('[');
        if (!v.a.empty()) {
            for (size_t idx = 0; idx < v.a.size(); idx++) {
                if (idx > 0)
                    out.push_back(',');
                nl(level + 1);
                dump_json_impl(out, v.a[idx], indent, level + 1);
            }
            nl(level);
        }
        out.push_back(']');
        break;
    case Json::Kind::Object:
        out.push_back('{');
        if (!v.o.empty()) {
            for (size_t idx = 0; idx < v.o.size(); idx++) {
                if (idx > 0)
                    out.push_back(',');
                nl(level + 1);
                escape_json_string(out, v.o[idx].first);
                out += indent >= 0 ? ": " : ":";
                dump_json_impl(out, v.o[idx].second, indent, level + 1);
            }
            nl(level);
        }
        out.push_back('}');
        break;
    }
}

} // namespace detail

inline Json parse_json(std::string_view text, bool strict_keys = false) {
    detail::JsonParser p(text, strict_keys);
    Json v = p.parse_value();
    p.finish();
    return v;
}

inline std::vector<std::pair<std::string, std::string>> parse_raw_object(std::string_view text) {
    detail::JsonParser p(text, true);
    return p.parse_raw_object();
}

inline std::string dump_json(const Json &v, int indent = -1) {
    std::string out;
    detail::dump_json_impl(out, v, indent, 0);
    return out;
}

inline std::string quote_json_string(std::string_view s) {
    std::string out;
    detail::escape_json_string(out, s);
    return out;
}

} // namespace mcp
