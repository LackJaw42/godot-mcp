#pragma once
#include "value.h"
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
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
    Handle input, output, child;
    static std::wstring wide(const string &s) {
        auto len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, nullptr, 0);
        if (!len)
            throw Error("Invalid UTF-8 path");
        std::wstring result(len, 0);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, result.data(), len);
        result.pop_back();
        std::replace(result.begin(), result.end(), L'/', L'\\');
        return result;
    }
    static HANDLE inherited(const char *key) {
        auto s = singleton("OS")("get_environment", key).str();
        auto h = reinterpret_cast<HANDLE>(std::stoull(s));
        if (GetFileType(h) != FILE_TYPE_PIPE)
            throw Error("Missing managed game pipe");
        SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
        return h;
    }
    // Anonymous Windows pipes are byte-mode named pipes. A nonblocking
    // write may accept only part of a frame, which Bridge::flush retains.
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
    void start(const string &exe, const string &root, const string &engine) {
        auto program = wide(exe + ".exe");
        auto cwd = wide(root);
        std::wstring line =
            L"\"" + program + L"\" --mode=editor --project . --godot \"" + wide(engine) + L"\"";
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        Handle brokerIn, brokerOut, errors, reader, writer;
        if (!CreatePipe(&brokerIn.value, &writer.value, &sa, 65536) ||
            !CreatePipe(&reader.value, &brokerOut.value, &sa, 65536))
            throw Error("Cannot create broker pipes");
        nonblocking(writer.value);
        SetHandleInformation(reader.value, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(writer.value, HANDLE_FLAG_INHERIT, 0);
        errors.value = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                   OPEN_EXISTING, 0, nullptr);
        // Pass only the three standard streams, never unrelated editor handles.
        STARTUPINFOEXW info{};
        info.StartupInfo.cb = sizeof(info);
        info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        info.StartupInfo.hStdInput = brokerIn.value;
        info.StartupInfo.hStdOutput = brokerOut.value;
        info.StartupInfo.hStdError = errors.value;
        HANDLE handles[] = {brokerIn.value, brokerOut.value, errors.value};
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        vector<unsigned char> storage(bytes);
        info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &bytes))
            throw Error("Cannot prepare broker launch");
        PROCESS_INFORMATION process{};
        bool ok = UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                            handles, sizeof(handles), nullptr, nullptr) &&
                  CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, cwd.c_str(),
                                 &info.StartupInfo, &process);
        auto code = GetLastError();
        DeleteProcThreadAttributeList(info.lpAttributeList);
        if (!ok)
            throw Error("Cannot start godot-mcp.exe (Windows error " + std::to_string(code) + ")");
        CloseHandle(process.hThread);
        child.reset(process.hProcess);
        std::swap(input.value, reader.value);
        std::swap(output.value, writer.value);
    }
    void shutdown() {
        output.reset();
        if (child.value && WaitForSingleObject(child.value, 2000) == WAIT_TIMEOUT) {
            TerminateProcess(child.value, 1);
            WaitForSingleObject(child.value, 500);
        }
        child.reset();
        input.reset();
    }
    int read_some(char *buf, size_t len) {
        DWORD available = 0, n = 0;
        if (!PeekNamedPipe(input.value, nullptr, 0, nullptr, &available, nullptr))
            return 0;
        if (!available)
            return -1;
        if (!ReadFile(input.value, buf, std::min<DWORD>(available, len), &n, nullptr))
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
