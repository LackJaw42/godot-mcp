#pragma once
#include "value.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace gd {
class Transport {
    struct Handle {
        HANDLE value = nullptr;
        Handle() = default;
        Handle(const Handle &) = delete;
        Handle &operator=(const Handle &) = delete;
        ~Handle() { reset(); }
        void reset(HANDLE next = nullptr) {
            if (value && value != INVALID_HANDLE_VALUE)
                CloseHandle(value);
            value = next;
        }
    };
    Handle input, output;
    static HANDLE inherited(const char *key) {
        auto s = singleton("OS")("get_environment", key).str();
        auto h = reinterpret_cast<HANDLE>(std::stoull(s));
        if (GetFileType(h) != FILE_TYPE_PIPE)
            throw Error("Missing managed game pipe");
        SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
        return h;
    }
    static void nonblocking(HANDLE h) {
        DWORD mode = PIPE_NOWAIT;
        if (!SetNamedPipeHandleState(h, &mode, nullptr, nullptr))
            throw Error("Cannot set nonblocking pipe mode: " + std::to_string(GetLastError()));
    }

  public:
    bool active() const { return input.value != nullptr; }
    void open_runtime() {
        input.reset(inherited("GODOT_MCP_INPUT"));
        output.reset(inherited("GODOT_MCP_OUTPUT"));
        nonblocking(output.value);
    }
    void shutdown() {
        output.reset();
        input.reset();
    }
    int read_some(char *buf, size_t len) {
        DWORD available = 0, n = 0;
        if (!PeekNamedPipe(input.value, nullptr, 0, nullptr, &available, nullptr))
            return 0;
        if (!available)
            return -1;
        if (!ReadFile(input.value, buf, std::min<DWORD>(available, DWORD(len)), &n, nullptr))
            return 0;
        return int(n);
    }
    size_t write_some(const char *buf, size_t len) {
        DWORD n = 0;
        if (!WriteFile(output.value, buf, DWORD(std::min<size_t>(len, 65536)), &n, nullptr))
            throw Error("MCP pipe closed");
        return n;
    }
};
} // namespace gd
